# CustomEngine Editor (UE 에디터 참고, Dear ImGui docking 기반). 데스크톱 전용.
add_executable(ce_editor
    src/main.cpp
    src/EditorApp.h
    src/EditorApp.cpp
    src/ViewportRenderer.h
    src/ViewportRenderer.cpp
    src/EditorViewportClient.h
    src/EditorViewportClient.cpp
    src/Panels.h
    src/Panels.cpp
    src/EditorStyle.h
    src/EditorStyle.cpp)
target_link_libraries(ce_editor PRIVATE ce_engine imgui)
if(MSVC)
    target_compile_options(ce_editor PRIVATE /W4 /utf-8)
    set_property(DIRECTORY ${CMAKE_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT ce_editor)
endif()
ce_compile_shaders(ce_editor
    ${CMAKE_SOURCE_DIR}/shaders/triangle.vert.hlsl
    ${CMAKE_SOURCE_DIR}/shaders/triangle.frag.hlsl)
