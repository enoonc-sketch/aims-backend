// ONNX Runtime IsolationForest scoring.
//
// The trained sklearn IsolationForest is exported offline to ONNX
// (see cpp/tests/export_if_onnx.py) and scored here. When ONNX Runtime is
// not available at build time (no headers / no library), this file still
// compiles and score_onnx() reports unavailable — the caller then skips L3,
// exactly as Python does when no model file exists. Nothing here invents
// IsolationForest behaviour.
#pragma once

#include <string>
#include <vector>

namespace aims::onnxif {

// True when this binary was built with ONNX Runtime support.
bool available();

// Score 1-D values with the ONNX model at `model_path`.
// Returns the fraction of points the model flags as anomalies
// (sklearn predict == -1), or -1.0 on any failure.
double anomaly_ratio(const std::string &model_path,
                     const std::vector<double> &values);

}  // namespace aims::onnxif
