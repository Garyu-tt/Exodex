# Exodex R002 contract prototype (synthetic data only). Self-contained: does not
# touch or require the repository's future top-level build.
cmake_minimum_required(VERSION 3.20)
project(ExodexR002Dag LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(exodex_dag STATIC src/dag.cpp)
target_include_directories(exodex_dag PUBLIC include)
if(MSVC)
  target_compile_options(exodex_dag PRIVATE /W4 /WX)
else()
  target_compile_options(exodex_dag PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

find_package(Threads REQUIRED)
enable_testing()
add_executable(exodex_dag_tests tests/dag_tests.cpp)
target_link_libraries(exodex_dag_tests PRIVATE exodex_dag Threads::Threads)
if(MSVC)
  target_compile_options(exodex_dag_tests PRIVATE /W4 /WX)
else()
  target_compile_options(exodex_dag_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME exodex.r002.dag COMMAND exodex_dag_tests)
