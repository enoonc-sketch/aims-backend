find_package(Drogon REQUIRED)
find_package(Jsoncpp REQUIRED)

add_executable(aims_backend src/main.cpp)
target_include_directories(aims_backend PRIVATE src)
target_link_libraries(aims_backend PRIVATE Drogon::Drogon Jsoncpp_lib)
