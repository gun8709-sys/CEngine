# 다른 엔진 애셋 포팅 (Unity · Unreal)

에디터 **파일 > 다른 엔진에서 가져오기** 또는 MCP `port_import` 로 Unity·Unreal 프로젝트의 애셋과 씬을 열린 프로젝트의 `Content/` 로 옮긴다.
결과는 기본적으로 `Content/Ported/<프로젝트 이름>/` 아래에 원본 폴더 구조 그대로 생긴다. 같은 폴더를 다시 포팅하면 같은 경로 애셋의 GUID 를 이어받아 덮어쓴다(씬 참조 유지).

| | Unity | Unreal |
|---|---|---|
| 입력 | 프로젝트 폴더(Assets 가 있는 곳) 또는 Assets 하위 폴더를 **직접** 읽는다 | UE 에디터에서 `tools/porting/unreal/ce_export.py` 로 내보낸 폴더(`ce_export.json`) |
| 이유 | .meta·.mat·.prefab·.unity 가 텍스트 YAML | .uasset 은 비공개 바이너리 → UE 가 FBX·TGA·WAV·JSON 으로 내보낸다 |
| 텍스처 | PNG·JPG·TGA·PSD·BMP, sRGB/노멀 설정, **스프라이트 시트 슬라이스·피벗·9-슬라이스 테두리** | TGA, sRGB·노멀 압축 설정 |
| 메시 | FBX·OBJ (정적·스킨·애니메이션 클립), meta `globalScale`, 머티리얼 리맵(`externalObjects`, 옛 `Materials/<이름>.mat`) | StaticMesh·SkeletalMesh·AnimSequence → FBX, 슬롯 머티리얼, 같은 UE 스켈레톤 공유 |
| 머티리얼 | Standard·URP Lit/Unlit·HDRP Lit 의 색·맵·금속성·매끈함·발광, 메탈릭(+차폐) 맵 → **ORM 텍스처로 합성** | Material·MaterialInstance 매개변수(벡터·스칼라·텍스처)를 이름으로 분류, ORM/ARM 팩 텍스처, DirectX 노멀 |
| 사운드 | WAV | SoundWave → WAV |
| 씬 | `.unity` → `.scene`, `.prefab` → `.scene` (씬 안에서는 펼쳐 배치) | 레벨 액터·컴포넌트 → `.scene` (`Maps/` 아래) |
| 컴포넌트 | Transform 계층, MeshFilter+MeshRenderer(기본 도형·FBX), SkinnedMeshRenderer, Light, Camera, BoxCollider, SpriteRenderer, Rigidbody2D, Box/Circle/CapsuleCollider2D, AudioSource, Animator(컨트롤러 기본 상태 클립), **uGUI**: Canvas(+CanvasScaler), RectTransform, Image/RawImage, Text/TextMeshProUGUI, Button, Vertical/HorizontalLayoutGroup | StaticMesh(+인스턴스드), SkeletalMesh(+재생 애니메이션), Directional/Point(Spot)Light, Camera, Box, Audio, 액터 부착 계층 |
| 프리팹 | 중첩 프리팹·모델 프리팹 인스턴스, 수정 사항(위치·회전·크기·이름·활성·컴포넌트 속성·머티리얼), 지운 컴포넌트·오브젝트, 덧붙인 컴포넌트 | — |

옮기지 못한 것은 결과 창·`port_import` 의 경고 목록에 종류별 개수로 나온다(스크립트, 셰이더 그래프, 반투명, .anim 클립, 3D 물리, 파티클, 지형 등).

## 좌표 변환

엔진은 오른손 좌표계, Y 위, 카메라·빛은 -Z 를 본다.

- **Unity** (왼손, Y 위, +Z 앞, m): 위치 `(x, y, -z)`, 회전 쿼터니언 `(-x, -y, z, w)`, 크기 그대로.
  Unity 는 FBX 를 X 반전으로 가져오므로 메시는 Y 축 180도 돌려 가져온다(`FbxImportOptions::yawDegrees = 180`). 2D(XY 평면)는 그대로 유지된다.
- **Unreal** (왼손, Z 위, +X 앞, +Y 오른쪽, cm): 위치 `(y, z, -x) × 0.01`, 쿼터니언 `(-y, -z, x, w)`, 크기 `(sy, sz, sx)`.
  UE 앞·오른쪽·위가 엔진 앞(-Z)·오른쪽(+X)·위(+Y)로 간다. FBX 메시는 Y 축 90도(`yawDegrees = 90`).
  포팅할 때 UE 가 기록한 정적 메시 경계 상자와 가져온 메시 경계를 비교해 축이 어긋나면 경고한다(`축 변환 검사 불일치`).

