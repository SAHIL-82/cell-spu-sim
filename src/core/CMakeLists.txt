add_library(spu_core STATIC
  elf_loader.cpp
  local_store.cpp
  version.cpp
  isa/decoder.cpp
  isa/disassembler.cpp
  exec/execute.cpp
  exec/integer.cpp
  exec/permute.cpp
  exec/loadstore.cpp
  exec/branch.cpp
  exec/control.cpp
  exec/float.cpp
  exec/step.cpp)
target_include_directories(spu_core PUBLIC
  ${PROJECT_SOURCE_DIR}/include
  ${PROJECT_BINARY_DIR}/generated)
target_link_libraries(spu_core PRIVATE spu_warnings)
