find_package(Drogon REQUIRED)
find_package(Jsoncpp REQUIRED)
find_package(OpenSSL REQUIRED)

# libpqxx: always the latest version via its config package (vcpkg).
# T decision 2026-11-24: no fallback to the Ubuntu system libpqxx 7.8.1 —
# that build path (which needed C++17 for its exception-constructor ABI)
# is no longer supported. A local build without a config-provided libpqxx
# fails here on purpose; install it via vcpkg (same as CI) instead.
find_package(libpqxx CONFIG REQUIRED)
set(AIMS_PQXX_TARGET libpqxx::pqxx)

# sqlite3: vcpkg provides unofficial-sqlite3 config; a Linux system install
# provides headers + lib only, so fall back to an interface target.
find_package(unofficial-sqlite3 CONFIG QUIET)
if(unofficial-sqlite3_FOUND)
  set(AIMS_SQLITE3_TARGET unofficial::sqlite3::sqlite3)
else()
  find_path(SQLITE3_INCLUDE_DIR NAMES sqlite3.h REQUIRED)
  find_library(SQLITE3_LIBRARY NAMES sqlite3 REQUIRED)
  add_library(aims_sqlite3 INTERFACE IMPORTED)
  target_include_directories(aims_sqlite3 INTERFACE ${SQLITE3_INCLUDE_DIR})
  target_link_libraries(aims_sqlite3 INTERFACE ${SQLITE3_LIBRARY})
  set(AIMS_SQLITE3_TARGET aims_sqlite3)
endif()

# Embed the SQLite DDL snapshot as a C++ raw string (schema_sql.h).
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/schema/aims_schema_sqlite.sql _aims_schema_sql)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/schema_sql.h
  "#pragma once\nstatic const char kAimsSchemaSql[] = R\"AIMS_SCHEMA(${_aims_schema_sql})AIMS_SCHEMA\";\n")

# Embed the diagnosis rule pack (diagnosis_rules.h) the same way.
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/cores/diagnosis_rules.json _aims_rules_json)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/diagnosis_rules.h
  "#pragma once\nstatic const char kDiagnosisRulesJson[] = R\"AIMS_RULES(${_aims_rules_json})AIMS_RULES\";\n")

# Embed the health-score weights pack (health_weights.h) the same way.
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/cores/health_weights.json _aims_health_json)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/health_weights.h
  "#pragma once\nstatic const char kHealthWeightsJson[] = R\"AIMS_HEALTH(${_aims_health_json})AIMS_HEALTH\";\n")

# Embed the built-in template pack (builtin_templates.h) the same way.
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/cores/builtin_templates.json _aims_builtin_tpl_json)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/builtin_templates.h
  "#pragma once\nstatic const char kBuiltinTemplatesJson[] = R\"AIMS_TPL(${_aims_builtin_tpl_json})AIMS_TPL\";\n")

# libmodbus (Modbus TCP/RTU acquisition): vcpkg provides a config package
# (libmodbusConfig.cmake); NOTE its imported target is plain `modbus`, NOT
# `libmodbus::libmodbus` — the namespaced form does not exist and fails at
# generate time (verified against the installed vcpkg config, 2026-11-24).
# A Linux system install provides headers + lib only, so fall back to an
# interface target; when neither is present the built-in TCP fallback in
# modbus_client.cpp is used (AIMS_HAVE_MODBUS stays undefined) and RTU
# reports unavailable at runtime.
find_package(libmodbus CONFIG QUIET)
if(libmodbus_FOUND)
  set(AIMS_MODBUS_TARGET modbus)
  set(AIMS_HAVE_MODBUS TRUE)
else()
  find_path(MODBUS_INCLUDE_DIR NAMES modbus/modbus.h)
  find_library(MODBUS_LIBRARY NAMES modbus)
  if(MODBUS_INCLUDE_DIR AND MODBUS_LIBRARY)
    add_library(aims_modbus INTERFACE IMPORTED)
    target_include_directories(aims_modbus INTERFACE ${MODBUS_INCLUDE_DIR})
    target_link_libraries(aims_modbus INTERFACE ${MODBUS_LIBRARY})
    set(AIMS_MODBUS_TARGET aims_modbus)
    set(AIMS_HAVE_MODBUS TRUE)
  else()
    set(AIMS_MODBUS_TARGET "")
    set(AIMS_HAVE_MODBUS FALSE)
  endif()
endif()

