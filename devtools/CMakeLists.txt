# 개발용 도구 라이브러리 (docs/DEV_TOOLS.md): MCP 서버 공용부·입력 재현 도구·화면 캡처.
# 에디터와 개발 빌드 게임(Debug·Development)이 링크한다. 출시용(Shipping) 게임에는 넣지 않는다 (game/CMakeLists.txt)
add_library(ce_devtools STATIC
    include/ce/dev/McpServer.h
    include/ce/dev/InputTools.h
    include/ce/dev/Capture.h
    include/ce/dev/SceneTools.h
    src/McpServer.cpp
    src/InputTools.cpp
    src/Capture.cpp
    src/SceneTools.cpp)
target_include_directories(ce_devtools PUBLIC include PRIVATE ${CE_ENGINE_DIR}/engine/src) # SceneTools: 엔진 내부 JsonUtil.h
target_link_libraries(ce_devtools PUBLIC ce_engine nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(ce_devtools PRIVATE ws2_32)
endif()
if(MSVC)
    target_compile_options(ce_devtools PRIVATE /W4 /utf-8)
endif()
