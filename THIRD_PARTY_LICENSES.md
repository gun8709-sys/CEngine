# 외부 라이브러리 라이선스

원칙: **상업적 사용에 제약이 없는 라이선스만 사용**한다 (MIT / zlib / BSD / Apache-2.0 / Public Domain 계열).
GPL·LGPL·비상업 전용 라이선스, 상용 SDK 소스는 쓰지 않는다. Unreal·Unity 등 상용 엔진은 저작권 문제가 없는
범위(공개된 개념·구조·UX)에서만 참고하며 코드·에셋을 옮기지 않는다.

| 라이브러리 | 버전 | 용도 | 라이선스 | 배포물 포함 |
|---|---|---|---|---|
| SDL3 | 3.4.20 | 창·입력·오디오·SDL_GPU 렌더링 | zlib | 정적 링크 |
| Dear ImGui (docking) | 1.93.1 | 에디터 UI | MIT | 에디터만 |
| ImGuizmo | 5b473bc (2026-11-24) | 뷰포트 이동/회전/스케일 기즈모 | MIT | 에디터만 |
| nlohmann/json | 3.11.3 | 씬(.scene) 직렬화 | MIT | 정적 (헤더) |
| DirectXShaderCompiler (dxc) | tools/dxc | 빌드 시 HLSL → DXIL/SPIR-V | LLVM Release License (NCSA) + MIT, dxil.dll 은 MS 재배포 허용 | 빌드 도구 (게임에 미포함) |

새 의존성을 추가할 때는 이 표에 먼저 기록한다.

## 예정 (검토 완료)
| 라이브러리 | 용도 | 라이선스 | 비고 |
|---|---|---|---|
| ufbx | FBX 가져오기 (메시·스켈레톤·애니메이션) | MIT 또는 Public Domain | Autodesk FBX SDK(상용 라이선스)는 사용하지 않음 |
| miniaudio 또는 SDL3 오디오 + dr_wav/stb_vorbis | 사운드 재생·디코딩 | MIT-0 / Public Domain | |
