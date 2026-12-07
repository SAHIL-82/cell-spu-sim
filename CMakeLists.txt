cmake_minimum_required(VERSION 3.24)
project(cell_spu_sim VERSION 0.0.0 LANGUAGES CXX)

# Link each static library once (CMake 3.29+).
if(POLICY CMP0156)
  cmake_policy(SET CMP0156 NEW)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(SPU_SANITIZE "Build with AddressSanitizer and UBSan" OFF)
if(SPU_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

# Warnings apply to our targets only, not to fetched dependencies.
add_library(spu_warnings INTERFACE)
target_compile_options(spu_warnings INTERFACE
  -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)

include(cmake/GenerateIsa.cmake)
spu_generate_isa(${PROJECT_SOURCE_DIR}/references ${PROJECT_BINARY_DIR}/generated)
spu_generate_estimates(${PROJECT_SOURCE_DIR}/references ${PROJECT_BINARY_DIR}/generated)

add_subdirectory(src/core)
add_subdirectory(src/timing)
add_subdirectory(src/trace)
add_subdirectory(src/cli)

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
