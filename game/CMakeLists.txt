# 독립 실행 게임 런타임 (에디터 UI 없음). 모바일까지 같은 타깃으로 갈 수 있게 ImGui 에 의존하지 않는다.
add_executable(ce_game WIN32
    src/main.cpp
    src/GameApp.h
    src/GameApp.cpp
    src/IApp.h
    src/PipApp.h
    src/PipApp.cpp
    src/GlobalInput.h
    src/GlobalInput.cpp
    src/TrayApp.h
    src/TrayApp.cpp)
target_link_libraries(ce_game PRIVATE ce_engine)
if(MSVC)
    target_compile_options(ce_game PRIVATE /W4 /utf-8)
endif()
ce_compile_shaders(ce_game
    ${CMAKE_SOURCE_DIR}/shaders/triangle.vert.hlsl
    ${CMAKE_SOURCE_DIR}/shaders/triangle.frag.hlsl)
