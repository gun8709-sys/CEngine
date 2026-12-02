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
    set(CE_GAME_TARGET ce_game)
else()
    add_executable(ce_game WIN32 ${CE_GAME_SOURCES})
    set(CE_GAME_TARGET ce_game)
endif()

target_link_libraries(${CE_GAME_TARGET} PRIVATE ce_engine)
# 개발 도구 (게임 내장 MCP 서버: 입력 재현·상태·캡처, docs/DEV_TOOLS.md) — Debug·Release(Development) 에만. Shipping(출시용)은 빼고 링크도 안 한다
if(TARGET ce_devtools)
    target_sources(${CE_GAME_TARGET} PRIVATE src/GameDevServer.h src/GameDevServer.cpp)
    target_link_libraries(${CE_GAME_TARGET} PRIVATE $<$<NOT:$<CONFIG:Shipping>>:ce_devtools>)
    target_compile_definitions(${CE_GAME_TARGET} PRIVATE CE_WITH_DEV_TOOLS=$<IF:$<CONFIG:Shipping>,0,1>)
else()
    target_compile_definitions(${CE_GAME_TARGET} PRIVATE CE_WITH_DEV_TOOLS=0)
endif()
if(MSVC)
    target_compile_options(${CE_GAME_TARGET} PRIVATE /W4 /utf-8)
endif()
if(NOT ANDROID AND NOT IOS)
    ce_use_shaders(${CE_GAME_TARGET})
else()
    add_dependencies(${CE_GAME_TARGET} ce_shaders)
endif()
