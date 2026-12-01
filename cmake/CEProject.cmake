# 프로젝트 솔루션 모드 (CE_PROJECT_NAME 이 정의된 채로 엔진 CMakeLists 를 add_subdirectory 했을 때).
# 입력 변수 (생성된 <프로젝트>/Intermediate/ProjectFiles/CMakeLists.txt 가 정한다)
#   CE_PROJECT_NAME            프로젝트 이름 (.ceproject 파일 이름)
#   CE_PROJECT_DIR             프로젝트 폴더
#   CE_PROJECT_FILE            <폴더>/<이름>.ceproject
#   CE_PROJECT_MODULE_SOURCES  Source/ 아래 .h/.cpp

set(_ce_module ${CE_PROJECT_NAME})
if(CE_PROJECT_MODULE_SOURCES)
    add_library(${_ce_module} OBJECT ${CE_PROJECT_MODULE_SOURCES})
    target_link_libraries(${_ce_module} PUBLIC ce_engine)
    target_include_directories(${_ce_module} PUBLIC ${CE_PROJECT_DIR}/Source)
    # CE_IMPLEMENT_CLASS 가 정적 초기화 때 타입을 등록하게 한다 (RegisterEngineTypes 에 넣지 않아도 에디터 메뉴·씬 로드에 나타남)
    target_compile_definitions(${_ce_module} PRIVATE CE_PROJECT_MODULE=1)
    if(MSVC)
        target_compile_options(${_ce_module} PRIVATE /W4 /utf-8)
    endif()
    source_group(TREE ${CE_PROJECT_DIR}/Source PREFIX "Source" FILES ${CE_PROJECT_MODULE_SOURCES})
    set_target_properties(${_ce_module} PROPERTIES FOLDER "Game")
endif()

foreach(_t ce_editor ce_game)
    if(TARGET ${_t})
        if(TARGET ${_ce_module})
            target_link_libraries(${_t} PRIVATE ${_ce_module})
        endif()
    endif()
endforeach()
# Project.cpp(엔진 라이브러리)도 기본 프로젝트·실행 파일 이름을 안다
target_compile_definitions(ce_engine PUBLIC
    CE_DEFAULT_PROJECT="${CE_PROJECT_FILE}"
    CE_PROJECT_NAME="${CE_PROJECT_NAME}"
    CE_GAME_EXE="${CE_PROJECT_NAME}.exe"
    CE_EDITOR_EXE="${CE_PROJECT_NAME}Editor.exe")

set_target_properties(ce_editor PROPERTIES OUTPUT_NAME "${CE_PROJECT_NAME}Editor" PROJECT_LABEL "${CE_PROJECT_NAME}Editor" FOLDER "Game"
    VS_DEBUGGER_COMMAND_ARGUMENTS "\"${CE_PROJECT_FILE}\"")
set_target_properties(ce_game PROPERTIES OUTPUT_NAME "${CE_PROJECT_NAME}" PROJECT_LABEL "${CE_PROJECT_NAME}Game" FOLDER "Game"
    VS_DEBUGGER_COMMAND_ARGUMENTS "--project \"${CE_PROJECT_FILE}\"")
foreach(_t ce_engine imgui ce_shaders)
    if(TARGET ${_t})
        set_target_properties(${_t} PROPERTIES FOLDER "Engine")
    endif()
endforeach()
set_property(DIRECTORY ${CMAKE_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT ce_editor)
