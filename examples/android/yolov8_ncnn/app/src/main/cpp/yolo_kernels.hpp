#pragma once

#include <string>

namespace lamflow_yolov8 {

// Idempotently registers YoloPreprocessKernel, lamflow-ncnn's NcnnInfer, and YoloDecodeKernel.
void RegisterYoloVisionKernels();

// Returns the selected physical Vulkan GPU device name, or "none" if unavailable.
std::string GetVulkanDeviceSummary();

}  // namespace lamflow_yolov8
