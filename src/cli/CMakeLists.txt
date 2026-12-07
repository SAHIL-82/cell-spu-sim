# The debugger and argument handling are a library so that tests can drive them.
add_library(spu_debugger STATIC debugger.cpp app.cpp)
target_include_directories(spu_debugger PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(spu_debugger PUBLIC spu::spu PRIVATE spu_warnings)

add_executable(spu_cli main.cpp)
target_link_libraries(spu_cli PRIVATE spu_debugger spu_warnings)
