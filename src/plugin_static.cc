#include <lamflow/flow.hpp>

#include "ncnn_infer.hpp"
#include "synthetic_tensor_source.hpp"
#include "topk_classify.hpp"

namespace lamflow_ncnn {

// Explicit static registration hook for mobile / Android / embedded targets
// that statically link liblamflow_ncnn_static.a alongside liblamflow_core.a.
void RegisterNcnnKernels() {
  static const bool registered = []() {
    lamflow::RegisterKernel<NcnnInferKernel>("NcnnInfer");
    lamflow::RegisterKernel<SyntheticTensorSourceKernel>(
        "SyntheticTensorSource");
    lamflow::RegisterKernel<TopKClassifyKernel>("TopKClassify");
    return true;
  }();
  (void)registered;
}

}  // namespace lamflow_ncnn
