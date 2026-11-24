find_package(Drogon REQUIRED)
find_package(Jsoncpp REQUIRED)

# Embed the SQLite DDL snapshot as a C++ raw string (schema_sql.h).
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/schema/aims_schema_sqlite.sql _aims_schema_sql)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/schema_sql.h
  "#pragma once\nstatic const char kAimsSchemaSql[] = R\"AIMS_SCHEMA(${_aims_schema_sql})AIMS_SCHEMA\";\n")

# Embed the diagnosis rule pack (diagnosis_rules.h) the same way.
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/cores/diagnosis_rules.json _aims_rules_json)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/diagnosis_rules.h
  "#pragma once\nstatic const char kDiagnosisRulesJson[] = R\"AIMS_RULES(${_aims_rules_json})AIMS_RULES\";\n")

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
)
target_include_directories(aims_core PUBLIC src ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(aims_core PUBLIC Drogon::Drogon Jsoncpp_lib sqlite3 pqxx crypto ssl)
# libpqxx 7.8.1 (Ubuntu) is built with C++17: its exception constructors take
# one argument, while the C++20 headers declare a two-argument form with a
# defaulted std::source_location. Compiling this target as C++17 makes the
# headers match the shipped binary. (Everything here is C++17-clean.)
set_property(TARGET aims_core PROPERTY CXX_STANDARD 17)

# Controllers are compiled into the executable (not the static lib): Drogon
# HttpControllers self-register via a static initializer, and the linker
# drops unreferenced objects from a static archive.
add_executable(aims_backend src/main.cpp
  src/controllers/controller_common.cpp
  src/controllers/auth_controller.cpp
  src/controllers/devices_controller.cpp
  src/controllers/measurements_controller.cpp
  src/controllers/alarms_controller.cpp)
target_include_directories(aims_backend PRIVATE src)
target_link_libraries(aims_backend PRIVATE aims_core)

add_executable(jwt_tool src/jwt_tool.cpp src/crypto_jwt.cpp src/util_time.cpp)
target_include_directories(jwt_tool PRIVATE src)
target_link_libraries(jwt_tool PRIVATE crypto)
