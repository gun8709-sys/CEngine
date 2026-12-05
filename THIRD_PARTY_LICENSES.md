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
| ONNX Runtime | 1.32.0 (NuGet Microsoft.ML.OnnxRuntime, SHA256 a9150bc2…) | 몸 추적 추론 (C API, 실행 시 불러옴) | MIT — Copyright (c) Microsoft Corporation. 함께 배포되는 하위 구성요소 고지는 ThirdPartyNotices (패키지에 `ONNXRUNTIME_ThirdPartyNotices.txt` 로 동봉) | BodyTracker 를 쓰는 게임에만 (Windows dll·Android .so·iOS 정적) |
| MoveNet SinglePose Lightning (모델) | v4, ONNX 변환본 (huggingface.co/Xenova/movenet-singlepose-lightning, SHA256 1ad4f8d6…) | 몸 추적 모델 `resources/models/movenet_singlepose_lightning.onnx` | Apache-2.0 — Google (원본 TF Hub/Kaggle google/movenet). 모델 카드: https://storage.googleapis.com/movenet/MoveNet.SinglePose%20Model%20Card.pdf | BodyTracker 를 쓰는 게임에만 |
| AgX 톤매핑 수치 | three.js AgXToneMapping (Filament 이식) 의 inset·outset 행렬, Blender 5.2 OCIO «AgX» 뷰 변환 출력 | 3D 톤매핑 (`shaders/tonemap.frag.hlsl`): 행렬 상수는 three.js MIT / Filament Apache-2.0. 기본 곡선 8차 다항식 계수는 Blender(GPL) 프로그램의 «출력 값»(회색 램프 501 표본)에 이 엔진이 직접 맞춘 것 (`tools/render/agx_fit.py`) — Blender 코드·LUT 파일은 포함하지 않음. 출력 표본 맞춤의 라이선스 해석은 팀장 확인 대상 (CustomEngine_25) | 셰이더 (상수) |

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

### ONNX Runtime (MIT)

출처: https://github.com/microsoft/onnxruntime , 배포본 https://www.nuget.org/packages/Microsoft.ML.OnnxRuntime/1.32.0 (2026-12-02 조사)

```
MIT License

Copyright (c) Microsoft Corporation

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

### MoveNet SinglePose Lightning (Apache-2.0)

출처: Google MoveNet (https://www.kaggle.com/models/google/movenet , TF Hub `google/movenet/singlepose/lightning/4`),
ONNX 변환본 https://huggingface.co/Xenova/movenet-singlepose-lightning (모델 카드 license: apache-2.0). 2026-12-02 조사.
가중치를 고치지 않고 그대로 배포한다. Apache License 2.0 전문: https://www.apache.org/licenses/LICENSE-2.0

```
Copyright Google LLC. Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License. You may obtain a copy of the License at
http://www.apache.org/licenses/LICENSE-2.0
Unless required by applicable law or agreed to in writing, software distributed under the License is
distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and limitations under the License.
```

### 몸 추적 조사에서 제외한 것

- Google ML Kit Pose Detection: 무료지만 오픈 소스 라이선스가 아닌 Google API 약관 — 원칙상 제외
- ARKit 몸 추적(ARBodyTrackingConfiguration)·Apple Vision 몸 자세 요청: OS 내장 API 라 라이선스 문제는 없으나 iOS 전용·후면 카메라(ARKit) 제약 — 같은 모델로 전 플랫폼을 맞추려고 이번에는 쓰지 않음 (추후 iOS 전용 백엔드 후보)
- OpenPose: 비상업 라이선스 — 제외
- MediaPipe BlazePose(Apache-2.0): 3D 관절을 주지만 2단계(검출+랜드마크) 파이프라인 — 다음 단계 후보
