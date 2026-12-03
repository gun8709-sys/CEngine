# 프로젝트별 전용 게임 실행 파일 (게임마다 자기 이름·아이콘·버전 정보를 가진 exe).
#   ce_game(엔진 공용 런타임)은 개발용이다. 게임을 내보낼 때는 ce_game.exe 를 쓰지 않고 이 함수로 만든 전용 실행 파일을 쓴다.
#
#   ce_add_project_game(<타깃>
#       OUTPUT_NAME  <실행 파일 이름(확장자 제외)>
#       MODE         <pip|tray|game>            시작 모드 고정 (인자 없이 바로 그 앱). --pip·--tray 인자는 그대로 받는다 (무해)
#       PRODUCT_NAME <제품 이름>                         VERSIONINFO ProductName
#       [DESCRIPTION <설명>]                             FileDescription (기본 = PRODUCT_NAME)
#       [COMPANY     <회사>]                             기본 CustomEngine
#       [VERSION     <a.b.c.d>]                          기본 1.0.0.0
#       [ICON        <.ico 경로>]                        exe 아이콘 (IDI_CE_GAME)
#       [RC_EXTRA    <.rc 에 덧붙일 줄>...])
#
# ce_game 과 같은 소스(ce_game_core 오브젝트 라이브러리)·개발 도구·컴파일 옵션·셰이더 복사를 쓴다.
# 개발 인자(--mcp-port)도 그대로 동작한다. Windows 데스크톱 전용 (ce_game_core 가 있을 때만).
include_guard(GLOBAL)

function(ce_add_project_game target)
    cmake_parse_arguments(PG "" "OUTPUT_NAME;MODE;PRODUCT_NAME;DESCRIPTION;COMPANY;VERSION;ICON" "RC_EXTRA" ${ARGN})
    if(NOT TARGET ce_game_core)
        return() # 모바일·비 Windows: 코어 오브젝트 라이브러리가 없다
    endif()
    if(NOT PG_OUTPUT_NAME OR NOT PG_MODE OR NOT PG_PRODUCT_NAME)
        message(FATAL_ERROR "ce_add_project_game(${target}): OUTPUT_NAME, MODE, PRODUCT_NAME 이 필요합니다")
    endif()
    set(_mode_game 0)
    set(_mode_pip 1)
    set(_mode_tray 2)
    if(NOT DEFINED _mode_${PG_MODE})
        message(FATAL_ERROR "ce_add_project_game(${target}): 알 수 없는 MODE '${PG_MODE}' (pip|tray|game)")
    endif()
    if(NOT PG_DESCRIPTION)
        set(PG_DESCRIPTION "${PG_PRODUCT_NAME}")
    endif()
    if(NOT PG_COMPANY)
        set(PG_COMPANY "CustomEngine")
    endif()
    if(NOT PG_VERSION)
        set(PG_VERSION "1.0.0.0")
    endif()
    string(REPLACE "." "," CE_RC_VERSION_COMMA "${PG_VERSION}")
    set(CE_RC_VERSION_DOT "${PG_VERSION}")
    set(CE_RC_PRODUCT_NAME "${PG_PRODUCT_NAME}")
    set(CE_RC_DESCRIPTION "${PG_DESCRIPTION}")
    set(CE_RC_COMPANY "${PG_COMPANY}")
    set(CE_RC_ORIGINAL_FILENAME "${PG_OUTPUT_NAME}.exe")
    set(CE_RC_INTERNAL_NAME "${PG_OUTPUT_NAME}")
    set(CE_RC_RESOURCE_HEADER "${CE_ENGINE_DIR}/game/res/ce_game_resource.h")
    set(CE_RC_RESOURCES "")
    if(PG_ICON)
        string(APPEND CE_RC_RESOURCES "IDI_CE_GAME ICON \"${PG_ICON}\"\n")
    endif()
    foreach(_line ${PG_RC_EXTRA})
        string(APPEND CE_RC_RESOURCES "${_line}\n")
    endforeach()
    set(_rc ${CMAKE_BINARY_DIR}/project_game_rc/${target}.rc)
    configure_file(${CE_ENGINE_DIR}/game/res/project_game.rc.in ${_rc} @ONLY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PG_ICON})

    add_executable(${target} WIN32 ${CE_ENGINE_DIR}/game/src/main.cpp ${_rc})
    target_link_libraries(${target} PRIVATE ce_game_core)
    target_compile_definitions(${target} PRIVATE CE_GAME_FIXED_MODE=${_mode_${PG_MODE}})
    set_target_properties(${target} PROPERTIES OUTPUT_NAME "${PG_OUTPUT_NAME}" FOLDER "Game")
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /utf-8)
    endif()
    ce_use_shaders(${target})
endfunction()
