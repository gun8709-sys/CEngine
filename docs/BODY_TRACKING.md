# 몸 추적 (카메라 골격 인식)

카메라 영상에서 사람의 관절 위치를 찾는다. 키넥트처럼 몸 동작으로 조작하는 게임을 만들 때 쓴다.
코드: `engine/include/ce/BodyTracking.h`, `engine/src/BodyTracking.cpp`

## 구성

| 부분 | 내용 | 라이선스 |
|---|---|---|
| 추론 런타임 | ONNX Runtime 1.32.0의 C API. 실행할 때 불러온다. Windows는 실행 파일 옆 `onnxruntime.dll`, Android는 APK의 `libonnxruntime.so`, iOS는 정적 xcframework | MIT |
| 모델 | MoveNet SinglePose Lightning v4 (ONNX). 입력 192×192 RGB, 출력 17관절 (y, x, 신뢰도) | Apache-2.0 (Google) |
| 카메라 | SDL3 카메라. Windows는 Media Foundation, Android는 Camera2, iOS는 AVFoundation. 권한 요청 포함 | zlib |

- 라이브러리는 NuGet `Microsoft.ML.OnnxRuntime` 패키지 하나에서 가져온다. Windows dll, Android aar, iOS xcframework, 헤더가 모두 들어 있다.
- CMake가 처음 구성할 때 받는다(약 180MB, SHA256 검증). 받아 두는 위치는 `build/_deps/onnxruntime-1.32.0`이다.
- 받지 못하면(오프라인 등) 경고만 남기고 몸 추적 없이 구성한다. 엔진 구성 전체를 멈추지 않는다.
- 끄려면 `-DCE_BODY_TRACKING=OFF`로 구성한다.
- 런타임을 찾지 못하면 몸 추적만 꺼진다. 게임은 그대로 실행되고, 상태와 로그에 이유가 남는다.
- Windows에는 버전이 다른 `System32\onnxruntime.dll`이 있을 수 있다. 그래서 반드시 실행 파일 옆의 dll을 전체 경로로 연다.
- 다른 후보와 제외 이유는 `THIRD_PARTY_LICENSES.md`의 "몸 추적 조사에서 제외한 것"에 있다. ML Kit은 오픈 소스 라이선스가 아니고, OpenPose는 비상업 전용이다.

## 관절

`BodyJoint` 관절은 19개다.

- MoveNet 17개: 코, 눈, 귀, 어깨, 팔꿈치, 손목, 엉덩이, 무릎, 발목
- 계산 값 2개: `Neck`(두 어깨의 가운데), `Pelvis`(두 엉덩이의 가운데)

좌표 규칙은 다음과 같다.

- 영상 기준 정규화 좌표(0..1)이고, 원점은 왼쪽 위, y는 아래 방향이다.
- 관절마다 신뢰도(0..1)가 붙는다.
- 몸 전체 점수는 17관절 신뢰도의 평균이다.
- 기준을 넘은 관절이 5개 이상이고 몸 점수가 0.2 이상이면 `detected`(사람을 찾음)로 본다.

## BodyTracker 컴포넌트

| 속성 | 뜻 |
|---|---|
| source | `Camera`: 기기 카메라<br>`VideoPlayer`: 같은 오브젝트의 VideoPlayer 프레임(녹화 영상으로 시험할 때)<br>`Manual`: 코드에서 `SubmitFrame`으로 넣음 |
| frontCamera, cameraWidth/Height | 카메라 선택(전면 우선)과 요청 해상도(기본 640×480) |
| modelPath | 비우면 엔진 기본 모델 `models/movenet_singlepose_lightning.onnx` |
| minScore | 관절 신뢰도 기준(기본 0.3) |
| maxFps | 추론 상한(기본 30) |
| mirror | 좌우 반전. 전면 카메라를 거울처럼 보여 준다. 좌표 x만 뒤집고 관절 이름(왼쪽/오른쪽)은 사람 기준 그대로 둔다 |
| smoothing, smoothMinCutoff, smoothBeta | 1€ 필터. 멈춰 있을 때는 떨림을 줄이고, 빠른 동작은 덜 늦춘다 |
| showPreview, drawSkeleton | 같은 오브젝트의 UIImage에 영상과 골격을 그린다. 왼쪽은 주황, 오른쪽은 하늘색, 가운데는 초록 |
| detectedEvent, lostEvent | 사람을 찾거나 놓칠 때 보내는 이벤트(기본 `body_detected`, `body_lost`). EventResponse로 코드 없이 연결한다 |
| detectHoldSec, lostHoldSec | 찾음·놓침으로 바꾸기 전 유지 시간(기본 0.1초·0.4초). 경계에서 이벤트가 깜빡이지 않게 하고, 잠깐 가려지는 동안에는 마지막 자세를 유지한다 |

