# 외부 라이브러리 라이선스

원칙: **상업적 사용에 제약이 없는 라이선스만 사용**한다 (MIT / zlib / BSD / Apache-2.0 / Public Domain 계열).
GPL·LGPL·비상업 전용 라이선스, 상용 SDK 소스는 쓰지 않는다. Unreal·Unity 등 상용 엔진은 저작권 문제가 없는
범위(공개된 개념·구조·UX)에서만 참고하며 코드·에셋을 옮기지 않는다.

| 라이브러리 | 버전 | 용도 | 라이선스 | 배포물 포함 |
|---|---|---|---|---|
| SDL3 | 3.4.20 | 창·입력·오디오·SDL_GPU 렌더링 | zlib | 정적 링크 |
| Dear ImGui (docking) | 1.93.1 | 에디터 UI | MIT | 에디터만 |
| ImGuizmo | 5b473bc (2026-11-24) | 뷰포트 이동/회전/스케일 기즈모 | MIT | 에디터만 |
| nlohmann/json | 3.11.3 | 씬·애셋 직렬화 | MIT | 정적 (헤더) |
| ufbx | 0.23.1 | FBX 가져오기 (메시·스켈레톤·애니메이션) | MIT 또는 Public Domain (선택) | 에디터만 |
| stb_image | 6b5799b (2026) | 이미지 디코딩 (PNG·JPG·TGA·BMP) — 텍스처 가져오기 | MIT 또는 Public Domain (선택) | 에디터만 |
| Box2D | 3.2.0 | 2D 물리 (강체·충돌체·트리거) | MIT | 정적 링크
| meshoptimizer | 1.3 | 메시 최적화 (정점 캐시·LOD 단순화) — FBX 가져오기 | MIT | 에디터만 |
| stb_truetype | 6b5799b (2026) | 글꼴 래스터화 (TTF·OTF) — 게임 UI 글자 | MIT 또는 Public Domain (선택) | 정적 (헤더) |
| Noto Sans KR (글꼴) | Noto CJK 2.004 | UI 기본 글꼴 `resources/fonts/NotoSansKR-Regular.otf` | SIL Open Font License 1.1 (상업 사용·번들 가능, 글꼴 단독 판매 금지) — `resources/fonts/OFL-NotoSansKR.txt` | 게임에 포함 |
| DirectXShaderCompiler (dxc) | tools/dxc | 빌드 시 HLSL → DXIL/SPIR-V | LLVM Release License (NCSA) + MIT, dxil.dll 은 MS 재배포 허용 | 빌드 도구 (게임에 미포함) |
| Monocypher | cb85237 (2026-11-29 master, 4.0.3 + 상수 시간 비교 수정) | 콘텐츠 묶음 파일 암호화·서명 (XChaCha20-Poly1305, BLAKE2b, Ed25519) | CC0-1.0 또는 BSD-2-Clause (선택, BSD-2 로 사용) — Copyright (c) 2017-2023 Loup Vaillant, Michael Savage, Fabio Scotoni | 정적 링크 |
| zstd | 1.5.7 | 콘텐츠 묶음 파일 압축 | BSD-3-Clause 또는 GPLv2 (선택, BSD-3 로 사용) — Copyright (c) Meta Platforms, Inc. and affiliates | 정적 링크 |

새 의존성을 추가할 때는 이 표에 먼저 기록한다.

## 예정 (검토 완료)
| 라이브러리 | 용도 | 라이선스 | 비고 |
|---|---|---|---|
| OGG 디코더 (stb_vorbis 등) | 압축 사운드 | Public Domain / MIT | 현재는 WAV 만 (SDL3 내장) |

## 라이선스 원문 (바이너리 배포 시 고지 의무가 있는 것)

### Monocypher (BSD-2-Clause 로 사용)

```
Copyright (c) 2017-2023, Loup Vaillant
Copyright (c) 2017-2019, Michael Savage
Copyright (c) 2017-2023, Fabio Scotoni
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the
   distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.


```

### zstd (BSD-3-Clause 로 사용)

```
BSD License

For Zstandard software

Copyright (c) Meta Platforms, Inc. and affiliates. All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

 * Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

 * Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

 * Neither the name Facebook, nor Meta, nor the names of its contributors may
   be used to endorse or promote products derived from this software without
   specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```
