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

include(GoogleTest)
gtest_discover_tests(aims_smoke_test)
gtest_discover_tests(aims_bcrypt_test)
gtest_discover_tests(aims_jwt_test)
gtest_discover_tests(aims_auth_test)
gtest_discover_tests(aims_chain_test)
