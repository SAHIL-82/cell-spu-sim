add_library(spu_timing STATIC machine.cpp pipeline.cpp issue.cpp front_end.cpp)
target_link_libraries(spu_timing PUBLIC spu_core PRIVATE spu_warnings)