# ONNX Runtime (IsolationForest inference): vcpkg config package, or a
# system install, or -DONNXRUNTIME_ROOT=<dir> (headers + lib). When absent
# the L3 scorer compiles to a stub that reports unavailable and the
# detector skips L3, exactly as Python does with no trained model.
find_package(onnxruntime CONFIG QUIET)
if(onnxruntime_FOUND)
  set(AIMS_ONNX_TARGET onnxruntime::onnxruntime)
  set(AIMS_HAVE_ONNX TRUE)
else()
  if(DEFINED ONNXRUNTIME_ROOT)
    find_path(ONNX_INCLUDE_DIR NAMES onnxruntime_cxx_api.h PATHS ${ONNXRUNTIME_ROOT}/include NO_DEFAULT_PATH)
    find_library(ONNX_LIBRARY NAMES onnxruntime PATHS ${ONNXRUNTIME_ROOT}/lib NO_DEFAULT_PATH)
  else()
    find_path(ONNX_INCLUDE_DIR NAMES onnxruntime_cxx_api.h)
    find_library(ONNX_LIBRARY NAMES onnxruntime)
  endif()
  if(ONNX_INCLUDE_DIR AND ONNX_LIBRARY)
    add_library(aims_onnxruntime INTERFACE IMPORTED)
    target_include_directories(aims_onnxruntime INTERFACE ${ONNX_INCLUDE_DIR})
    target_link_libraries(aims_onnxruntime INTERFACE ${ONNX_LIBRARY})
    set(AIMS_ONNX_TARGET aims_onnxruntime)
    set(AIMS_HAVE_ONNX TRUE)
  else()
    set(AIMS_ONNX_TARGET "")
    set(AIMS_HAVE_ONNX FALSE)
  endif()
endif()

# libcurl (model/core/engine downloads): vcpkg provides a config package
# (CURL::libcurl); a Linux system install provides headers + lib only, so
# fall back to an interface target.
find_package(CURL CONFIG QUIET)
if(CURL_FOUND)
  set(AIMS_CURL_TARGET CURL::libcurl)
else()
  find_path(CURL_INCLUDE_DIR NAMES curl/curl.h REQUIRED)
  find_library(CURL_LIBRARY NAMES curl REQUIRED)
  add_library(aims_curl INTERFACE IMPORTED)
  target_include_directories(aims_curl INTERFACE ${CURL_INCLUDE_DIR})
  target_link_libraries(aims_curl INTERFACE ${CURL_LIBRARY})
  set(AIMS_CURL_TARGET aims_curl)
endif()

# zlib (engine ZIP extraction): vcpkg provides a config package
# (ZLIB::ZLIB); a Linux system install provides headers + lib only, so fall
# back to an interface target.
find_package(ZLIB CONFIG QUIET)
if(ZLIB_FOUND)
  set(AIMS_ZLIB_TARGET ZLIB::ZLIB)
else()
  find_path(ZLIB_INCLUDE_DIR NAMES zlib.h REQUIRED)
  find_library(ZLIB_LIBRARY NAMES z REQUIRED)
  add_library(aims_zlib INTERFACE IMPORTED)
  target_include_directories(aims_zlib INTERFACE ${ZLIB_INCLUDE_DIR})
  target_link_libraries(aims_zlib INTERFACE ${ZLIB_LIBRARY})
  set(AIMS_ZLIB_TARGET aims_zlib)
endif()

