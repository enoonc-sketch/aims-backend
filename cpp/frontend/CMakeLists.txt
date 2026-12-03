# AIMS C++ frontend — Stage 6: Qt Widgets, 14 pages, Qt Charts.
# Charts come from the system Qt 6.4.2 (apt qt6-charts-dev); the backend
# vcpkg manifest (cpp/vcpkg.json) is NOT touched for frontend deps.
# Standalone configure (fast iteration) is supported; as a subdirectory
# of cpp/ the top-level project() applies instead.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  cmake_minimum_required(VERSION 3.25)
  project(aims_frontend_standalone VERSION 0.1.0 LANGUAGES CXX)
  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)
endif()
# The top-level cpp/CMakeLists.txt calls enable_testing() AFTER
# add_subdirectory(frontend); without this, add_test() below is silently
# ignored and the frontend suite never appears in ctest.
enable_testing()

find_package(Qt6 REQUIRED COMPONENTS Widgets Network Charts Test)

# Stage 6: the UI code (everything except main()) is a static library so
# the single-process app (cpp/app, `aims`) can reuse the login dialog,
# main window, pages and API client without a second process. The
# standalone `aims_frontend` binary keeps working unchanged for dev runs
# against a remote backend.
add_library(aims_frontend_lib STATIC
    src/api_client.cpp
    src/trend_chart.cpp
    src/pages.cpp
    src/login_dialog.cpp
    src/main_window.cpp
    src/single_instance.cpp
)
target_include_directories(aims_frontend_lib PUBLIC src)
target_link_libraries(aims_frontend_lib PUBLIC Qt6::Widgets Qt6::Network Qt6::Charts)
set_target_properties(aims_frontend_lib PROPERTIES
    AUTOMOC ON
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)

add_executable(aims_frontend src/main.cpp)
target_link_libraries(aims_frontend PRIVATE aims_frontend_lib)
set_target_properties(aims_frontend PROPERTIES
    AUTOMOC ON
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)

# Qt Test suite: login/api helpers, all 14 pages construct offscreen,
# 10k-point trend chart performance, single-instance lock.
add_executable(aims_frontend_test
    tests/test_frontend.cpp
)
target_link_libraries(aims_frontend_test PRIVATE aims_frontend_lib Qt6::Test)
set_target_properties(aims_frontend_test PROPERTIES
    AUTOMOC ON
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)
add_test(NAME frontend_qt_test COMMAND aims_frontend_test)
set_tests_properties(frontend_qt_test PROPERTIES
    TIMEOUT 300
    # R16 fix (CI #28): Qt Test printed NOTHING in the #28 log — no banner,
    # no PASS/FAIL!/Totals — yet qExec returned 1. On Windows,
    # QPlainTestLogger sends all output to OutputDebugStringA when the
    # process has no console window (Qt 6.8 qplaintestlogger.cpp
    # outputMessage; QtPrivate::shouldLogToStderr() is false under CTest
    # on the runner), so CTest never sees it. QT_FORCE_STDERR_LOGGING=1
    # is Qt's documented override (qlogging.cpp shouldLogToStderr) and
    # forces the output onto stderr, where CTest captures it. This does
    # NOT fix the one failing test itself — it makes the next run's log
    # finally print its FAIL! line so R17 can fix the real failure.
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_FORCE_STDERR_LOGGING=1"
)
