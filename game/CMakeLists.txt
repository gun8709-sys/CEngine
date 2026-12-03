# 독립 실행 게임 런타임 (에디터 UI 없음). 모바일까지 같은 타깃으로 갈 수 있게 ImGui 에 의존하지 않는다.
#   Windows : ce_game.exe (일반 창 / --pip / --tray)
#   Android : libmain.so (SDLActivity 가 불러온다) — tools/package/android/build_android.ps1
#   iOS     : ce_game.app 번들 — tools/package/ios/ (macOS + Xcode)
set(CE_GAME_SOURCES
    src/main.cpp
    src/GameApp.h
    src/GameApp.cpp
    src/IApp.h)
if(WIN32)
    list(APPEND CE_GAME_SOURCES
        src/PipApp.h
        src/PipApp.cpp
        src/GlobalInput.h
        src/GlobalInput.cpp
        src/TrayApp.h
        src/TrayApp.cpp)
endif()

if(ANDROID)
    add_library(main SHARED ${CE_GAME_SOURCES})
    set(CE_GAME_TARGET main)
elseif(IOS)
    # 패키징 스크립트가 CE_IOS_RESOURCES 에 content·shaders·game.json 을 모아 둔다
    set(CE_IOS_RESOURCES "" CACHE PATH "iOS 번들 Resources 로 넣을 폴더")
    add_executable(ce_game MACOSX_BUNDLE ${CE_GAME_SOURCES})
    if(CE_IOS_RESOURCES)
        file(GLOB_RECURSE CE_IOS_FILES RELATIVE ${CE_IOS_RESOURCES} ${CE_IOS_RESOURCES}/*)
        foreach(f ${CE_IOS_FILES})
            get_filename_component(d ${f} DIRECTORY)
            set_source_files_properties(${CE_IOS_RESOURCES}/${f} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/${d})
            target_sources(ce_game PRIVATE ${CE_IOS_RESOURCES}/${f})
        endforeach()
    endif()
    set_target_properties(ce_game PROPERTIES
        MACOSX_BUNDLE_GUI_IDENTIFIER "${CE_IOS_BUNDLE_ID}"
        MACOSX_BUNDLE_BUNDLE_NAME "${CE_IOS_GAME_NAME}"
        XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2")
    # 몸 추적: ONNX Runtime 정적 xcframework + 카메라 사용 설명이 든 Info.plist + 고지문 (docs/BODY_TRACKING.md)
    if(CE_BODY_TRACKING AND CE_ORT_XCFRAMEWORK)
        if(CMAKE_VERSION VERSION_LESS 3.28)
            message(FATAL_ERROR "몸 추적 iOS 빌드는 CMake 3.28 이상이 필요합니다 (xcframework 링크). 지금 ${CMAKE_VERSION}")
        endif()
        set(CE_IOS_CAMERA_USAGE "몸 동작 인식에 카메라를 사용합니다." CACHE STRING "카메라 권한 요청 문구 (NSCameraUsageDescription)")
        # 정적 라이브러리라 의존 프레임워크를 직접 링크한다 (CoreML 실행기 포함, 없는 OS 에서도 시작되게 weak)
        target_link_libraries(ce_game PRIVATE ${CE_ORT_XCFRAMEWORK} "-framework Foundation" "-weak_framework CoreML" c++)
        set_target_properties(ce_game PROPERTIES MACOSX_BUNDLE_INFO_PLIST ${CE_ENGINE_DIR}/cmake/ios/BodyTrackingInfo.plist.in)
        set_source_files_properties(${CE_ORT_DIR}/ThirdPartyNotices.txt PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
        target_sources(ce_game PRIVATE ${CE_ORT_DIR}/ThirdPartyNotices.txt)
    endif()
    set(CE_GAME_TARGET ce_game)
else()
    # 데스크톱: main.cpp 와 리소스만 실행 파일마다 따로 컴파일하고, 나머지 소스는 코어 오브젝트 라이브러리로 한 번만 컴파일해 모든 실행 파일이 나눈다
    # (ce_game 과 프로젝트별 전용 실행 파일 — cmake/ProjectGame.cmake 의 ce_add_project_game)
    set(CE_GAME_CORE_SOURCES ${CE_GAME_SOURCES})
    list(REMOVE_ITEM CE_GAME_CORE_SOURCES src/main.cpp)
    add_library(ce_game_core OBJECT ${CE_GAME_CORE_SOURCES})
    set_target_properties(ce_game_core PROPERTIES FOLDER "Game")
    set(CE_GAME_USE_CORE TRUE)
    set(CE_GAME_TARGET ce_game_core)
    set(CE_GAME_VIS PUBLIC) # 코어의 링크·정의·포함 경로는 실행 파일에도 전해진다
    add_executable(ce_game WIN32 src/main.cpp res/ce_game.rc)
    target_link_libraries(ce_game PRIVATE ce_game_core)
endif()
if(NOT CE_GAME_VIS)
    set(CE_GAME_VIS PRIVATE)
endif()

target_link_libraries(${CE_GAME_TARGET} ${CE_GAME_VIS} ce_engine)
# 개발 도구 (게임 내장 MCP 서버: 입력 재현·상태·캡처, docs/DEV_TOOLS.md) — Debug·Release(Development) 에만. Shipping(출시용)은 빼고 링크도 안 한다
if(TARGET ce_devtools)
    target_sources(${CE_GAME_TARGET} PRIVATE src/GameDevServer.h src/GameDevServer.cpp)
    target_link_libraries(${CE_GAME_TARGET} ${CE_GAME_VIS} $<$<NOT:$<CONFIG:Shipping>>:ce_devtools>)
    target_compile_definitions(${CE_GAME_TARGET} ${CE_GAME_VIS} CE_WITH_DEV_TOOLS=$<IF:$<CONFIG:Shipping>,0,1>)
else()
    target_compile_definitions(${CE_GAME_TARGET} ${CE_GAME_VIS} CE_WITH_DEV_TOOLS=0)
endif()
if(MSVC)
    target_compile_options(${CE_GAME_TARGET} PRIVATE /W4 /utf-8)
endif()
if(CE_GAME_USE_CORE)
    target_compile_options(ce_game PRIVATE /W4 /utf-8)
    ce_use_shaders(ce_game)
    # 프로젝트별 전용 실행 파일 (같은 코어를 쓰고 시작 모드·아이콘·버전 정보만 다르다). 함수 정의: cmake/ProjectGame.cmake
    include(${CE_ENGINE_DIR}/cmake/ProjectGame.cmake)
elseif(NOT ANDROID AND NOT IOS)
    ce_use_shaders(${CE_GAME_TARGET})
else()
    add_dependencies(${CE_GAME_TARGET} ce_shaders)
endif()
