find_package(GTest REQUIRED)

add_executable(aims_smoke_test test_smoke.cpp)
target_include_directories(aims_smoke_test PRIVATE ../backend/src)
target_link_libraries(aims_smoke_test PRIVATE GTest::gtest GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(aims_smoke_test)
