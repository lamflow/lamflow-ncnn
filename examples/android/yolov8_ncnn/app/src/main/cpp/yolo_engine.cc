#include "yolo_engine.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "yolo_kernels.hpp"

namespace lamflow_yolov8 {

namespace {

void DrainPoller(LamFlowPoller* poller) {
  if (!poller) return;
  while (true) {
    LamFlowPacket pkt{};
    if (lamflow_poller_try_next_status(poller, &pkt) != LAMFLOW_OK) break;
    lamflow_packet_drop(&pkt);
  }
}

}  // namespace

std::unique_ptr<YoloEngine> YoloEngine::Create(
    const std::string& yaml, std::string* error_out) {
  RegisterYoloVisionKernels();

  std::unique_ptr<YoloEngine> engine(new YoloEngine());
  engine->graph_ = lamflow_graph_new();
  if (!engine->graph_) {
    if (error_out) *error_out = "lamflow_graph_new returned null";
    return nullptr;
  }

  LamFlowStatus st = lamflow_graph_init_from_yaml(engine->graph_, yaml.c_str());
  if (st != LAMFLOW_OK) {
    if (error_out) {
      const char* err = lamflow_last_error();
      *error_out = (err && err[0]) ? err : "lamflow_graph_init_from_yaml failed";
    }
    return nullptr;
  }

  engine->input_ = lamflow_graph_input(engine->graph_, "camera_rgba");
  if (!engine->input_) {
    if (error_out) *error_out = lamflow_last_error();
    return nullptr;
  }

  engine->det_poller_ = lamflow_graph_add_poller_bounded(
      engine->graph_, "detections_json", 1, LAMFLOW_POLLER_LATEST);
  if (!engine->det_poller_) {
    if (error_out) *error_out = lamflow_last_error();
    return nullptr;
  }

  st = lamflow_graph_start(engine->graph_);
  if (st != LAMFLOW_OK) {
    if (error_out) *error_out = lamflow_last_error();
    return nullptr;
  }

  engine->session_count_.store(1, std::memory_order_relaxed);
  engine->last_ts_us_.store(-1, std::memory_order_relaxed);
  engine->state_ = State::kRunning;
  engine->accepting_.store(true, std::memory_order_release);
  return engine;
}

YoloEngine::~YoloEngine() {
  accepting_.store(false, std::memory_order_release);
  std::unique_lock<std::shared_mutex> lock(lifecycle_mu_);
  if (graph_ && state_ == State::kRunning) {
    lamflow_graph_close_all_inputs(graph_);
    if (lamflow_graph_wait_done_timeout(graph_, 2000) == LAMFLOW_ERR_TIMEOUT) {
      lamflow_graph_cancel(graph_);
      lamflow_graph_wait_done(graph_);
    }
  }
  DrainPollersLocked();
  if (input_) {
    lamflow_input_free(input_);
    input_ = nullptr;
  }
  if (det_poller_) {
    lamflow_poller_free(det_poller_);
    det_poller_ = nullptr;
  }
  if (graph_) {
    lamflow_graph_free(graph_);
    graph_ = nullptr;
  }
  state_ = State::kDestroyed;
}

int64_t YoloEngine::NextMonotonicTimestampUs(int64_t requested_us) {
  int64_t candidate = std::max<int64_t>(0, requested_us);
  int64_t prev = last_ts_us_.load(std::memory_order_relaxed);
  while (true) {
    const int64_t next = (candidate > prev) ? candidate : (prev + 1);
    if (last_ts_us_.compare_exchange_weak(
            prev, next, std::memory_order_acq_rel, std::memory_order_relaxed)) {
      return next;
    }
  }
}

SubmitStatus YoloEngine::SubmitZeroCopyFrame(
    const LamFlowBuffer& buffer,
    int64_t timestamp_us,
    int32_t rotation_deg,
    bool mirror_h,
    LamFlowBufferReleaseFn release_fn,
    void* user_data) {
  if (!accepting_.load(std::memory_order_acquire)) {
    return SubmitStatus::kNotAdopted;
  }

  std::shared_lock<std::shared_mutex> lock(lifecycle_mu_);
  if (state_ != State::kRunning || !input_) {
    return SubmitStatus::kNotAdopted;
  }

  const int64_t ts = NextMonotonicTimestampUs(timestamp_us);
  LamFlowPacket raw = lamflow_packet_adopt_buffer(&buffer, ts, release_fn, user_data);
  if (raw.payload == nullptr) {
    return SubmitStatus::kNotAdopted;
  }

  lamflow_packet_set_metadata_i64(&raw, "rotation_deg", static_cast<int64_t>(rotation_deg));
  lamflow_packet_set_metadata_i64(&raw, "mirror_h", mirror_h ? 1 : 0);

  const LamFlowStatus st = lamflow_input_try_send(input_, raw);
  if (st == LAMFLOW_OK) {
    submitted_frames_.fetch_add(1, std::memory_order_relaxed);
    return SubmitStatus::kAccepted;
  }

  ingress_drops_.fetch_add(1, std::memory_order_relaxed);
  return SubmitStatus::kDropped;
}

bool YoloEngine::Pause(int64_t timeout_ms) {
  accepting_.store(false, std::memory_order_release);
  std::unique_lock<std::shared_mutex> lock(lifecycle_mu_);
  if (!graph_ || state_ == State::kDestroyed) return false;
  if (state_ == State::kPaused) return true;

  lamflow_graph_close_all_inputs(graph_);
  LamFlowStatus st = lamflow_graph_wait_done_timeout(graph_, timeout_ms);
  if (st == LAMFLOW_ERR_TIMEOUT) {
    lamflow_graph_cancel(graph_);
    st = lamflow_graph_wait_done(graph_);
  }

  DrainPollersLocked();
  state_ = State::kPaused;
  return st == LAMFLOW_OK || st == LAMFLOW_ERR_CANCELLED;
}

bool YoloEngine::Resume(std::string* error_out) {
  std::unique_lock<std::shared_mutex> lock(lifecycle_mu_);
  if (!graph_ || state_ == State::kDestroyed) {
    if (error_out) *error_out = "engine already destroyed";
    return false;
  }
  if (state_ == State::kRunning) return true;

  // Reuse initialized kernels & loaded NCNN weights across Graph::reset().
  LamFlowStatus st = lamflow_graph_reset(graph_);
  if (st != LAMFLOW_OK) {
    if (error_out) *error_out = lamflow_last_error();
    return false;
  }
  st = lamflow_graph_start(graph_);
  if (st != LAMFLOW_OK) {
    if (error_out) *error_out = lamflow_last_error();
    return false;
  }

  last_ts_us_.store(-1, std::memory_order_relaxed);
  session_count_.fetch_add(1, std::memory_order_relaxed);
  state_ = State::kRunning;
  accepting_.store(true, std::memory_order_release);
  return true;
}

PolledResult YoloEngine::PollLatest() {
  PolledResult out;
  std::shared_lock<std::shared_mutex> lock(lifecycle_mu_);
  if (!graph_ || state_ == State::kDestroyed) return out;

  if (det_poller_) {
    LamFlowPacket raw{};
    if (lamflow_poller_try_next_status(det_poller_, &raw) == LAMFLOW_OK) {
      lamflow::Packet pkt = lamflow::Packet::Adopt(raw);
      const char* str = nullptr;
      if (pkt.AsStr(&str) && str) {
        out.detections_json.assign(str);
        out.has_result = true;
      }
    }
  }

  out.stats = SnapshotStatsLocked();
  return out;
}

void YoloEngine::DrainPollersLocked() {
  DrainPoller(det_poller_);
}

EngineStats YoloEngine::SnapshotStatsLocked() const {
  EngineStats s;
  s.session_count = session_count_.load(std::memory_order_relaxed);
  s.submitted_frames = submitted_frames_.load(std::memory_order_relaxed);
  s.ingress_drops = ingress_drops_.load(std::memory_order_relaxed);
  s.active_leases = active_leases_->load(std::memory_order_relaxed);
  if (det_poller_) {
    s.poller_drops = lamflow_poller_dropped_count(det_poller_);
  }
  if (graph_) {
    s.total_queued = static_cast<uint64_t>(lamflow_graph_total_queued(graph_));
    const size_t n = lamflow_graph_num_nodes(graph_);
    for (size_t i = 0; i < n; ++i) {
      LamFlowNodeStats ns{};
      ns.struct_size = sizeof(ns);
      if (!lamflow_graph_node_stats(graph_, i, &ns) || !ns.node_name) continue;
      const double avg = ns.processed > 0
          ? static_cast<double>(ns.total_process_us) / static_cast<double>(ns.processed)
          : 0.0;
      if (std::strcmp(ns.node_name, "preprocess") == 0) {
        s.preprocess_avg_us = avg;
      } else if (std::strcmp(ns.node_name, "infer") == 0) {
        s.infer_avg_us = avg;
        s.infer_max_us = ns.max_process_us;
      } else if (std::strcmp(ns.node_name, "postprocess") == 0) {
        s.postprocess_avg_us = avg;
        s.processed = ns.processed;
      }
    }
  }
  return s;
}

std::string YoloEngine::BuildTelemetryJson(const PolledResult& result) {
  const EngineStats& s = result.stats;
  char prefix[512];
  std::snprintf(
      prefix, sizeof(prefix),
      R"JSON({"has_result":%s,"session":%llu,"submitted":%llu,"processed":%llu,"ingress_drops":%llu,"poller_drops":%llu,"queued":%llu,"active_leases":%lld,"preprocess_avg_us":%.1f,"infer_avg_us":%.1f,"infer_max_us":%lld,"postprocess_avg_us":%.1f,"result":)JSON",
      result.has_result ? "true" : "false",
      static_cast<unsigned long long>(s.session_count),
      static_cast<unsigned long long>(s.submitted_frames),
      static_cast<unsigned long long>(s.processed),
      static_cast<unsigned long long>(s.ingress_drops),
      static_cast<unsigned long long>(s.poller_drops),
      static_cast<unsigned long long>(s.total_queued),
      static_cast<long long>(s.active_leases),
      s.preprocess_avg_us,
      s.infer_avg_us,
      static_cast<long long>(s.infer_max_us),
      s.postprocess_avg_us);

  std::string out;
  out.reserve(std::strlen(prefix) + result.detections_json.size() + 8);
  out.append(prefix);
  if (result.has_result && !result.detections_json.empty()) {
    out.append(result.detections_json);
  } else {
    out.append("null");
  }
  out.push_back('}');
  return out;
}

}  // namespace lamflow_yolov8
