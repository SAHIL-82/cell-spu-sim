include(FetchContent)
FetchContent_Declare(googletest
  URL https://github.com/google/googletest/releases/download/v1.17.0/googletest-1.17.0.tar.gz
  URL_HASH SHA256=65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c
  DOWNLOAD_EXTRACT_TIMESTAMP FALSE
  SYSTEM)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)
include(GoogleTest)

function(spu_add_test name)
  add_executable(${name} ${ARGN})
  target_link_libraries(${name} PRIVATE spu_core spu_warnings GTest::gtest_main)
  target_compile_definitions(${name} PRIVATE
    SPU_REFERENCES_DIR="${PROJECT_SOURCE_DIR}/references")
  gtest_discover_tests(${name} PROPERTIES TIMEOUT 600)
endfunction()

spu_add_test(core_tests
  core/version_test.cpp
  core/vec128_test.cpp
  core/local_store_test.cpp
  core/state_test.cpp
  core/elf_loader_test.cpp
  core/isa_test.cpp
  core/disassembler_test.cpp
  core/integer_test.cpp
  core/permute_test.cpp
  core/loadstore_branch_test.cpp
  core/step_test.cpp
  core/float_single_test.cpp
  core/float_double_test.cpp)
target_include_directories(core_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
spu_add_test(timing_tests
  timing/machine_test.cpp
  timing/issue_test.cpp
  timing/branch_test.cpp
  timing/ls_test.cpp
  timing/equivalence_test.cpp
  timing/interconnect_test.cpp)
target_link_libraries(timing_tests PRIVATE spu_timing)
target_include_directories(timing_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
spu_add_test(system_tests
  system/channel_test.cpp
  system/mfc_test.cpp
  system/control_test.cpp)
target_link_libraries(system_tests PRIVATE spu_timing)
target_include_directories(system_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
spu_add_test(e2e_tests e2e/kernel_test.cpp)
target_link_libraries(e2e_tests PRIVATE spu_timing)
target_include_directories(e2e_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
spu_add_test(reference_tests
  references/tables_test.cpp
  references/estimate_lut_test.cpp)
target_sources(e2e_tests PRIVATE e2e/microbench_test.cpp)
target_link_libraries(e2e_tests PRIVATE spu::spu)
# Writes the microbenchmark ELFs for use with spu_cli.
add_executable(spu_kernels e2e/write_kernels.cpp)
target_link_libraries(spu_kernels PRIVATE spu_core spu_warnings)
target_include_directories(spu_kernels PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
spu_add_test(trace_tests trace/trace_test.cpp)
target_link_libraries(trace_tests PRIVATE spu_debugger)
target_include_directories(trace_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