add_library(aims_core
  src/util_time.cpp
  src/crypto_bcrypt.cpp
  src/crypto_jwt.cpp
  src/config.cpp
  src/db.cpp
  src/migrate.cpp
  src/seeds.cpp
  src/audit.cpp
  src/password_policy.cpp
  src/auth_service.cpp
  src/data_quality.cpp
  src/maintenance_window.cpp
  src/alarm_suppression.cpp
  src/diagnosis.cpp
  src/alarms_hooks.cpp
  src/data_chain.cpp
  src/comm_test.cpp
  src/chain_trace.cpp
  src/tray_summary.cpp
  src/ts_profiler.cpp
  src/forecasting.cpp
  src/anomaly.cpp
  src/onnx_if.cpp
  src/ingest_spool.cpp
  src/data_continuity.cpp
  src/modbus_client.cpp
  src/download_mirrors.cpp
  src/model_downloader.cpp
  src/model_registry.cpp
  src/llm_engine.cpp
  src/rag.cpp
  src/ai_cores.cpp
  src/ai_generate.cpp
  src/analysis_reading.cpp
  src/roi_analysis.cpp
  src/lab_analysis.cpp
  src/device_selection.cpp
  src/device_search.cpp
  src/ai_context.cpp
  src/repair_feedback.cpp
  src/studio_data.cpp
  src/system_info.cpp
  src/model_recommend.cpp
  src/engine_installer.cpp
  src/py_packages.cpp
  src/table_import.cpp
  src/crypto_fernet.cpp
  src/ssrf_guard.cpp
  src/settings_registry.cpp
  src/data_health.cpp
  src/pdf_text.cpp
  src/template_center.cpp
  src/measurement_import.cpp
  src/metrics.cpp
  src/server.cpp
  src/controllers/stage4_common.cpp
)
target_include_directories(aims_core PUBLIC src ${CMAKE_CURRENT_BINARY_DIR})
# NOTE: link imported targets, not bare names. Bare `pqxx`/`crypto`/`ssl`
# only resolve when system dev packages happen to be installed; on Windows
# (vcpkg) they fail with C1083/LNK1181 (CI run #9). Imported targets carry
# the include dirs with them.
target_link_libraries(aims_core PUBLIC Drogon::Drogon Jsoncpp_lib ${AIMS_SQLITE3_TARGET} ${AIMS_PQXX_TARGET} OpenSSL::Crypto OpenSSL::SSL ${AIMS_MODBUS_TARGET} ${AIMS_ONNX_TARGET} ${AIMS_CURL_TARGET} ${AIMS_ZLIB_TARGET})
# Winsock (ssrf_guard / system_controller / modbus_client / comm_test use
# socket APIs on Windows): link Ws2_32 explicitly instead of relying on it
# arriving transitively via Drogon/trantor.
if(WIN32)
  target_link_libraries(aims_core PRIVATE ws2_32)
endif()
if(AIMS_HAVE_MODBUS)
  target_compile_definitions(aims_core PUBLIC AIMS_HAVE_MODBUS)
endif()
if(AIMS_HAVE_ONNX)
  target_compile_definitions(aims_core PUBLIC AIMS_HAVE_ONNXRUNTIME)
endif()
# C++ standard: project-wide C++20 (T decision 2026-11-24, supersedes the
# old conditional C++17/C++20 split). libpqxx is always the latest version
# (vcpkg, unpinned): 7.9+ headers use std::ranges / std::remove_cvref_t /
# std::same_as and require C++20. The Ubuntu system libpqxx 7.8.1 build path
# (whose exception-constructor ABI needed C++17) is no longer supported —
# local builds must use vcpkg / the same latest version as CI, never the
# system old package. Top-level CMAKE_CXX_STANDARD is already 20; this
# explicit pin prevents a future regression to C++17 for this target.
set_property(TARGET aims_core PROPERTY CXX_STANDARD 20)

# Controllers are compiled into the executable (not the static lib): Drogon
# HttpControllers self-register via a static initializer, and the linker
# drops unreferenced objects from a static archive.
add_executable(aims_backend src/main.cpp
  src/controllers/controller_common.cpp
  src/controllers/auth_controller.cpp
  src/controllers/devices_controller.cpp
  src/controllers/measurements_controller.cpp
  src/controllers/alarms_controller.cpp
  src/controllers/ai_controller.cpp
  src/controllers/ai_feedback_controller.cpp
  src/controllers/ai_devices_controller.cpp
  src/controllers/ai_studio_controller.cpp
  src/controllers/knowledge_controller.cpp
  src/controllers/dashboard_controller.cpp
  src/controllers/communication_controller.cpp
  src/controllers/assets_controller.cpp
  src/controllers/calibration_controller.cpp
  src/controllers/lab_controller.cpp
  src/controllers/analysis_controller.cpp
  src/controllers/maintenance_controller.cpp
  src/controllers/windows_controller.cpp
  src/controllers/gateways_controller.cpp
  src/controllers/external_controller.cpp
  src/controllers/system_controller.cpp
  src/controllers/templates_controller.cpp
  src/controllers/industrial_controller.cpp
  src/controllers/import_validation_controller.cpp)
target_include_directories(aims_backend PRIVATE src)
target_link_libraries(aims_backend PRIVATE aims_core)

add_executable(jwt_tool src/jwt_tool.cpp src/crypto_jwt.cpp src/util_time.cpp)
target_include_directories(jwt_tool PRIVATE src)
target_link_libraries(jwt_tool PRIVATE OpenSSL::Crypto)
