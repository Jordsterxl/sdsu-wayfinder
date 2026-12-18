cmake_minimum_required(VERSION 3.16)
project(sdsu_wayfinder_cpp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Threads REQUIRED)

# Campus graph used by the tests (they also find it on their own when run by hand).
set(WAYFINDER_GRAPH ${CMAKE_CURRENT_SOURCE_DIR}/../backend/sdsu_campus_graph.json)

# End-to-end demo: schedule -> BST -> search -> A* -> cache (also run by ctest).
add_executable(wayfinder_demo main.cpp)
target_include_directories(wayfinder_demo PRIVATE include)

add_executable(gmcs_route gmcs_route.cpp)
target_include_directories(gmcs_route PRIVATE include)

add_executable(wayfinder_server server.cpp)
target_include_directories(wayfinder_server PRIVATE include)
target_link_libraries(wayfinder_server PRIVATE Threads::Threads)
if (WIN32)
    target_link_libraries(wayfinder_server PRIVATE ws2_32)
endif()

add_executable(build_demo_data build_demo_data.cpp)
target_include_directories(build_demo_data PRIVATE include)

add_executable(test_backend tests/test_backend.cpp)
target_include_directories(test_backend PRIVATE include)

add_executable(test_server tests/test_server.cpp)
target_include_directories(test_server PRIVATE include)
target_link_libraries(test_server PRIVATE Threads::Threads)

add_executable(test_data_structures tests/test_data_structures.cpp)
target_include_directories(test_data_structures PRIVATE include)
target_link_libraries(test_data_structures PRIVATE Threads::Threads)

# `ctest` (or `ctest -C Release` with Visual Studio) runs all three suites.
enable_testing()
add_test(NAME backend COMMAND test_backend ${WAYFINDER_GRAPH})
add_test(NAME server COMMAND test_server ${WAYFINDER_GRAPH})
add_test(NAME data_structures COMMAND test_data_structures ${WAYFINDER_GRAPH})
add_test(NAME end_to_end_demo COMMAND wayfinder_demo ${WAYFINDER_GRAPH} --now 09:30)

# Timing numbers for the report: build/benchmark (not run by ctest).
add_executable(benchmark tests/benchmark.cpp)
target_include_directories(benchmark PRIVATE include)
target_link_libraries(benchmark PRIVATE Threads::Threads)
