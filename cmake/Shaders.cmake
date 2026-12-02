# HLSL 단일 소스 → DXIL(D3D12) + SPIR-V(Vulkan) 오프라인 컴파일.
# 파일명 규칙: <이름>.vert.hlsl / <이름>.frag.hlsl / <이름>.comp.hlsl, 진입점은 main.
# MSL(iOS/macOS Metal)은 이후 SPIRV-Cross 또는 SDL_shadercross 단계로 추가 예정.
#
#   ce_add_shaders(<파일...>)  : 루트에서 한 번. ce_shaders 타깃이 build/shaders 에 컴파일
#   ce_use_shaders(<타깃>)     : 실행 파일이 ce_shaders 에 의존하고, 빌드 후 실행 파일 옆 shaders/ 로 복사

# iOS 는 macOS 에서 빌드하므로 DXC(Windows 실행 파일)를 쓰지 않고, Windows 에서 미리 만든 MSL 을 번들에 넣는다
if(IOS)
    function(ce_add_shaders)
        add_custom_target(ce_shaders)
    endfunction()
    function(ce_use_shaders target)
    endfunction()
    return()
endif()

find_program(CE_DXC dxc
    HINTS ${CE_ENGINE_DIR}/tools/dxc/bin/x64
    NO_DEFAULT_PATH)
if(NOT CE_DXC)
    message(FATAL_ERROR "dxc를 찾지 못했습니다. tools/dxc 에 공식 DXC 릴리스를 풀어 두세요 (SPIR-V 지원 빌드 필요).")
endif()

set(CE_SHADER_OUT_DIR ${CMAKE_BINARY_DIR}/shaders)

function(ce_add_shaders)
    # #include 로 서로 끌어 쓰는 셰이더가 있으므로 같은 폴더 .hlsl 이 바뀌면 모두 다시 컴파일
    set(CE_SHADER_INCLUDES ${ARGN})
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
        set(dxil ${CE_SHADER_OUT_DIR}/${base}.dxil)
        set(spv  ${CE_SHADER_OUT_DIR}/${base}.spv)
        add_custom_command(
            OUTPUT ${dxil} ${spv}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CE_SHADER_OUT_DIR}
            COMMAND ${CE_DXC} -nologo -T ${profile} -E main -Fo ${dxil} ${abs}
            COMMAND ${CE_DXC} -nologo -T ${profile} -E main -spirv -fspv-target-env=vulkan1.0 -Fo ${spv} ${abs}
            DEPENDS ${abs} ${CE_SHADER_INCLUDES}
            COMMENT "셰이더 컴파일: ${fname}"
            VERBATIM)
        # iOS(Metal) 용 MSL — SPIR-V 바인딩 번호를 그대로 MSL 인덱스로 쓴다 (--msl-decoration-binding).
        # Metal 은 유니폼과 스토리지 버퍼가 같은 [[buffer]] 공간이고 SDL_GPU 규칙은 "유니폼 다음 스토리지 버퍼"다.
        # Vulkan 용 SPIR-V 는 둘 다 binding 0 (다른 set) 이라 그대로면 충돌하므로, MSL 전용 SPIR-V 는
        # 정점 셰이더의 t 레지스터(space0 = 스토리지 버퍼)를 유니폼 수만큼 밀어서 만든다
        if(TARGET spirv-cross)
            set(msl ${CE_SHADER_OUT_DIR}/${base}.msl)
            set(msl_src ${spv})
            set(msl_deps ${spv})
            if(profile STREQUAL "vs_6_0")
                file(STRINGS ${abs} ub_lines REGEX "register\\(b[0-9]+")
                file(STRINGS ${abs} sb_lines REGEX "register\\(t[0-9]+")
                list(LENGTH ub_lines ub_count)
                list(LENGTH sb_lines sb_count)
                set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${abs}) # 레지스터 수가 바뀌면 다시 구성
                if(ub_count GREATER 0 AND sb_count GREATER 0)
                    set(msl_src ${CMAKE_CURRENT_BINARY_DIR}/msl_spv/${base}.spv)
                    add_custom_command(
                        OUTPUT ${msl_src}
                        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/msl_spv
                        COMMAND ${CE_DXC} -nologo -T ${profile} -E main -spirv -fspv-target-env=vulkan1.0 -fvk-t-shift ${ub_count} 0 -Fo ${msl_src} ${abs}
                        DEPENDS ${abs} ${CE_SHADER_INCLUDES}
                        COMMENT "MSL 용 SPIR-V (스토리지 버퍼 ${ub_count}칸 밀기): ${fname}"
                        VERBATIM)
                    set(msl_deps ${msl_src})
                endif()
            endif()
            add_custom_command(
                OUTPUT ${msl}
                COMMAND $<TARGET_FILE:spirv-cross> ${msl_src} --msl --msl-version 20100 --msl-ios --msl-decoration-binding --output ${msl}
                DEPENDS ${msl_deps} spirv-cross
                COMMENT "MSL 생성: ${base}"
                VERBATIM)
            list(APPEND outputs ${msl})
        endif()
        list(APPEND outputs ${dxil} ${spv})
    endforeach()
    # .hlsl 을 VS 프로젝트에 보이게 하되 VS 기본 FXC 컴파일은 끈다 (DXC 로 직접 컴파일)
    set_source_files_properties(${ARGN} PROPERTIES VS_TOOL_OVERRIDE "None")
    add_custom_target(ce_shaders DEPENDS ${outputs} SOURCES ${ARGN})
    set_target_properties(ce_shaders PROPERTIES FOLDER Engine)
endfunction()

function(ce_use_shaders target)
    add_dependencies(${target} ce_shaders)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CE_SHADER_OUT_DIR} $<TARGET_FILE_DIR:${target}>/shaders
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CE_ENGINE_DIR}/resources/fonts $<TARGET_FILE_DIR:${target}>/fonts
        VERBATIM)
    # 몸 추적: MoveNet 모델 + (Windows) ONNX Runtime — docs/BODY_TRACKING.md
    if(CE_BODY_TRACKING)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${CE_ENGINE_DIR}/resources/models $<TARGET_FILE_DIR:${target}>/models
            VERBATIM)
        if(WIN32 AND CE_ORT_RUNTIME)
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CE_ORT_RUNTIME} $<TARGET_FILE_DIR:${target}>
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CE_ORT_DIR}/ThirdPartyNotices.txt $<TARGET_FILE_DIR:${target}>/ONNXRUNTIME_ThirdPartyNotices.txt
                VERBATIM)
        endif()
    endif()
endfunction()
