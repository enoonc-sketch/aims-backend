find_package(Qt6 REQUIRED COMPONENTS Widgets)

add_executable(aims_frontend src/main.cpp)
target_link_libraries(aims_frontend PRIVATE Qt6::Widgets)