빛 세기 근사: Unity 방향광 그대로·점광원 ×4, UE 방향광 lux/10·점광원 cd×0.5, 범위 cm→m. UE 카메라 가로 FOV 는 세로 FOV 로 바꾼다.

## Unity 사용법

1. 파일 > 다른 엔진에서 가져오기 > Unity 프로젝트... → 폴더 고르기 → **미리 보기**(파일을 만들지 않고 개수·경고만) → **가져오기**.
2. 결과의 씬 **열기** 버튼으로 바로 연다.

`Library/PackageCache` 가 있으면 패키지 스크립트 이름(Image, Button…)을 경고에 보여 준다. 없어도 uGUI·TMP 기본 스크립트는 고정 GUID 로 알아본다.
"Force Binary" 직렬화 프로젝트는 읽지 못한다(Project Settings > Editor > Asset Serialization = Force Text).

## Unreal 사용법

1. UE 에디터 출력 로그를 **Python** 으로 바꾸고 실행 (창의 "명령 복사" 버튼이 같은 줄을 준다):
   ```
   py "C:/CustomEngine/tools/porting/unreal/ce_export.py" --out C:/Temp/UEExport --paths /Game/Props --level current
   ```
   - `--paths` 콘텐츠 폴더(하위 포함), `--assets` 개별 애셋, `--level` 레벨 경로 또는 `current`, `--no-deps` 참조 애셋 자동 포함 끄기.
   - 명령줄: `UnrealEditor.exe <프로젝트>.uproject -ExecutePythonScript="<ce_export.py> --out ... --level /Game/Maps/X --quit"`.
     `UnrealEditor-Cmd -run=pythonscript` 는 렌더러가 없어 스켈레탈 메시 FBX 내보내기에서 UE 가 assert 로 멈춘다(UE 5.8 확인).
   - 편집기 전용 컴포넌트(카메라 모양 메시 등)와 게임에서 숨긴 컴포넌트는 내보내지 않는다.
2. 엔진 에디터: 파일 > 다른 엔진에서 가져오기 > Unreal 내보내기 폴더... → 그 폴더.

머티리얼은 그래프를 옮기지 않고 매개변수만 읽는다. 텍스처 분류: 노멀(압축 설정·이름 `_N`), ORM/ARM 팩, 발광(`_E`·Emissive), 베이스 컬러(`_D`·`_BC`·BaseColor·나머지 sRGB). 거칠기·금속성 단독 맵이나 RMA/MRA 같은 다른 채널 배치는 경고 후 건너뛴다.

## 자동화 (MCP)

```
port_import {"path":"C:/Unity/MyGame","source":"unity","target":"Ported/MyGame","dryRun":true}
port_import {"path":"C:/Temp/UEExport","source":"unreal"}
port_window {"source":"unity"}
```

## 시험 데이터

- `tools/porting/unity/make_synthetic_project.ps1` — Unity 설치 없이 Unity 직렬화 형식으로 시험 프로젝트(텍스처·스프라이트 시트·FBX 리맵·머티리얼·중첩 모델 프리팹·씬)를 만든다.
- `tools/porting/unreal/make_test_level.py` — 빈 UE 프로젝트에서 시험 레벨을 만들고 `ce_export` 로 내보낸다:
  `UnrealEditor.exe <빈 프로젝트>.uproject -ExecutePythonScript="<make_test_level.py> --src C:/CustomEngine/Samples/BotShowcase/Content/source --out C:/Temp/CEPortTest/UEExport --quit"`
  (`.uproject` 에 PythonScriptPlugin·EditorScriptingUtilities 사용 설정)

## 구현 위치

- `editor/src/Porting.h` — 공개 API (`PortUnityProject`, `PortUnrealExport`, `RunPort`, `DetectPortSource`)
- `editor/src/UnityYaml.*` — Unity YAML 파서 (문서 머리 `--- !u!<클래스> &<fileID> [stripped]`, 키와 같은 들여쓰기 목록, 흐름 매핑, `\uXXXX`)
- `editor/src/PortUnity.cpp` — GUID 색인, 프리팹 인스턴스 펼치기(수정 경로 `m_Materials.Array.data[0]` 등 적용, 중첩 ID `(id ^ 인스턴스ID) & 0x7FFF…`), 컴포넌트 변환
- `editor/src/PortUnreal.cpp` — 매니페스트 읽기, 머티리얼 분류, 축 검사, 레벨 변환
- `editor/src/PortingPanel.cpp` — 에디터 창 (`uiRects`: `port_src_unity`, `port_src_unreal`, `port_path`, `port_run`, `port_dry`, `port_open_0`)
- `tools/porting/unreal/ce_export.py` — UE 쪽 내보내기
