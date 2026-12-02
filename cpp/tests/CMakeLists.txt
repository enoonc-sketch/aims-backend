find_package(GTest REQUIRED)
find_package(OpenSSL REQUIRED)

add_executable(aims_smoke_test test_smoke.cpp)
target_include_directories(aims_smoke_test PRIVATE ../backend/src)
target_link_libraries(aims_smoke_test PRIVATE GTest::gtest GTest::gtest_main)

add_executable(aims_bcrypt_test test_bcrypt.cpp ../backend/src/crypto_bcrypt.cpp)
target_include_directories(aims_bcrypt_test PRIVATE ../backend/src)
target_link_libraries(aims_bcrypt_test PRIVATE GTest::gtest GTest::gtest_main)

add_executable(aims_jwt_test test_jwt.cpp ../backend/src/crypto_jwt.cpp ../backend/src/util_time.cpp)
target_include_directories(aims_jwt_test PRIVATE ../backend/src)
target_link_libraries(aims_jwt_test PRIVATE GTest::gtest GTest::gtest_main OpenSSL::Crypto)

add_executable(aims_auth_test test_auth_service.cpp)
target_include_directories(aims_auth_test PRIVATE ../backend/src ${CMAKE_BINARY_DIR}/backend)
target_link_libraries(aims_auth_test PRIVATE aims_core GTest::gtest GTest::gtest_main)

add_executable(aims_chain_test test_data_chain.cpp)
target_include_directories(aims_chain_test PRIVATE ../backend/src ${CMAKE_BINARY_DIR}/backend)
target_link_libraries(aims_chain_test PRIVATE aims_core GTest::gtest GTest::gtest_main)

add_executable(aims_stage2_test test_stage2.cpp)
target_include_directories(aims_stage2_test PRIVATE ../backend/src ${CMAKE_BINARY_DIR}/backend)
target_compile_definitions(aims_stage2_test PRIVATE
  AIMS_STAGE2_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
target_link_libraries(aims_stage2_test PRIVATE aims_core GTest::gtest GTest::gtest_main)

add_executable(aims_stage3_test test_stage3.cpp)
target_include_directories(aims_stage3_test PRIVATE ../backend/src ${CMAKE_BINARY_DIR}/backend)
target_link_libraries(aims_stage3_test PRIVATE aims_core GTest::gtest GTest::gtest_main)
# R14 (T3): the crash diagnostic filter in test_stage3.cpp calls
# SymInitialize/StackWalk64/SymFromAddr (DbgHelp) to symbolize the stack
# at the point of the three known SEGFAULTs. DbgHelp.lib ships with the
# Windows SDK; this does not touch any hardening flag.
if(WIN32)
    target_link_libraries(aims_stage3_test PRIVATE DbgHelp)
endif()

add_executable(aims_stage4_test test_stage4.cpp
  ../backend/src/controllers/controller_common.cpp)
target_include_directories(aims_stage4_test PRIVATE ../backend/src ${CMAKE_BINARY_DIR}/backend)
target_link_libraries(aims_stage4_test PRIVATE aims_core GTest::gtest GTest::gtest_main)

# Authorization regression tests (sec3): links the controllers under test
# directly; Drogon self-registration of these controllers is harmless here
# because no app().run() is called.
add_executable(aims_authz_test test_authz.cpp
  ../backend/src/controllers/controller_common.cpp
  ../backend/src/controllers/external_controller.cpp
  ../backend/src/controllers/templates_controller.cpp
  ../backend/src/controllers/communication_controller.cpp
  ../backend/src/controllers/devices_controller.cpp)
target_include_directories(aims_authz_test PRIVATE ../backend/src ${CMAKE_BINARY_DIR}/backend)
target_link_libraries(aims_authz_test PRIVATE aims_core GTest::gtest GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(aims_smoke_test)
gtest_discover_tests(aims_bcrypt_test)
gtest_discover_tests(aims_jwt_test)
gtest_discover_tests(aims_auth_test)
gtest_discover_tests(aims_chain_test)
gtest_discover_tests(aims_stage2_test)
gtest_discover_tests(aims_stage3_test)
gtest_discover_tests(aims_stage4_test)
gtest_discover_tests(aims_authz_test)

# ONNX Runtime DLLs next to the test executables (Windows, NuGet fallback
# only): the aims_core-linked test binaries load onnxruntime.dll at
# startup. Same reasoning as app/CMakeLists.txt — the vcpkg path is
# handled by applocal; the -DONNXRUNTIME_ROOT path needs this explicit
# copy, or ctest fails to start the tests on Windows.
if(WIN32 AND DEFINED ONNXRUNTIME_ROOT)
    foreach(_ort_test aims_auth_test aims_chain_test aims_stage2_test
                     aims_stage3_test aims_stage4_test aims_authz_test)
        foreach(_ort_dll onnxruntime.dll onnxruntime_providers_shared.dll)
            if(EXISTS "${ONNXRUNTIME_ROOT}/lib/${_ort_dll}")
                add_custom_command(TARGET ${_ort_test} POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${ONNXRUNTIME_ROOT}/lib/${_ort_dll}"
                        $<TARGET_FILE_DIR:${_ort_test}>
                    COMMENT "Copying ${_ort_dll} next to ${_ort_test}")
            endif()
        endforeach()
    endforeach()
endif()
