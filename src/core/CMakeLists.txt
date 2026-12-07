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
  exec/step.cpp
  softfloat/f32_ext.cpp
  softfloat/estimate.cpp
  softfloat/convert.cpp
  softfloat/f64.cpp
  channel/channels.cpp
  channel/events.cpp
  channel/mmio.cpp
  channel/isolation.cpp
  mfc/queues.cpp
  mfc/storage.cpp
  mfc/engine.cpp)
target_include_directories(spu_core PUBLIC
  ${PROJECT_SOURCE_DIR}/include
  ${PROJECT_BINARY_DIR}/generated)
target_link_libraries(spu_core PRIVATE spu_warnings)
