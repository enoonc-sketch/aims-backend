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

add_executable(aims_stage4_test test_stage4.cpp
  ../backend/src/controllers/controller_common.cpp)
target_include_directories(aims_stage4_test PRIVATE ../backend/src ${CMAKE_BINARY_DIR}/backend)
target_link_libraries(aims_stage4_test PRIVATE aims_core GTest::gtest GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(aims_smoke_test)
gtest_discover_tests(aims_bcrypt_test)
gtest_discover_tests(aims_jwt_test)
gtest_discover_tests(aims_auth_test)
gtest_discover_tests(aims_chain_test)
gtest_discover_tests(aims_stage2_test)
gtest_discover_tests(aims_stage3_test)
gtest_discover_tests(aims_stage4_test)
