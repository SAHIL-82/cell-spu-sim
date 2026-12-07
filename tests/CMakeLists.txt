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

spu_add_test(core_tests core/version_test.cpp)
spu_add_test(reference_tests
  references/tables_test.cpp
  references/estimate_lut_test.cpp)