### 동작 방식

- 추론은 추적기마다 작업 스레드 하나에서 돌아서 게임 프레임을 막지 않는다.
- 입력 버퍼는 작업 스레드와 주고받으며 재사용한다(프레임마다 할당하지 않음). 미리보기는 같은 오브젝트에 UIImage가 있을 때만 만든다.
- 떨림 필터의 시간 간격은 결과를 받은 시각이 아니라 입력 프레임을 받은 시각으로 잰다. 다른 사람으로 바뀌거나 다시 찾으면 필터를 새로 시작한다.
- 플레이 중 Details에서 값을 바꾸면 반영한다: 입력 종류(카메라 즉시 닫음), 카메라 선택·해상도(다시 열기), 모델(처음부터 다시), 좌우 반전·떨림 필터(필터 다시 시작).
- 카메라: 없거나 열기에 실패하면 2초마다, 권한이 거부되면 닫고 5초마다 다시 시도한다. 열린 카메라가 3초 동안 프레임을 주지 않으면(뽑힘, 앱이 백그라운드로 감) 닫고 다시 연다.
- 모델 불러오기에 실패하거나 런타임이 없으면 상태에 이유를 남기고, 같은 플레이 동안 다시 시도하지 않는다. 추론 오류도 상태에 표시한다.
- 입력은 가장 새 프레임 하나만 기다린다. 추론이 밀리면 오래된 프레임은 버린다.
- 메인 스레드는 새 결과가 오면 `Pose()`를 바꾼다.

### 코드에서 쓰기

```cpp
if (auto* bt = obj->GetComponent<ce::BodyTracker>(); bt && bt->IsDetected()) {
    ce::Vec2 wrist;
    if (bt->JointPosition(ce::BodyJoint::RightWrist, wrist)) { /* 0..1 화면 좌표 */ }
}
```

### 잘라낼 영역 추적

1. 처음에는 영상 전체를 가운데 정사각형으로 맞춰 추론한다(모자란 쪽은 검은 여백).
2. 그 뒤로는 앞 결과로 몸 주변만 잘라서 작게 비친 사람도 정확하게 잡는다.
3. 잘라낸 영역은 처음 잡은 사람에게 붙어 있다. 그래서 15프레임마다, 그리고 사람을 놓쳤을 때 영상 전체를 다시 본다(그 프레임은 추론 2번). 몸이 1.5배 넘게 크게 보이는 사람(더 가까운 플레이어)이 있으면 그쪽으로 바꾸고 `switched`를 표시한다.
4. 영상 크기·방향(모바일 회전)이 바뀌면 처음부터 전체 영상으로 다시 시작한다.

## 플랫폼과 패키징

패키저는 다음 중 하나일 때만 런타임, 모델, 카메라 권한을 넣는다. 세 플랫폼이 같은 규칙을 쓴다(`editor/src/Packager.cpp`의 `UsesBodyTracking`, `tools/package/body_tracking.ps1`).

- 콘텐츠 씬에 `"type": "BodyTracker"`가 있다(최상위 `source/` 원본 폴더 제외).
- 프로젝트 C++(`<프로젝트>/Source`)에서 `BodyTracker`를 쓴다.

Windows 패키저는 엔진이 `CE_BODY_TRACKING=OFF`로 빌드됐는데 콘텐츠가 몸 추적을 쓰면 실패로 멈춘다(빌드 폴더에 예전 dll이 남아 있어도 실행 파일에는 기능이 없으므로). 쓰지 않는 게임은 용량이 늘지 않는다.

