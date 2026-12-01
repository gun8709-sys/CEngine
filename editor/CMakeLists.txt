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
    src/EditorStyle.cpp
    src/FbxImporter.h
    src/FbxImporter.cpp
    src/TextureImporter.h
    src/TextureImporter.cpp
    src/Packager.h
    src/Packager.cpp
    src/ContentBrowserPanel.cpp
    src/AssetWidgets.h
    src/AssetWidgets.cpp
    src/EnsembleEditor.cpp
    src/TilePalettePanel.cpp
    src/SpriteEditorPanel.cpp
    src/UndoHistoryPanel.cpp
    src/McpServer.h
    src/McpServer.cpp
    src/UnityYaml.h
    src/UnityYaml.cpp
    src/Porting.h
    src/PortingCommon.h
    src/PortingCommon.cpp
    src/PortUnity.cpp
    src/PortUnreal.cpp
    src/PortingPanel.cpp
    src/EditorGc.h
    src/EditorGc.cpp
    src/ProjectTools.h
    src/ProjectTools.cpp
    src/ProjectBrowser.h
    src/ProjectBrowser.cpp)
target_link_libraries(ce_editor PRIVATE ce_engine imgui ufbx meshoptimizer nlohmann_json::nlohmann_json)
# MCP 서버가 엔진 내부 리플렉션↔JSON 유틸(engine/src/JsonUtil.h)을 쓴다
target_include_directories(ce_editor PRIVATE ${CE_ENGINE_DIR}/engine/src ${stb_SOURCE_DIR})
if(MSVC)
    target_compile_options(ce_editor PRIVATE /W4 /utf-8)
    set_property(DIRECTORY ${CMAKE_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT ce_editor)
endif()
# 에디터가 Standalone/PIP/트레이 실행에 쓰는 ce_game 을 함께 빌드
# 패키징: 에디터가 cmake 로 Release 게임을 빌드한다
target_compile_definitions(ce_editor PRIVATE CE_CMAKE_COMMAND="${CMAKE_COMMAND}" CE_BUILD_DIR="${CMAKE_BINARY_DIR}" CE_RUNTIME_DIR="${CMAKE_RUNTIME_OUTPUT_DIRECTORY}" CE_CMAKE_GENERATOR="${CMAKE_GENERATOR}")
add_dependencies(ce_editor ce_game)
ce_use_shaders(ce_editor)
