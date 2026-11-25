// Minimal dlopen/dlsym/dlclose compatibility for MSVC.
//
// llm_engine.cpp loads libllama at runtime. Linux has <dlfcn.h>; MSVC
// does not, and the project does not add a vcpkg dlfcn-win32 dependency
// just for this. On Windows the same calls map to LoadLibraryA /
// GetProcAddress / FreeLibrary; RTLD_* flags are accepted and ignored
// (RTLD_GLOBAL preload ordering does not apply — the Windows loader
// resolves llama.dll's imports from the application directory, so the
// ggml DLLs sitting next to AIMS.exe are found automatically).
//
// This header is intentionally tiny and local to the backend: it only
// covers what llm_engine.cpp uses.
#pragma once

#ifdef _WIN32
#include <windows.h>

#include <cstdint>

#define RTLD_NOW 0
#define RTLD_LAZY 0
#define RTLD_GLOBAL 0
#define RTLD_LOCAL 0

namespace aims::detail {

inline void *dlopen_compat(const char *path, int /*flags*/) {
    return static_cast<void *>(::LoadLibraryA(path));
}

inline void *dlsym_compat(void *handle, const char *name) {
    if (!handle) return nullptr;
    return reinterpret_cast<void *>(::GetProcAddress(static_cast<HMODULE>(handle), name));
}

inline int dlclose_compat(void *handle) {
    if (!handle) return 0;
    return ::FreeLibrary(static_cast<HMODULE>(handle)) ? 0 : -1;
}

}  // namespace aims::detail

#define dlopen aims::detail::dlopen_compat
#define dlsym aims::detail::dlsym_compat
#define dlclose aims::detail::dlclose_compat
#else
#include <dlfcn.h>
#endif