| 플랫폼 | 넣는 것 |
|---|---|
| Windows | `onnxruntime.dll`(약 20MB)<br>`models/`: 보호 패키지면 `content.cepak` 안에 묶는다<br>`LICENSE-MoveNet-Apache-2.0.txt`, `ONNXRUNTIME_ThirdPartyNotices.txt` |
| Android | `jniLibs/<ABI>/libonnxruntime.so`: 네이티브 빌드 ABI(템플릿 `abiFilters`, 기본 arm64-v8a)만 넣는다. 다른 ABI 폴더가 생기면 그 ABI 기기에서 `libmain.so`가 없어 시작하자마자 종료되기 때문이다<br>`minSdkVersion` 24(ONNX Runtime aar 요구)<br>고지문 `LICENSE-MoveNet-Apache-2.0.txt`, `ONNXRUNTIME_ThirdPartyNotices.txt`<br>Windows 빌드가 받아 둔 같은 버전 ORT 폴더를 `-DCE_ORT_DIR`로 넘겨 gradle이 다시 받지 않는다<br>`assets/models`<br>`CAMERA` 권한: 템플릿의 카메라 줄은 주석 안에 있으므로 `<application` 앞에 직접 넣고, 주석 밖에 들어갔는지 검사한다. 카메라 기능은 `required=false`<br>쓰지 않으면 `-DCE_BODY_TRACKING=OFF`로 빌드하고 카메라 권한을 뺀다 |
| iOS | 정적 `onnxruntime.xcframework`와 Foundation, CoreML(weak), libc++를 링크한다. CMake 3.28 이상이 아니면 구성에서 멈춘다<br>최소 iOS 15.1(xcframework 요구)<br>ORT 고지문 `ThirdPartyNotices.txt`는 macOS에서 받은 같은 버전을 번들 Resources로 넣는다<br>`Resources/models`<br>Info.plist의 `NSCameraUsageDescription`: 문구는 `CE_IOS_CAMERA_USAGE`로 바꿀 수 있고, 이것이 없으면 권한을 요청할 때 앱이 종료된다 |

모바일 카메라 프레임에 회전 각도(`SDL_PROP_SURFACE_ROTATION_FLOAT`)가 붙어 오면 90도 단위로 바로 세워서 추론한다.

## 시험 (MCP로 재현)

### 콘솔 명령 (개발 빌드)

- `body.image <in.png> [out.png] [model] [passes]`
  - PNG 한 장에서 관절 좌표를 출력한다.
  - out을 주면 골격을 그린 PNG를 저장한다.
- `body.status [true]`
  - 실행 중인 추적기의 상태, 결과 수, 초당 결과, 평균 추론 시간, 찾았는지를 출력한다.
  - `true`를 주면 관절 좌표까지 출력한다.

### 자동 시험

`tools/body/test_body_tracking.ps1 -Video <사람이 나오는 mp4> [-Images a.png,b.png] [-Frames]`

- 실행 조건: 에디터가 프로젝트를 연 상태
- 검사 항목:
  - 런타임 로드
  - 사람 없는 단색 영상에서는 찾지 않음
  - 없는 모델 경로는 오류
  - 이미지마다 관절 19개, 세로 순서(코 < 목 < 골반)
  - PIE에서 VideoPlayer 입력으로 추적: 상태, 초당 결과, 평균 추론 시간, 찾은 비율, 관절이 움직이는지
  - 정지 후 추적기 정지
- 임시 애셋은 끝나면 지운다.
- 시험 영상은 저장소에 넣지 않는다. 라이선스를 확인한 영상을 그때그때 지정한다.

### 측정 (Windows, Debug 빌드, 854×480 영상)

- 추론은 장당 약 4~6ms다.
- 24fps 동영상에서는 초당 24회, 즉 프레임마다 추적했다.

## 한계와 다음 단계

- **한 사람만**
  - SinglePose 모델이라 여러 사람이 붙어 있으면 두 몸의 관절이 섞일 수 있다.
  - 여러 사람을 동시에 추적하려면 MoveNet MultiPose 등이 필요하다.
- **2D만**
  - 깊이(z)가 없다.
  - 3D 관절(키넥트식 깊이)은 MediaPipe BlazePose(Apache-2.0)의 world landmark가 다음 후보다.
- **실기기 미확인**
  - Android SDK가 없고 iOS는 Mac이 필요해서 실기기 빌드를 확인하지 못했다.
  - 확인한 것은 스크립트 구문 검사뿐이다.
  - iOS xcframework를 링크할 때 추가 시스템 프레임워크가 필요할 수 있다.
- **GPU 가속 없음**
  - Android NNAPI/XNNPACK, iOS CoreML 같은 가속 실행기는 아직 쓰지 않는다(CPU 2스레드).
- **아바타 구동 없음**
  - 관절로 스켈레탈 메시(아바타)를 움직이는 리타깃은 다음 단계다.
