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

# Windows: vcpkg manifest mode provides Drogon/GTest/Qt when the toolchain
# file is passed (-DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake).
# Linux sandbox: system packages (libdrogon-dev, qt6-base-dev, libgtest-dev)
# satisfy the same find_package() calls, no vcpkg needed.
option(AIMS_BUILD_FRONTEND "Build the Qt Widgets frontend shell" ON)
option(AIMS_BUILD_TESTS "Build the GoogleTest smoke tests" ON)

add_subdirectory(backend)
if(AIMS_BUILD_FRONTEND)
    add_subdirectory(frontend)
endif()
if(AIMS_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
