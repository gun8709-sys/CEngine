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

# 게임 실행 파일은 모듈을 정적으로 넣는다 (패키지는 실행 파일 하나)
if(TARGET ce_game AND TARGET ${_ce_module})
    target_link_libraries(ce_game PRIVATE ${_ce_module})
endif()

# ─── 핫 리로드 (docs/HOT_RELOAD.md) ───
# 에디터는 모듈을 DLL(<이름>Module.dll)로 불러 실행 중에 다시 빌드·교체한다.
#  - 에디터 exe 가 엔진(ce_engine)·SDL 심볼을 내보낸다 (.def). 모듈 DLL 은 에디터 exe 의 가져오기 라이브러리에 링크해
#    엔진을 한 벌만 쓴다 (타입 목록·GC·월드가 에디터와 같은 것)
#  - 모듈 DLL 은 에디터 exe 에 빌드 의존을 걸지 않는다 (실행 중인 exe 를 다시 링크하려다 실패하지 않게).
#    처음 빌드는 ce_editor → 모듈 순서로 (ProjectTools::BuildProject)
if(WIN32 AND MSVC AND TARGET ce_editor)
    set(_ce_def_dir ${CMAKE_BINARY_DIR}/HotReload) # 내보내기 목록·가져오기 라이브러리 (editor/CMakeLists.txt)
    if(CE_PROJECT_MODULE_SOURCES AND CMAKE_VERSION VERSION_LESS 3.27)
        message(WARNING "핫 리로드 모듈 DLL 에는 CMake 3.27 이상이 필요합니다 ($<COMPILE_ONLY:>). 지금 ${CMAKE_VERSION} — 모듈 DLL 없이 구성합니다")
    elseif(CE_PROJECT_MODULE_SOURCES)
        set(_ce_dll ${CE_PROJECT_NAME}Module)
        add_library(${_ce_dll} SHARED ${CE_PROJECT_MODULE_SOURCES})
        # 엔진의 include·정의만 받고 링크는 하지 않는다 (엔진 코드는 에디터 exe 에 있다)
        target_link_libraries(${_ce_dll} PRIVATE $<COMPILE_ONLY:ce_engine>
            ${_ce_def_dir}/lib/$<CONFIG>/${CE_PROJECT_NAME}Editor.lib)
        target_include_directories(${_ce_dll} PRIVATE ${CE_PROJECT_DIR}/Source)
        target_compile_definitions(${_ce_dll} PRIVATE CE_PROJECT_MODULE=1 CE_PROJECT_MODULE_DLL=1)
        target_compile_options(${_ce_dll} PRIVATE /W4 /utf-8)
        # .pdb 경로를 파일 이름만 남긴다: 에디터가 DLL·PDB 를 HotReload/<번호>/ 로 복사해 불러도 디버거가 옆의 PDB 를 찾는다
        target_link_options(${_ce_dll} PRIVATE /PDBALTPATH:%_PDB%)
        source_group(TREE ${CE_PROJECT_DIR}/Source PREFIX "Source" FILES ${CE_PROJECT_MODULE_SOURCES})
        set_target_properties(${_ce_dll} PROPERTIES FOLDER "Game")
        set_target_properties(${_ce_dll} PROPERTIES EXCLUDE_FROM_DEFAULT_BUILD_SHIPPING TRUE) # 에디터와 함께 (Shipping 에디터 없음)
    endif()
endif()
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
