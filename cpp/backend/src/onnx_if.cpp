// ONNX Runtime IsolationForest scoring (see onnx_if.h).
#include "onnx_if.h"

#ifdef AIMS_HAVE_ONNXRUNTIME
#include <onnxruntime_cxx_api.h>
#endif

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace aims::onnxif {

bool available() {
#ifdef AIMS_HAVE_ONNXRUNTIME
    return true;
#else
    return false;
#endif
}

#ifdef AIMS_HAVE_ONNXRUNTIME
double anomaly_ratio(const std::string &model_path,
                     const std::vector<double> &values) {
    if (values.empty() || !std::filesystem::exists(model_path)) return -1.0;
    try {
        Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "aims-if");
        Ort::SessionOptions opts;
        opts.SetIntraOpNumThreads(1);
        Ort::Session session(env, model_path.c_str(), opts);
        Ort::AllocatorWithDefaultOptions alloc;
        auto input_name = session.GetInputNameAllocated(0, alloc);
        auto output_name = session.GetOutputNameAllocated(0, alloc);
        // sklearn-onnx IsolationForest exports a single float input
        // [n, 1] ("input") and a single int64 output [n] ("output_label"):
        // 1 = normal, -1 = anomaly (sklearn predict convention).
        std::vector<int64_t> shape{static_cast<int64_t>(values.size()), 1};
        std::vector<float> input(values.begin(), values.end());
        Ort::MemoryInfo mem =
            Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        Ort::Value input_tensor = Ort::Value::CreateTensor<float>(
            mem, input.data(), input.size(), shape.data(), shape.size());
        const char *input_names[] = {input_name.get()};
        const char *output_names[] = {output_name.get()};
        Ort::RunOptions run_options;
        std::vector<Ort::Value> outputs =
            session.Run(run_options, input_names, &input_tensor, 1, output_names, 1);
        int64_t *labels = outputs[0].GetTensorMutableData<int64_t>();
        int64_t n = outputs[0].GetTensorTypeAndShapeInfo().GetElementCount();
        if (n != static_cast<int64_t>(values.size())) return -1.0;
        int64_t anomalies = 0;
        for (int64_t i = 0; i < n; ++i)
            if (labels[i] == -1) ++anomalies;
        return static_cast<double>(anomalies) / static_cast<double>(n);
    } catch (...) {
        return -1.0;
    }
}
#else
double anomaly_ratio(const std::string &, const std::vector<double> &) {
    return -1.0;
}
#endif

}  // namespace aims::onnxif
