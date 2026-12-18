cmake_minimum_required(VERSION 3.16)
project(sdsu_wayfinder_cpp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(gmcs_route gmcs_route.cpp)
target_include_directories(gmcs_route PRIVATE include)

add_executable(wayfinder_server server.cpp)
target_include_directories(wayfinder_server PRIVATE include)
if (WIN32)
    target_link_libraries(wayfinder_server PRIVATE ws2_32)
endif()

add_executable(build_demo_data build_demo_data.cpp)
target_include_directories(build_demo_data PRIVATE include)

add_executable(test_backend tests/test_backend.cpp)
target_include_directories(test_backend PRIVATE include)

add_executable(test_server tests/test_server.cpp)
target_include_directories(test_server PRIVATE include)

add_executable(test_data_structures tests/test_data_structures.cpp)
target_include_directories(test_data_structures PRIVATE include)
