add_library(ce_engine STATIC
    src/Log.cpp
    src/GpuContext.cpp
    src/Camera.cpp
    src/Scene.cpp
    src/SceneRenderer.cpp
    include/ce/Log.h
    include/ce/GpuContext.h
    include/ce/Camera.h
    include/ce/Scene.h
    include/ce/SceneRenderer.h)
target_include_directories(ce_engine PUBLIC include)
target_link_libraries(ce_engine PUBLIC SDL3::SDL3)
if(MSVC)
    target_compile_options(ce_engine PRIVATE /W4 /utf-8)
endif()
