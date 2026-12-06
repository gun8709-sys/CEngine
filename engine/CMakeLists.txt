add_library(ce_engine STATIC
    src/Log.cpp
    src/CrashReporter.cpp
    src/Math.cpp
    src/GpuContext.cpp
    src/Camera.cpp
    src/Reflection.cpp
    src/GC.cpp
    src/GcDebug.cpp
    src/GameObject.cpp
    src/World.cpp
    src/Components.cpp
    src/Sprite2D.cpp
    src/Physics2D.cpp
    src/Steering.cpp
    src/WaterRipple.cpp
    src/WaterVolume.cpp
    src/Geometry2D.cpp
    src/Tilemap2D.cpp
    src/Events.cpp
    src/Console.cpp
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
    src/Video.cpp
    src/Ensemble.cpp
    src/Pak.cpp
    src/BodyTracking.cpp
    src/Fluid.cpp
    src/FluidSurface.cpp
    src/Physics3D.cpp
    src/SoftBody3D.cpp
    src/JsonUtil.h
    include/ce/Log.h
    include/ce/CrashReporter.h
    include/ce/Math.h
    include/ce/GpuContext.h
    include/ce/Camera.h
    include/ce/Reflection.h
    include/ce/GC.h
    include/ce/Object.h
    include/ce/GameObject.h
    include/ce/World.h
    include/ce/Components.h
    include/ce/Sprite2D.h
    include/ce/Physics2D.h
    include/ce/Steering.h
    include/ce/WaterRipple.h
    include/ce/WaterVolume.h
    include/ce/WaterShading.h
    include/ce/Tilemap2D.h
    include/ce/Events.h
    include/ce/Console.h
    include/ce/DebugDraw.h
    include/ce/Input.h
    include/ce/InputSim.h
    include/ce/EnumFlags.h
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
    include/ce/Video.h
    include/ce/Ensemble.h
    include/ce/Pak.h
    include/ce/BodyTracking.h
    include/ce/Shapes3D.h
    include/ce/Fluid.h
    include/ce/FluidSurface.h
    include/ce/Physics3D.h
    include/ce/SoftBody3D.h)
target_include_directories(ce_engine PUBLIC include PRIVATE ${stb_SOURCE_DIR})
target_link_libraries(ce_engine PUBLIC SDL3::SDL3 PRIVATE nlohmann_json::nlohmann_json box2d monocypher ce_zstd)
# 엔진 루트 (Steam DLL·패키징 스크립트·라이선스 등 엔진 파일 위치). 콘텐츠는 실행 시 프로젝트(.ceproject)에서 정한다
target_compile_definitions(ce_engine PUBLIC CE_ENGINE_DIR="${CE_ENGINE_DIR}")
if(MSVC)
    target_compile_options(ce_engine PRIVATE /W4 /utf-8)
endif()
if(WIN32)
    # 개발용 동영상 녹화 (Media Foundation H.264, OS 내장)
    target_link_libraries(ce_engine PRIVATE mfplat mfreadwrite mfuuid ole32 dbghelp shell32)
endif()
# 몸 추적: ONNX Runtime C API 헤더만 (라이브러리는 실행 시 불러온다. iOS 는 정적 링크 — game/CMakeLists.txt)
if(CE_BODY_TRACKING AND CE_ORT_INCLUDE_DIR)
    set_source_files_properties(src/BodyTracking.cpp PROPERTIES INCLUDE_DIRECTORIES ${CE_ORT_INCLUDE_DIR})
    target_compile_definitions(ce_engine PRIVATE CE_HAS_ONNXRUNTIME=1 $<$<BOOL:${IOS}>:CE_ORT_STATIC=1>)
endif()

# 엔진 시뮬레이션 모듈 헤드리스 시험 (조향·유체·3D 강체). 데스크톱만
if(NOT ANDROID AND NOT IOS)
    add_executable(engine_sim_test tests/EngineSimTest.cpp)
    target_link_libraries(engine_sim_test PRIVATE ce_engine)
    if(MSVC)
        target_compile_options(engine_sim_test PRIVATE /W4 /utf-8)
    endif()
    set_target_properties(engine_sim_test PROPERTIES FOLDER "Engine/Tests")
endif()

# 유체(PBF)·3D 강체 헤드리스 시험 (CustomEngine_15)
if(NOT ANDROID AND NOT IOS)
    add_executable(engine_fluid_test tests/FluidPhysicsMain.cpp tests/FluidTest.cpp tests/Physics3DTest.cpp tests/TestUtil.h)
    target_link_libraries(engine_fluid_test PRIVATE ce_engine)
    if(MSVC)
        target_compile_options(engine_fluid_test PRIVATE /W4 /utf-8)
    endif()
    set_target_properties(engine_fluid_test PROPERTIES FOLDER "Engine/Tests")
endif()

# 연체(XPBD·형상 맞춤) 헤드리스 시험
if(NOT ANDROID AND NOT IOS)
    add_executable(engine_softbody_test tests/SoftBodyTest.cpp)
    target_link_libraries(engine_softbody_test PRIVATE ce_engine)
    if(MSVC)
        target_compile_options(engine_softbody_test PRIVATE /W4 /utf-8)
    endif()
    set_target_properties(engine_softbody_test PROPERTIES FOLDER "Engine/Tests")
endif()
