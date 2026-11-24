find_package(Drogon REQUIRED)
find_package(Jsoncpp REQUIRED)
find_package(OpenSSL REQUIRED)

# libpqxx: vcpkg provides a config package (libpqxx::pqxx); a Linux system
# install provides headers + lib only, so fall back to an interface target.
find_package(libpqxx CONFIG QUIET)
if(libpqxx_FOUND)
  set(AIMS_PQXX_TARGET libpqxx::pqxx)
else()
  find_path(PQXX_INCLUDE_DIR NAMES pqxx/pqxx REQUIRED)
  find_library(PQXX_LIBRARY NAMES pqxx REQUIRED)
  add_library(aims_pqxx INTERFACE IMPORTED)
  target_include_directories(aims_pqxx INTERFACE ${PQXX_INCLUDE_DIR})
  target_link_libraries(aims_pqxx INTERFACE ${PQXX_LIBRARY})
  set(AIMS_PQXX_TARGET aims_pqxx)
endif()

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
# NOTE: link imported targets, not bare names. Bare `pqxx`/`crypto`/`ssl`
# only resolve when system dev packages happen to be installed; on Windows
# (vcpkg) they fail with C1083/LNK1181 (CI run #9). Imported targets carry
# the include dirs with them.
target_link_libraries(aims_core PUBLIC Drogon::Drogon Jsoncpp_lib ${AIMS_SQLITE3_TARGET} ${AIMS_PQXX_TARGET} OpenSSL::Crypto OpenSSL::SSL)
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
target_link_libraries(jwt_tool PRIVATE OpenSSL::Crypto)
