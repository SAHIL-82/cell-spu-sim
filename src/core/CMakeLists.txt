add_library(spu_core STATIC elf_loader.cpp local_store.cpp version.cpp)
target_include_directories(spu_core PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(spu_core PRIVATE spu_warnings)
