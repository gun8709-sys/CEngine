cmake_minimum_required(VERSION 3.24)
# 엔진 단독 빌드(엔진 솔루션)와, 프로젝트 솔루션이 add_subdirectory 로 엔진을 끌어오는 경우(CE_PROJECT_NAME 정의) 모두 이 파일을 쓴다.
# 프로젝트 솔루션은 <프로젝트>/Intermediate/ProjectFiles/CMakeLists.txt (에디터·--generate-solution 이 생성, docs/PROJECTS.md)
if(NOT CE_PROJECT_NAME)
    set(CMAKE_CONFIGURATION_TYPES "Debug;Release;Shipping" CACHE STRING "빌드 구성" FORCE) # cmake/BuildLevels.cmake
    project(CustomEngine LANGUAGES C CXX)
endif()
set(CE_ENGINE_DIR ${CMAKE_CURRENT_SOURCE_DIR})
list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
include(BuildLevels) # Debug / Release(Development) / Shipping (출시용: 개발 도구 제외)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

# 모든 실행 파일을 한 폴더(build/bin/<구성>)에 모은다 — 에디터가 옆의 ce_game.exe 를 찾아 Standalone/PIP/트레이로 띄운다
# 프로젝트 솔루션이면 <프로젝트>/Binaries/<구성> 으로
if(CE_RUNTIME_OUTPUT_DIR)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CE_RUNTIME_OUTPUT_DIR})
else()
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
endif()

# Release 도 .pdb 를 만든다 — 크래시 보고서(CrashReporter)의 콜스택에 함수·파일:줄이 나오고 미니덤프를 디버깅할 수 있게.
# 최적화는 그대로 두고(/OPT:REF·ICF 유지) 심볼만 추가한다. .pdb 는 패키지에 넣지 않는다
if(MSVC)
    add_compile_options($<$<CONFIG:Release,Shipping>:/Zi>)
    add_link_options($<$<CONFIG:Release,Shipping>:/DEBUG> $<$<CONFIG:Release,Shipping>:/OPT:REF> $<$<CONFIG:Release,Shipping>:/OPT:ICF>)
endif()

include(FetchContent)

