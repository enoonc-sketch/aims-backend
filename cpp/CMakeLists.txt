# AIMS C++ / Qt full rewrite — Stage 0 skeleton
# Branch: qt-fullrewrite (parallel to Python main, never merged until Stage 7).
# Stage 0 scope (see aims-qt-fullrewrite-plan.md §5): CMake + vcpkg manifest,
# Drogon HTTP skeleton (/health only), Qt Widgets empty shell, GoogleTest smoke.
# No auth, no DB, no business logic yet — those are Stages 1+.

cmake_minimum_required(VERSION 3.25)
project(aims_cpp VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Windows: windows.h defines min/max macros that break std::min/std::max
# (MSVC C2589, CI run #7 attempt 2). Define NOMINMAX for every target in
# this tree; the (std::min)() parenthesised form is also used at the sites
# CI flagged, as defence in depth.
if(WIN32)
  add_compile_definitions(NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()

# Windows: vcpkg manifest mode provides Drogon/GTest/Qt when the toolchain
# file is passed (-DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake).
# Linux sandbox: the same toolchain file is required too (T decision
# 2026-11-24): libpqxx is always the latest version via vcpkg, and the
# backend CMakeLists hard-fails without a config-provided libpqxx — the
# Ubuntu system libpqxx 7.8.1 build path is no longer supported.
# ---- Security hardening (compiler / linker) ----
option(AIMS_HARDENING "Enable compiler/linker security hardening" ON)
option(AIMS_SANITIZERS "Build with AddressSanitizer + UBSan (debug/CI only)" OFF)
if(AIMS_HARDENING)
  if(MSVC)
    add_compile_options(/guard:cf /sdl /GS /Qspectre /W4)
    add_link_options(/guard:cf /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /CETCOMPAT)
  else()
    add_compile_options(-Wall -Wextra -Wformat=2 -Werror=format-security
                        -fstack-protector-strong -fstack-clash-protection -fPIE)
    add_compile_definitions($<$<NOT:$<CONFIG:Debug>>:_FORTIFY_SOURCE=3>
                            _GLIBCXX_ASSERTIONS)
    if(NOT APPLE)
      add_link_options(-pie -Wl,-z,relro,-z,now,-z,noexecstack)
    endif()
  endif()
endif()
if(AIMS_SANITIZERS AND NOT MSVC)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

option(AIMS_BUILD_FRONTEND "Build the Qt Widgets frontend shell" ON)
option(AIMS_BUILD_TESTS "Build the GoogleTest smoke tests" ON)

add_subdirectory(backend)
if(AIMS_BUILD_FRONTEND)
    add_subdirectory(frontend)
    # Stage 6: single-process app (Qt frontend + in-process Drogon backend).
    # Needs the frontend library; skipped when the frontend is off.
    add_subdirectory(app)
endif()
if(AIMS_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
