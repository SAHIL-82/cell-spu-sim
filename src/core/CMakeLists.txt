add_library(spu_core STATIC version.cpp)
target_include_directories(spu_core PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(spu_core PRIVATE spu_warnings)
