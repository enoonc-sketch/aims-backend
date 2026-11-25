# AIMS single-process app — Stage 6 (plan §3.2).
# One binary: Qt Widgets frontend + the Drogon HTTP backend running in an
# in-process thread, talking to each other over http://127.0.0.1:<port>.
# The standalone `aims_backend` and `aims_frontend` binaries keep working
# for dev / comparison runs; this is the shipped product binary.
#
# Controller sources are listed here (same list as backend/CMakeLists.txt):
# Drogon HttpControllers self-register via static initializers, and the
# linker drops unreferenced objects from a static archive — so the
# controllers must be compiled into this executable, not only into
# libaims_core.
cmake_minimum_required(VERSION 3.25)

# The top-level cpp/CMakeLists.txt calls enable_testing() AFTER
# add_subdirectory(app); without this, add_test() below is silently
# ignored and the app suite never appears in ctest (same trap as the
# frontend in stage 5, §3.4).
enable_testing()

find_package(Qt6 REQUIRED COMPONENTS Widgets Network Charts)

set(AIMS_CONTROLLER_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/controller_common.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/auth_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/devices_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/measurements_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/alarms_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/ai_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/ai_feedback_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/ai_devices_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/ai_studio_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/knowledge_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/dashboard_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/communication_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/assets_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/calibration_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/lab_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/analysis_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/maintenance_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/windows_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/gateways_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/external_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/system_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/templates_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/industrial_controller.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers/import_validation_controller.cpp
)

add_executable(aims
    src/main.cpp
    ${AIMS_CONTROLLER_SOURCES}
)
target_include_directories(aims PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/controllers
)
target_link_libraries(aims PRIVATE aims_core aims_frontend_lib Qt6::Widgets)
set_target_properties(aims PROPERTIES
    AUTOMOC ON
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)

# ONNX Runtime DLLs next to the exe (Windows, NuGet fallback only):
# when onnxruntime comes from vcpkg, the toolchain's applocal step copies
# its DLLs next to the exe automatically; when it comes from
# -DONNXRUNTIME_ROOT (official NuGet package, see the CI workflow header),
# nothing copies them, and the exe fails to start (missing
# onnxruntime.dll) — the smoke test and package-windows.ps1 both need it
# here. The .lib is linked from ${ONNXRUNTIME_ROOT}/lib; the DLLs are laid
# out in the same directory by the workflow's NuGet step.
if(WIN32 AND DEFINED ONNXRUNTIME_ROOT)
    foreach(_ort_dll onnxruntime.dll onnxruntime_providers_shared.dll)
        if(EXISTS "${ONNXRUNTIME_ROOT}/lib/${_ort_dll}")
            add_custom_command(TARGET aims POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${ONNXRUNTIME_ROOT}/lib/${_ort_dll}"
                    $<TARGET_FILE_DIR:aims>
                COMMENT "Copying ${_ort_dll} next to aims.exe")
        endif()
    endforeach()
endif()

# Smoke test: `aims --init-only` must init a fresh database and write the
# install report the Inno installer reads (see docs/install.md). Runs the
# real binary against a throwaway DB in the build tree — no GUI needed.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND)
    add_test(NAME app_init_only
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/smoke_init_only.py
            $<TARGET_FILE:aims>
    )
    set_tests_properties(app_init_only PROPERTIES TIMEOUT 120)
endif()
