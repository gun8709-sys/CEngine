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
    src/PakWriter.h
    src/PakWriter.cpp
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
    src/HotReload.h
    src/DevInput.cpp
    src/HotReload.cpp
    src/EditorConsole.h
    src/EditorConsole.cpp
    src/ProjectTools.h
    src/ProjectTools.cpp
    src/EngineSettings.h
    src/EngineSettings.cpp
    src/ProjectBrowser.h
    src/ProjectBrowser.cpp)
# 에디터는 Shipping(출시용) 구성으로 빌드하지 않는다 (콘솔·시험용 크래시가 빠져 에디터 기능이 죽는다). ALL_BUILD 에서 제외
set_target_properties(ce_editor PROPERTIES EXCLUDE_FROM_DEFAULT_BUILD_SHIPPING TRUE)
target_link_libraries(ce_editor PRIVATE ce_engine ce_devtools imgui ufbx meshoptimizer nlohmann_json::nlohmann_json monocypher ce_zstd bcrypt)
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

# 프로젝트 솔루션: 프로젝트 C++ 모듈 DLL(핫 리로드)이 가져다 쓰도록 엔진·SDL 심볼을 이 exe 에서 내보낸다 (cmake/CEProject.cmake, docs/HOT_RELOAD.md)
if(CE_PROJECT_NAME AND WIN32 AND MSVC)
    set(_ce_def_dir ${CMAKE_BINARY_DIR}/HotReload)
    # 미리 컴파일된 헤더(pch) 오브젝트는 뺀다 (__ · __@@_PchSym_ 같은 가짜 기호가 나온다).
    # 파일 이름(cmake_pch.c.obj · cmake_pch.cxx.obj · pch.obj · pch_cpp.obj)에만 맞춘다 — 경로에 "pch" 가 든 폴더는 그대로
    set(_ce_pch_re "/(cmake_)?pch[^/]*\\.obj$")
    file(GENERATE OUTPUT ${_ce_def_dir}/exports_objs_$<CONFIG>.txt
         CONTENT "$<JOIN:$<FILTER:$<TARGET_OBJECTS:ce_engine>,EXCLUDE,${_ce_pch_re}>,\n>\n$<$<TARGET_EXISTS:SDL3-static>:$<JOIN:$<FILTER:$<TARGET_OBJECTS:SDL3-static>,EXCLUDE,${_ce_pch_re}>,\n>>\n")
    add_custom_command(TARGET ce_editor PRE_LINK
        COMMAND ${CMAKE_COMMAND} -E __create_def ${_ce_def_dir}/exports_raw_$<CONFIG>.def ${_ce_def_dir}/exports_objs_$<CONFIG>.txt
        COMMAND ${CMAKE_COMMAND} -DIN=${_ce_def_dir}/exports_raw_$<CONFIG>.def -DOUT=${_ce_def_dir}/exports_$<CONFIG>.def -P ${CE_ENGINE_DIR}/cmake/CEFilterDef.cmake
        COMMENT "엔진 심볼 내보내기 목록 (핫 리로드 모듈용)" VERBATIM)
    target_link_options(ce_editor PRIVATE /DEF:${_ce_def_dir}/exports_$<CONFIG>.def)
    set_target_properties(ce_editor PROPERTIES ENABLE_EXPORTS ON ARCHIVE_OUTPUT_DIRECTORY ${_ce_def_dir}/lib/$<CONFIG>)
endif()
