add_library(spu_trace STATIC names.cpp jsonl.cpp rpcs3.cpp report.cpp)
target_link_libraries(spu_trace PUBLIC spu_timing PRIVATE spu_warnings)
# What downstream tools link, with <spu/spu.hpp>.
add_library(spu::spu ALIAS spu_trace)
