add_library(spu_timing STATIC machine.cpp)
target_link_libraries(spu_timing PUBLIC spu_core PRIVATE spu_warnings)
