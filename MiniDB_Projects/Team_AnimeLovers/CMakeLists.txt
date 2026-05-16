cmake_minimum_required(VERSION 3.10)
project(MiniDB CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_FLAGS_RELEASE "-O2")

find_package(Threads REQUIRED)
include_directories(src)

# Core engine (everything except entry points).
add_library(minidb_core
  src/storage.cpp src/bplustree.cpp src/parser.cpp
  src/transaction.cpp src/engine.cpp)
target_link_libraries(minidb_core PUBLIC Threads::Threads)

add_executable(minidb src/main.cpp)
target_link_libraries(minidb PRIVATE minidb_core)

add_executable(minidb_tests tests/test.cpp)
target_link_libraries(minidb_tests PRIVATE minidb_core)

add_executable(benchmark benchmark.cpp)
target_link_libraries(benchmark PRIVATE minidb_core)

enable_testing()
add_test(NAME minidb_tests COMMAND minidb_tests)
