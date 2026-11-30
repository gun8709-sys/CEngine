# CustomEngine Editor (Unity 하이어라키 + UE 에디터 UX, Dear ImGui docking 기반). 데스크톱 전용.
add_executable(ce_editor
    src/main.cpp
    src/EditorApp.h
    src/EditorApp.cpp
    src/EditorContext.h
    src/EditorContext.cpp
    src/EditorLog.h
    src/EditorLog.cpp
    src/ViewportRenderer.h
    src/ViewportRenderer.cpp
    src/EditorViewportClient.h
    src/EditorViewportClient.cpp
    src/Panels.h
    src/ViewportPanel.cpp
    src/HierarchyPanel.cpp
    src/DetailsPanel.cpp
    src/OutputLogPanel.cpp
    src/EditorStyle.h
    src/EditorStyle.cpp)
target_link_libraries(ce_editor PRIVATE ce_engine imgui)
if(MSVC)
    target_compile_options(ce_editor PRIVATE /W4 /utf-8)
    set_property(DIRECTORY ${CMAKE_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT ce_editor)
endif()
# 에디터가 Standalone/PIP/트레이 실행에 쓰는 ce_game 을 함께 빌드
add_dependencies(ce_editor ce_game)
ce_use_shaders(ce_editor)
