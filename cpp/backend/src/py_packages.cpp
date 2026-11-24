// py_packages — see py_packages.h.
#include "py_packages.h"

#include <stdexcept>
#include <vector>

namespace aims::pypkg {
namespace {

struct Package {
    std::string id, name, name_en, import_name, description, description_en;
    std::string extra_index_url;           // llama variants only
    std::vector<std::string> versions;     // llama variants only
    bool only_binary = false;
    std::vector<std::string> pip_args;     // simple packages only
};

const std::vector<Package> kPackages = {
    // Catalog text (names, descriptions, versions, pip_args) is copied
    // verbatim from app/services/py_packages.py PACKAGES — the API returns
    // these strings to AI Center, so a stale/simplified snapshot here
    // would show different names than the Python version. Only the
    // installable/bundled/installed/version fields are frozen-EXE
    // semantics (see list_packages), never the catalog text.
    {"llama-cpu", "本地大模型推理引擎（CPU 版）", "Local LLM inference engine (CPU)", "llama_cpp",
     "运行「模型下载」页下载的 GGUF 模型（聊天/向量）所需。纯 CPU 推理，兼容性最好，无需显卡。",
     "Needed to run GGUF models downloaded in the Models tab. Pure CPU inference — works everywhere, no GPU needed.",
     "https://abetlen.github.io/llama-cpp-python/whl/cpu", {"0.3.2", "0.2.90"}, true, {}},
    {"llama-cuda121", "本地大模型推理引擎（NVIDIA CUDA 12.1 版）", "Local LLM inference engine (NVIDIA CUDA 12.1)", "llama_cpp",
     "如果有 NVIDIA 显卡并已安装匹配的 CUDA 12.1 驱动，推理速度比 CPU 版快很多。仅支持 Python 3.10/3.11/3.12。",
     "Much faster than the CPU build if you have an NVIDIA GPU with a matching CUDA 12.1 driver. Python 3.10/3.11/3.12 only.",
     "https://abetlen.github.io/llama-cpp-python/whl/cu121",
     {"0.3.4", "0.2.90"}, true, {}},
    {"llama-cuda124", "本地大模型推理引擎（NVIDIA CUDA 12.4 版）", "Local LLM inference engine (NVIDIA CUDA 12.4)", "llama_cpp",
     "适用于较新驱动的 NVIDIA 显卡（CUDA 12.4）。仅支持 Python 3.10/3.11/3.12。",
     "For newer NVIDIA drivers (CUDA 12.4). Python 3.10/3.11/3.12 only.",
     "https://abetlen.github.io/llama-cpp-python/whl/cu124",
     {"0.3.4"}, true, {}},
    {"numpy", "NumPy 数值计算库", "NumPy", "numpy",
     "本地推理引擎、异常检测、趋势预测都依赖它，通常会随上面任一推理引擎一起自动装上。",
     "Required underneath the inference engine, anomaly detection, and forecasting. Usually pulled in automatically by any engine above.",
     "", {}, false, {"numpy>=1.26.4"}},
    {"sklearn", "scikit-learn（设备异常检测）", "scikit-learn (anomaly detection)", "sklearn",
     "AI 中心「诊断」页的统计异常检测模型使用。",
     "Used by the Diagnosis tab's statistical anomaly-detection model.",
     "", {}, false, {"scikit-learn>=1.5.2"}},
    {"statsmodels", "statsmodels（趋势预测）", "statsmodels (trend forecasting)", "statsmodels",
     "AI 中心「预测」页的剩余寿命/趋势预测模型使用。",
     "Used by the Prediction tab's remaining-useful-life / trend forecasting model.",
     "", {}, false, {"statsmodels>=0.14.2"}},
};

}  // namespace

nlohmann::json list_packages(bool llama_available) {
    nlohmann::json out = nlohmann::json::array();
    for (const auto &p : kPackages) {
        bool is_llama = p.import_name == "llama_cpp";
        bool installed = is_llama ? llama_available : false;
        nlohmann::json item;
        item["id"] = p.id;
        item["name"] = p.name;
        item["name_en"] = p.name_en;
        item["import_name"] = p.import_name;
        item["description"] = p.description;
        item["description_en"] = p.description_en;
        if (!p.versions.empty()) item["versions"] = p.versions;
        if (!p.extra_index_url.empty()) item["extra_index_url"] = p.extra_index_url;
        if (p.only_binary) item["only_binary"] = true;
        item["installed"] = installed;
        // A native binary has no Python module to introspect; there is no
        // __version__ to report. The llama engine version is exposed via
        // GET /ai/engine instead.
        item["version"] = nullptr;
        item["installable"] = !kIsFrozen;
        item["bundled"] = kIsFrozen && installed;
        out.push_back(item);
    }
    return out;
}

bool is_known_package(const std::string &package_id) {
    for (const auto &p : kPackages)
        if (p.id == package_id) return true;
    return false;
}

void install_package(const std::string &package_id) {
    if (!is_known_package(package_id))
        throw std::runtime_error("未知安装包: " + package_id);
    throw std::runtime_error(
        "当前运行的是打包后的 EXE，无法在应用内安装新的 Python 包（没有 pip 环境可装）。"
        "请在项目源码里把对应依赖加入 requirements-exe-ai.txt，然后重新运行 "
        "build_exe.bat 或 build_onefile.bat 重新打包。");
}

}  // namespace aims::pypkg