# --- SDL3 (창, 입력, 오디오, SDL_GPU) ---
if(ANDROID)
    # Android SDLActivity 는 libSDL3.so 와 libmain.so 를 불러온다
    set(SDL_SHARED ON CACHE BOOL "" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
else()
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
endif()
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    # 3.4.22: D3D12 최소화 시 8x8 스왑체인, SDL_GPU 뷰포트·가위 검증이 장치 전역이라 생기던 거짓 assert,
    #         Windows IME 후보/텍스트 오프셋, 깨우기 창 경쟁 상태(waitevent), DPI 다른 모니터 끌기 등 수정 포함
    GIT_TAG        release-3.4.22
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(SDL3)

# SDL_GPU D3D12 설명자 힙 넘침 보정 (빌드 폴더의 받은 소스에만 적용, 업스트림에 올리지 않는다).
# SDL 은 명령 버퍼마다 GPU 샘플러 힙(2048개)·뷰 힙(65536개)에서 드로우마다 설명자를 이어 쓰는데, 넘침 검사가 «현재 위치 >= 최대» 뿐이라
# 위치가 최대 직전(예: 2045)에서 5개를 쓰면 힙 밖에 써서 D3D12 오류(CopyDescriptorsSimple / 설명자 힙 불일치)와 드라이버 크래시(탭 전환 세그폴트)가 난다.
# 또 쓰는 도중에 힙을 바꾸면 이미 이번 드로우에 묶은 테이블이 옛 힙을 가리킨다. 그래서 드로우 바인딩 맨 앞에서 «이번 드로우가 쓸 최대치» 가 남았는지 보고,
# 모자라면 새 힙으로 바꾼 뒤 모든 테이블 바인딩을 다시 하도록 표시한다.
# 한계: 패치는 그래픽스 드로우 경로(D3D12_INTERNAL_BindGraphicsResources 계열)만 고친다. 컴퓨트 디스패치 경로의 같은 검사는 이 프로젝트가 컴퓨트를 쓰지 않아 고치지 않았다 —
# 컴퓨트 패스를 쓰기 시작하면 같은 넘침이 컴퓨트 경로에도 생기므로 그때 함께 패치해야 한다.
# 적용은 매번: 받은 소스를 git 으로 원본 복원한 뒤 앵커가 정확히 한 곳씩 있는지 검사하고 패치하며, 끝에 표식이 기대 횟수(2)인지 확인한다.
# 위치를 못 찾거나 횟수가 어긋나면 FATAL_ERROR (SDL 버전을 올렸다면 패치도 갱신) — 임시로 건너뛰려면 -DCE_ALLOW_UNPATCHED_SDL=ON
option(CE_ALLOW_UNPATCHED_SDL "SDL D3D12 설명자 힙 패치를 못 해도 오류로 멈추지 않고 경고만 한다 (탭 전환·큰 장면에서 D3D12 오류·크래시 가능)" OFF)
function(ce_count_substr out text needle)
    string(LENGTH "${needle}" _nl)
    string(LENGTH "${text}" _tl)
    string(REPLACE "${needle}" "" _t2 "${text}")
    string(LENGTH "${_t2}" _l2)
    math(EXPR _c "(${_tl} - ${_l2}) / ${_nl}")
    set(${out} ${_c} PARENT_SCOPE)
endfunction()
function(ce_patch_fail msg)
    if(CE_ALLOW_UNPATCHED_SDL)
        message(WARNING "${msg} (CE_ALLOW_UNPATCHED_SDL=ON 이라 계속 진행)")
    else()
        message(FATAL_ERROR "${msg}\n  임시로 건너뛰려면 -DCE_ALLOW_UNPATCHED_SDL=ON")
    endif()
endfunction()
set(_ce_d3d12_rel src/gpu/d3d12/SDL_gpu_d3d12.c)
set(_ce_d3d12_src ${sdl3_SOURCE_DIR}/${_ce_d3d12_rel})
if(EXISTS ${_ce_d3d12_src})
    # 원본 복원 (git 으로 받은 소스일 때). 복원이 안 되면 이미 패치된 파일일 수 있으니 아래에서 표식으로 판정한다
    find_package(Git QUIET)
    if(GIT_FOUND AND EXISTS ${sdl3_SOURCE_DIR}/.git)
        execute_process(COMMAND ${GIT_EXECUTABLE} -C ${sdl3_SOURCE_DIR} checkout -- ${_ce_d3d12_rel} RESULT_VARIABLE _ce_co_rc OUTPUT_QUIET ERROR_QUIET)
        if(NOT _ce_co_rc EQUAL 0)
            message(WARNING "SDL 소스 원본 복원(git checkout) 실패 (${_ce_co_rc}) — 현재 파일 상태로 패치 여부를 판정")
        endif()
    endif()
    file(READ ${_ce_d3d12_src} _ce_d3d12_text)
    ce_count_substr(_ce_marks "${_ce_d3d12_text}" "CE_PATCH_DESCRIPTOR_HEAP")
    if(_ce_marks GREATER 0)
        # 복원하지 못해 이미 패치된 상태: 표식이 기대 횟수일 때만 인정
        if(_ce_marks EQUAL 2)
            message(STATUS "SDL_gpu_d3d12.c: 설명자 힙 넘침 보정이 이미 적용됨 (표식 2)")
        else()
            ce_patch_fail("SDL_gpu_d3d12.c 의 패치 표식 수가 기대(2)와 다름: ${_ce_marks} — 소스를 지우고 다시 받아야 함")
        endif()
    else()
        set(_ce_anchor1 "D3D12_VERTEX_BUFFER_VIEW vertexBufferViews[MAX_VERTEX_BUFFERS];")
        set(_ce_anchor2 "if (commandBuffer->gpuDescriptorHeaps[heapType]->currentDescriptorIndex >= commandBuffer->gpuDescriptorHeaps[heapType]->maxDescriptors) {")
        ce_count_substr(_ce_n1 "${_ce_d3d12_text}" "${_ce_anchor1}")
        ce_count_substr(_ce_n2 "${_ce_d3d12_text}" "${_ce_anchor2}")
        if(NOT _ce_n1 EQUAL 1 OR NOT _ce_n2 EQUAL 1)
            ce_patch_fail("SDL_gpu_d3d12.c 설명자 힙 패치 위치를 정확히 한 곳씩 못 찾음 (앵커1 ${_ce_n1}곳, 앵커2 ${_ce_n2}곳) — SDL 버전 변경 확인 (탭 전환·큰 장면에서 D3D12 오류 가능)")
        else()
            set(_ce_ins1 [=[D3D12_VERTEX_BUFFER_VIEW vertexBufferViews[MAX_VERTEX_BUFFERS];

    /* CE_PATCH_DESCRIPTOR_HEAP: 이번 드로우가 쓸 최대 설명자 수가 남아 있지 않으면 새 힙으로 바꾸고 모든 테이블을 다시 묶는다 */
    {
        const Uint32 samplerNeed = graphicsPipeline->header.num_vertex_samplers + graphicsPipeline->header.num_fragment_samplers;
        const Uint32 viewNeed = samplerNeed +
                                graphicsPipeline->header.num_vertex_storage_textures + graphicsPipeline->header.num_vertex_storage_buffers +
                                graphicsPipeline->header.num_fragment_storage_textures + graphicsPipeline->header.num_fragment_storage_buffers;
        const D3D12DescriptorHeap *vh = commandBuffer->gpuDescriptorHeaps[D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV];
        const D3D12DescriptorHeap *sh = commandBuffer->gpuDescriptorHeaps[D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER];
        if (vh->currentDescriptorIndex + viewNeed > vh->maxDescriptors || sh->currentDescriptorIndex + samplerNeed > sh->maxDescriptors) {
            D3D12_INTERNAL_SetGPUDescriptorHeaps(commandBuffer);
            commandBuffer->needVertexSamplerBind = true;
            commandBuffer->needVertexStorageTextureBind = true;
            commandBuffer->needVertexStorageBufferBind = true;
            commandBuffer->needFragmentSamplerBind = true;
            commandBuffer->needFragmentStorageTextureBind = true;
            commandBuffer->needFragmentStorageBufferBind = true;
        }
    }]=])
            string(REPLACE "${_ce_anchor1}" "${_ce_ins1}" _ce_d3d12_text "${_ce_d3d12_text}")
            string(REPLACE "${_ce_anchor2}" "if (commandBuffer->gpuDescriptorHeaps[heapType]->currentDescriptorIndex + resourceHandleCount > commandBuffer->gpuDescriptorHeaps[heapType]->maxDescriptors) { /* CE_PATCH_DESCRIPTOR_HEAP */" _ce_d3d12_text "${_ce_d3d12_text}")
            ce_count_substr(_ce_marks "${_ce_d3d12_text}" "CE_PATCH_DESCRIPTOR_HEAP")
            if(NOT _ce_marks EQUAL 2)
                ce_patch_fail("SDL_gpu_d3d12.c 패치 뒤 표식 수가 기대(2)와 다름: ${_ce_marks}")
            else()
                file(WRITE ${_ce_d3d12_src} "${_ce_d3d12_text}")
                message(STATUS "SDL_gpu_d3d12.c: 설명자 힙 넘침 보정 적용 (표식 2)")
            endif()
        endif()
    endif()
endif()

# --- nlohmann/json (씬 직렬화, 헤더 전용) ---
FetchContent_Declare(json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(json)

# --- ufbx (FBX 가져오기: 메시·스켈레톤·애니메이션. MIT / Public Domain) ---
FetchContent_Declare(ufbx
    GIT_REPOSITORY https://github.com/ufbx/ufbx.git
    GIT_TAG        v0.23.1
    GIT_SHALLOW    TRUE)
FetchContent_GetProperties(ufbx)
if(NOT ufbx_POPULATED)
    FetchContent_Populate(ufbx)
endif()
add_library(ufbx STATIC ${ufbx_SOURCE_DIR}/ufbx.c)
target_include_directories(ufbx PUBLIC ${ufbx_SOURCE_DIR})
set_target_properties(ufbx PROPERTIES FOLDER ThirdParty)

# --- meshoptimizer (메시 최적화: 정점 캐시·LOD 단순화, 에디터 임포트. MIT) ---
FetchContent_Declare(meshoptimizer
    GIT_REPOSITORY https://github.com/zeux/meshoptimizer.git
    GIT_TAG        v1.3
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(meshoptimizer)

# --- Box2D v3 (2D 물리: 강체·충돌체·트리거. MIT) ---
set(BOX2D_SAMPLES OFF CACHE BOOL "" FORCE)
set(BOX2D_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(BOX2D_DOCS OFF CACHE BOOL "" FORCE)
set(BOX2D_PROFILE OFF CACHE BOOL "" FORCE)
set(BOX2D_VALIDATE OFF CACHE BOOL "" FORCE)
set(BOX2D_UNIT_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(box2d
    GIT_REPOSITORY https://github.com/erincatto/box2d.git
    GIT_TAG        v3.2.0
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(box2d)
set_target_properties(box2d PROPERTIES FOLDER ThirdParty)
if(MSVC)
    target_compile_options(box2d PRIVATE /utf-8)
endif()

# --- stb_image (이미지 디코딩 PNG·JPG·TGA, 에디터 텍스처 가져오기. MIT / Public Domain) ---
FetchContent_Declare(stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG        6b5799bae8a1fe3792691ef4b72ae26434c3e799
    GIT_SHALLOW    FALSE)
FetchContent_GetProperties(stb)
if(NOT stb_POPULATED)
    FetchContent_Populate(stb)
endif()


# --- Monocypher (콘텐츠 묶음 파일 암호화·서명: XChaCha20-Poly1305, BLAKE2b, Ed25519. CC0-1.0 또는 BSD-2-Clause 중 BSD-2 로 사용) ---
# 4.0.3 이후 master 고정: 상수 시간 비교 타이밍 누수 수정(55158d3) 포함. 감사(Cure53, 2020)는 3.1.1 기준이라
# 엔진 쪽에서 RFC 시험 벡터 자가 진단(ce::pak::SelfTest)을 패키징·게임 시작 때 돌린다 (docs/PACKAGE_PROTECTION.md)
FetchContent_Declare(monocypher
    GIT_REPOSITORY https://github.com/LoupVaillant/Monocypher.git
    GIT_TAG        cb85237e5c149221c2c527ac22d4b6ca523b80d6 # 2026-11-29 master
    GIT_SHALLOW    FALSE)
FetchContent_GetProperties(monocypher)
if(NOT monocypher_POPULATED)
    FetchContent_Populate(monocypher)
endif()
add_library(monocypher STATIC
    ${monocypher_SOURCE_DIR}/src/monocypher.c
    ${monocypher_SOURCE_DIR}/src/optional/monocypher-ed25519.c)
target_include_directories(monocypher PUBLIC ${monocypher_SOURCE_DIR}/src ${monocypher_SOURCE_DIR}/src/optional)
set_target_properties(monocypher PROPERTIES FOLDER ThirdParty)
if(MSVC)
    target_compile_options(monocypher PRIVATE /utf-8)
endif()

# --- zstd (콘텐츠 묶음 파일 압축. BSD-3-Clause 또는 GPLv2 중 BSD-3 로 사용) ---
FetchContent_Declare(zstd
    GIT_REPOSITORY https://github.com/facebook/zstd.git
    GIT_TAG        v1.5.7
    GIT_SHALLOW    TRUE)
FetchContent_GetProperties(zstd)
if(NOT zstd_POPULATED)
    FetchContent_Populate(zstd)
endif()
file(GLOB CE_ZSTD_SOURCES
    ${zstd_SOURCE_DIR}/lib/common/*.c
    ${zstd_SOURCE_DIR}/lib/compress/*.c
    ${zstd_SOURCE_DIR}/lib/decompress/*.c)
add_library(ce_zstd STATIC ${CE_ZSTD_SOURCES})
target_include_directories(ce_zstd PUBLIC ${zstd_SOURCE_DIR}/lib)
# 어셈블리 파일(huf_decompress_amd64.S)은 MSVC 가 못 쓰므로 C 경로만. 멀티스레드 압축 불필요
target_compile_definitions(ce_zstd PRIVATE ZSTD_DISABLE_ASM=1 ZSTD_MULTITHREAD=0)
set_target_properties(ce_zstd PROPERTIES FOLDER ThirdParty)

# --- ONNX Runtime (몸 추적 추론. MIT) — NuGet 패키지 하나에 Windows dll·Android aar·iOS xcframework·헤더가 다 있다 ---
# 엔진은 C API 헤더만 쓰고 라이브러리는 실행 시 불러온다 (없으면 몸 추적만 꺼짐). docs/BODY_TRACKING.md
option(CE_BODY_TRACKING "몸 추적 (ONNX Runtime + MoveNet)" ON)
set(CE_ORT_VERSION 1.32.0)
if(CE_BODY_TRACKING)
    # 이미 받아 둔 폴더를 줄 수 있다 (Android 패키징이 Windows 빌드의 것을 넘긴다 — 다시 받지 않게)
    if(NOT DEFINED CE_ORT_DIR)
        set(CE_ORT_DIR ${CMAKE_BINARY_DIR}/_deps/onnxruntime-${CE_ORT_VERSION})
    endif()
    if(NOT EXISTS ${CE_ORT_DIR}/.extracted)
        set(_ce_ort_pkg ${CMAKE_BINARY_DIR}/_deps/onnxruntime.${CE_ORT_VERSION}.nupkg)
        message(STATUS "ONNX Runtime ${CE_ORT_VERSION} 받는 중 (약 180MB, 처음 한 번)")
        file(DOWNLOAD https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/${CE_ORT_VERSION}/microsoft.ml.onnxruntime.${CE_ORT_VERSION}.nupkg
             ${_ce_ort_pkg}
             EXPECTED_HASH SHA256=a9150bc2992cbbb6722070da9910e1ffa989a8bfc67bdd5bb8e745ca755641db
             TLS_VERIFY ON
             STATUS _ce_ort_status)
        list(GET _ce_ort_status 0 _ce_ort_code)
        if(_ce_ort_code EQUAL 0)
            file(REMOVE_RECURSE ${CE_ORT_DIR}) # 중간에 끊긴 압축 해제 흔적
            file(ARCHIVE_EXTRACT INPUT ${_ce_ort_pkg} DESTINATION ${CE_ORT_DIR}
                 PATTERNS build/native/include/* runtimes/win-x64/native/onnxruntime.dll runtimes/android/native/onnxruntime.aar
                          runtimes/ios/native/onnxruntime.xcframework.zip LICENSE ThirdPartyNotices.txt)
            file(TOUCH ${CE_ORT_DIR}/.extracted)
        endif()
        file(REMOVE ${_ce_ort_pkg})
    endif()
    if(NOT EXISTS ${CE_ORT_DIR}/.extracted)
        # 오프라인 등: 엔진 구성 전체를 멈추지 않고 몸 추적만 끈다 (실행 시 "이 빌드에는 몸 추적 런타임이 없습니다")
        message(WARNING "ONNX Runtime 을 받지 못해 몸 추적 없이 빌드합니다 (${_ce_ort_status}). 네트워크 연결 후 다시 구성하세요")
        set(CE_BODY_TRACKING OFF)
    endif()
endif()
if(CE_BODY_TRACKING)
    set(CE_ORT_INCLUDE_DIR ${CE_ORT_DIR}/build/native/include)
    if(WIN32)
        set(CE_ORT_RUNTIME ${CE_ORT_DIR}/runtimes/win-x64/native/onnxruntime.dll)
    elseif(IOS)
        # 정적 xcframework 를 게임에 링크한다 (game/CMakeLists.txt)
        set(CE_ORT_IOS_DIR ${CE_ORT_DIR}/ios)
        if(NOT EXISTS ${CE_ORT_IOS_DIR}/.extracted)
            file(REMOVE_RECURSE ${CE_ORT_IOS_DIR})
            file(ARCHIVE_EXTRACT INPUT ${CE_ORT_DIR}/runtimes/ios/native/onnxruntime.xcframework.zip DESTINATION ${CE_ORT_IOS_DIR})
            file(TOUCH ${CE_ORT_IOS_DIR}/.extracted)
        endif()
        set(CE_ORT_XCFRAMEWORK ${CE_ORT_IOS_DIR}/onnxruntime.xcframework)
    endif()
endif()

# --- Dear ImGui (docking 브랜치, 에디터 UI) ---
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        v1.93.1-docking
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(imgui)

# --- ImGuizmo (뷰포트 이동/회전/스케일 기즈모) ---
FetchContent_Declare(imguizmo
    GIT_REPOSITORY https://github.com/CedricGuillemet/ImGuizmo.git
    GIT_TAG        5b473bc30438dc128520b90b688745bca85c4a91 # 2026-11-24 master
    GIT_SHALLOW    FALSE)
FetchContent_GetProperties(imguizmo)
if(NOT imguizmo_POPULATED)
    FetchContent_Populate(imguizmo)
endif()

# imgui_impl_sdlgpu3 가위 사각형 보정: 클립 사각형 폭이 1픽셀 미만(예: 10.6~10.9)이면 (int) 버림으로 w/h 가 0 이 되어
# D3D12 "Viewport is non-empty while the corresponding scissor rectangle is empty" [EXECUTION WARNING #695] 가 난다 (upstream docking 미수정).
# 시작은 내림, 끝은 올림으로 정수화해 빈 가위가 나오지 않게 한다. 원본은 건드리지 않고 빌드 폴더에 고친 사본을 만든다
set(_ce_sdlgpu3_src ${imgui_SOURCE_DIR}/backends/imgui_impl_sdlgpu3.cpp)
set(_ce_sdlgpu3_dst ${CMAKE_BINARY_DIR}/ce_patched/imgui_impl_sdlgpu3.cpp)
file(READ ${_ce_sdlgpu3_src} _ce_sdlgpu3_text)
set(_ce_sdlgpu3_old_w "scissor_rect.w = (int)(clip_max.x - clip_min.x);")
set(_ce_sdlgpu3_old_h "scissor_rect.h = (int)(clip_max.y - clip_min.y);")
string(FIND "${_ce_sdlgpu3_text}" "${_ce_sdlgpu3_old_w}" _ce_at_w)
string(FIND "${_ce_sdlgpu3_text}" "${_ce_sdlgpu3_old_h}" _ce_at_h)
if(_ce_at_w EQUAL -1 OR _ce_at_h EQUAL -1)
    message(WARNING "imgui_impl_sdlgpu3.cpp 가위 보정 패치 위치를 못 찾음 — 원본을 그대로 쓴다 (ImGui 버전 변경 확인)")
    set(_ce_sdlgpu3_dst ${_ce_sdlgpu3_src})
else()
    string(REPLACE "${_ce_sdlgpu3_old_w}" "scissor_rect.w = (int)SDL_ceilf(clip_max.x) - scissor_rect.x; // CustomEngine: 빈 가위 방지 (D3D12 #695)"
           _ce_sdlgpu3_text "${_ce_sdlgpu3_text}")
    string(REPLACE "${_ce_sdlgpu3_old_h}" "scissor_rect.h = (int)SDL_ceilf(clip_max.y) - scissor_rect.y;"
           _ce_sdlgpu3_text "${_ce_sdlgpu3_text}")
    set(_ce_sdlgpu3_existing "")
    if(EXISTS ${_ce_sdlgpu3_dst})
        file(READ ${_ce_sdlgpu3_dst} _ce_sdlgpu3_existing)
    endif()
    if(NOT _ce_sdlgpu3_existing STREQUAL _ce_sdlgpu3_text) # 같으면 다시 쓰지 않아 불필요한 재컴파일을 막는다
        file(WRITE ${_ce_sdlgpu3_dst} "${_ce_sdlgpu3_text}")
    endif()
endif()

add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
    ${_ce_sdlgpu3_dst}
    ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp
    ${imguizmo_SOURCE_DIR}/src/ImGuizmo.cpp)
target_include_directories(imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends ${imgui_SOURCE_DIR}/misc/cpp ${imguizmo_SOURCE_DIR}/src)
target_link_libraries(imgui PUBLIC SDL3::SDL3)
set_target_properties(imgui PROPERTIES FOLDER ThirdParty)
if(MSVC)
    target_compile_options(imgui PRIVATE /utf-8)
endif()

# --- SPIRV-Cross (빌드 도구: SPIR-V → MSL, iOS/macOS Metal 셰이더 생성. Apache-2.0, 게임에 포함 안 됨) ---
if(NOT ANDROID AND NOT IOS AND NOT CE_PROJECT_NAME) # 프로젝트 솔루션은 iOS 셰이더를 만들지 않는다 (엔진 솔루션에서)
    set(SPIRV_CROSS_CLI ON CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_SHARED OFF CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_SKIP_INSTALL ON CACHE BOOL "" FORCE)
    FetchContent_Declare(spirv_cross
        GIT_REPOSITORY https://github.com/KhronosGroup/SPIRV-Cross.git
        GIT_TAG        vulkan-sdk-1.4.363.0
        GIT_SHALLOW    TRUE)
    FetchContent_MakeAvailable(spirv_cross)
endif()

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
include(Shaders)

# 엔진 공용 셰이더 (각 실행 파일 옆 shaders/ 로 복사)
set(CE_ENGINE_SHADERS
    ${CE_ENGINE_DIR}/shaders/triangle.vert.hlsl
    ${CE_ENGINE_DIR}/shaders/triangle.frag.hlsl
    ${CE_ENGINE_DIR}/shaders/mesh.vert.hlsl
    ${CE_ENGINE_DIR}/shaders/mesh.frag.hlsl
    ${CE_ENGINE_DIR}/shaders/skinned.vert.hlsl
    ${CE_ENGINE_DIR}/shaders/particle.vert.hlsl
    ${CE_ENGINE_DIR}/shaders/particle.frag.hlsl
    ${CE_ENGINE_DIR}/shaders/sprite.frag.hlsl
    ${CE_ENGINE_DIR}/shaders/shadow.frag.hlsl
    ${CE_ENGINE_DIR}/shaders/fullscreen.vert.hlsl
    ${CE_ENGINE_DIR}/shaders/sky.frag.hlsl
    ${CE_ENGINE_DIR}/shaders/tonemap.frag.hlsl
    ${CE_ENGINE_DIR}/shaders/bloom_down.frag.hlsl
    ${CE_ENGINE_DIR}/shaders/bloom_up.frag.hlsl
    ${CE_ENGINE_DIR}/shaders/mesh_inst.vert.hlsl
    ${CE_ENGINE_DIR}/shaders/mesh_inst.frag.hlsl
    ${CE_ENGINE_DIR}/shaders/mesh_alpha.frag.hlsl
    ${CE_ENGINE_DIR}/shaders/water.frag.hlsl
    ${CE_ENGINE_DIR}/shaders/water_caustic.frag.hlsl
    ${CE_ENGINE_DIR}/shaders/ui.vert.hlsl
    ${CE_ENGINE_DIR}/shaders/ui.frag.hlsl)

ce_add_shaders(${CE_ENGINE_SHADERS})

add_subdirectory(engine)
if(NOT ANDROID AND NOT IOS)
    add_subdirectory(devtools) # 개발 도구 (에디터·개발 빌드 게임). Shipping 게임에는 링크하지 않는다
endif()
add_subdirectory(game)
if(NOT ANDROID AND NOT IOS AND NOT CE_PROJECT_NAME)
    add_subdirectory(sandbox)
endif()

# 에디터는 데스크톱(Windows) 전용 모듈. 모바일 빌드에서는 제외한다.
if(NOT ANDROID AND NOT IOS)
    add_subdirectory(editor)
    if(NOT CE_PROJECT_NAME)
        add_subdirectory(tools/mcp_bridge)
    endif()
endif()

# 프로젝트 솔루션: 프로젝트 C++ 모듈(<프로젝트>/Source)을 OBJECT 라이브러리로 묶어 에디터·게임에 그대로 넣는다.
# 실행 파일 이름은 <이름>Editor.exe / <이름>.exe, 기본 프로젝트가 박혀 있어 인자 없이 실행해도 그 프로젝트를 연다
if(CE_PROJECT_NAME)
    include(CEProject)
endif()
