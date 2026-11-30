add_executable(sandbox main.cpp)
target_link_libraries(sandbox PRIVATE ce_engine)
if(MSVC)
    target_compile_options(sandbox PRIVATE /W4 /utf-8)
endif()
ce_compile_shaders(sandbox
    ${CMAKE_SOURCE_DIR}/shaders/triangle.vert.hlsl
    ${CMAKE_SOURCE_DIR}/shaders/triangle.frag.hlsl)
