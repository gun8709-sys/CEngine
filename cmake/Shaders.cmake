# HLSL 단일 소스 → DXIL(D3D12) + SPIR-V(Vulkan) 오프라인 컴파일.
# 파일명 규칙: <이름>.vert.hlsl / <이름>.frag.hlsl / <이름>.comp.hlsl, 진입점은 main.
# MSL(iOS/macOS Metal)은 이후 SPIRV-Cross 또는 SDL_shadercross 단계로 추가 예정.

find_program(CE_DXC dxc
    HINTS ${CMAKE_SOURCE_DIR}/tools/dxc/bin/x64
    NO_DEFAULT_PATH)
if(NOT CE_DXC)
    message(FATAL_ERROR "dxc를 찾지 못했습니다. tools/dxc 에 공식 DXC 릴리스를 풀어 두세요 (SPIR-V 지원 빌드 필요).")
endif()

function(ce_compile_shaders target)
    set(out_dir ${CMAKE_BINARY_DIR}/shaders)
    set(outputs)
    foreach(src ${ARGN})
        get_filename_component(abs ${src} ABSOLUTE)
        get_filename_component(fname ${src} NAME)
        string(REGEX REPLACE "\.hlsl$" "" base ${fname})
        if(base MATCHES "\.vert$")
            set(profile vs_6_0)
        elseif(base MATCHES "\.frag$")
            set(profile ps_6_0)
        elseif(base MATCHES "\.comp$")
            set(profile cs_6_0)
        else()
            message(FATAL_ERROR "셰이더 스테이지를 알 수 없음: ${fname}")
        endif()
        set(dxil ${out_dir}/${base}.dxil)
        set(spv  ${out_dir}/${base}.spv)
        add_custom_command(
            OUTPUT ${dxil} ${spv}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${out_dir}
            COMMAND ${CE_DXC} -nologo -T ${profile} -E main -Fo ${dxil} ${abs}
            COMMAND ${CE_DXC} -nologo -T ${profile} -E main -spirv -fspv-target-env=vulkan1.0 -Fo ${spv} ${abs}
            DEPENDS ${abs}
            COMMENT "셰이더 컴파일: ${fname}"
            VERBATIM)
        list(APPEND outputs ${dxil} ${spv})
    endforeach()
    add_custom_target(${target}_shaders DEPENDS ${outputs})
    add_dependencies(${target} ${target}_shaders)
    # 실행 파일 옆 shaders/ 로 복사
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${out_dir} $<TARGET_FILE_DIR:${target}>/shaders
        VERBATIM)
endfunction()
