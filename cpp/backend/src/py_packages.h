// Python-package catalog for the local-AI stack — mirrors
// app/services/py_packages.py.
//
// The C++ backend is a native binary (analogous to Python's frozen EXE):
// there is no pip environment to install into, so installable is always
// false and install_package() refuses with the same message Python gives
// inside a frozen EXE. "installed" for the llama-cpp-python entries means
// the native libllama is available; "bundled" means it shipped with this
// binary.
#pragma once

#include <string>

#include <nlohmann/json.hpp>

namespace aims::pypkg {

// The C++ backend is a native binary — no pip environment.
inline constexpr bool kIsFrozen = true;

nlohmann::json list_packages(bool llama_available);
bool is_known_package(const std::string &package_id);

// Always refuses (frozen / native binary). Throws std::runtime_error with
// the same Chinese message Python's install_package() gives in a frozen EXE.
[[noreturn]] void install_package(const std::string &package_id);

}  // namespace aims::pypkg
