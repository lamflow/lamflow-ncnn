#pragma once

namespace lamflow_ncnn {

// Register NcnnInfer, SyntheticTensorSource, and TopKClassify with the linked
// LamFlow static core (for mobile / Android / embedded static integration).
void RegisterNcnnKernels();

}  // namespace lamflow_ncnn
