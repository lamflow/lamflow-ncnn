#include <lamflow/plugin.hpp>

#include "ncnn_infer.hpp"
#include "synthetic_tensor_source.hpp"
#include "topk_classify.hpp"

namespace lamflow_ncnn {

LAMFLOW_REGISTER_KERNEL_AS(NcnnInferKernel, "NcnnInfer");
LAMFLOW_REGISTER_KERNEL_AS(SyntheticTensorSourceKernel, "SyntheticTensorSource");
LAMFLOW_REGISTER_KERNEL_AS(TopKClassifyKernel, "TopKClassify");

}  // namespace lamflow_ncnn

#ifdef LAMFLOW_DEFINE_KERNEL_PLUGIN_COMPAT_EX
LAMFLOW_DEFINE_KERNEL_PLUGIN_COMPAT_EX("0.12.0", 0ULL, nullptr)
#else
LAMFLOW_DEFINE_KERNEL_PLUGIN()
#endif
