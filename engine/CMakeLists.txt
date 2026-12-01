add_library(ce_engine STATIC
    src/Log.cpp
    src/CrashReporter.cpp
    src/Math.cpp
    src/GpuContext.cpp
    src/Camera.cpp
    src/Reflection.cpp
    src/GameObject.cpp
    src/World.cpp
    src/Components.cpp
    src/Sprite2D.cpp
    src/Physics2D.cpp
    src/Tilemap2D.cpp
    src/Events.cpp
    src/DebugDraw.cpp
    src/Input.cpp
    src/Serialization.cpp
    src/DemoScene.cpp
    src/Project.cpp
    src/Steam.cpp
    src/Profiler.cpp
    src/JobSystem.cpp
    src/UI.cpp
    src/VideoRecorder.cpp
    src/GlobalHotkeys.cpp
    src/Font.cpp
    src/SceneRendererUI.cpp
    src/GpuUpload.h
    src/SceneRenderer.cpp
    src/Asset.cpp
    src/Audio.cpp
    src/Effects.cpp
    src/MediaComponents.cpp
    src/Ensemble.cpp
    src/JsonUtil.h
    include/ce/Log.h
    include/ce/CrashReporter.h
    include/ce/Math.h
    include/ce/GpuContext.h
    include/ce/Camera.h
    include/ce/Reflection.h
    include/ce/Object.h
    include/ce/GameObject.h
    include/ce/World.h
    include/ce/Components.h
    include/ce/Sprite2D.h
    include/ce/Physics2D.h
    include/ce/Tilemap2D.h
    include/ce/Events.h
    include/ce/DebugDraw.h
    include/ce/Input.h
    include/ce/Serialization.h
    include/ce/DemoScene.h
    include/ce/Project.h
    include/ce/Steam.h
    include/ce/Profiler.h
    include/ce/JobSystem.h
    include/ce/UI.h
    include/ce/VideoRecorder.h
    include/ce/GlobalHotkeys.h
    include/ce/Font.h
    include/ce/SceneRenderer.h
    include/ce/AssetRef.h
    include/ce/Asset.h
    include/ce/Audio.h
    include/ce/Effects.h
    include/ce/MediaComponents.h
    include/ce/Ensemble.h)
target_include_directories(ce_engine PUBLIC include PRIVATE ${stb_SOURCE_DIR})
target_link_libraries(ce_engine PUBLIC SDL3::SDL3 PRIVATE nlohmann_json::nlohmann_json box2d)
# 콘텐츠 폴더 (에디터 기본 씬 위치)
target_compile_definitions(ce_engine PUBLIC CE_CONTENT_DIR="${CMAKE_SOURCE_DIR}/content" CE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
if(MSVC)
    target_compile_options(ce_engine PRIVATE /W4 /utf-8)
endif()
if(WIN32)
    # 개발용 동영상 녹화 (Media Foundation H.264, OS 내장)
    target_link_libraries(ce_engine PRIVATE mfplat mfreadwrite mfuuid ole32 dbghelp shell32)
endif()
