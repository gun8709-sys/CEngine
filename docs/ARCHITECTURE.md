# CustomEngine 구조 (1차: 에디터 + 플레이)

## 모듈
| 폴더 | 산출물 | 내용 |
|---|---|---|
| `engine/` | `ce_engine.lib` | 수학, 리플렉션, 오브젝트 모델(World·GameObject·Component), 직렬화, 입력, 렌더러 |
| `editor/` | `ce_editor.exe` | Dear ImGui 도킹 에디터 (Hierarchy · Viewport · Details · Output Log) |
| `game/` | `ce_game.exe` | 독립 실행 런타임 — 일반 창 / `--pip` / `--tray` |
| `shaders/` | `build/shaders/*.dxil, *.spv` | HLSL 단일 소스, DXC 로 D3D12·Vulkan 용 컴파일 |
| `Samples/BotShowcase/` | `BotShowcase.ceproject` | 엔진 샘플 프로젝트 (Content/ 씬·애셋). 프로젝트 구조는 [PROJECTS.md](PROJECTS.md) |

모든 실행 파일은 `build/bin/<구성>/` 한 폴더에 모인다 (에디터가 옆의 `ce_game.exe` 를 띄움).

## 엔진과 프로젝트 (UE 식 분리)
엔진 솔루션(`build/CustomEngine.slnx`)과 프로젝트 솔루션(`<프로젝트>/<이름>.slnx`)이 따로 있다. 프로젝트는 아무 폴더에나 두는 `<이름>.ceproject` + `Content/` + `Saved/` (+ C++ 모듈 `Source/<이름>/`).
`ce_editor.exe <프로젝트>.ceproject` 로 열고, 인자가 없으면 프로젝트 브라우저(최근·새 프로젝트·찾아보기)가 뜬다. C++ 프로젝트는 프로젝트 솔루션이 엔진을 함께 빌드해 `<프로젝트>/Binaries/<구성>/<이름>Editor.exe`·`<이름>.exe` 를 만들고, 엔진 에디터로 열어도 그쪽으로 넘어간다 (없거나 오래됐으면 먼저 빌드). 자세한 내용은 [PROJECTS.md](PROJECTS.md).



## 오브젝트 모델 — Unity 계층 + UE 식 C++ 리플렉션
- **World** (= Unity Scene / UE UWorld): 루트 GameObject 목록 + 월드 설정(배경색, 주변광, KillZ).
- **GameObject**: 이름·활성·로컬 위치/회전(오일러 도)/스케일, 부모-자식 트리, 컴포넌트 목록. ID(64비트)로 식별.
- **Component**: `BeginPlay / Tick / EndPlay` 수명 주기, `DrawGizmos` 에디터 보조선.
- **리플렉션**: 클래스에 `CE_CLASS(클래스, 부모)`, .cpp 에 `CE_IMPLEMENT_CLASS(클래스, "표시 이름") { type.Property(...); }`.
  등록된 속성은 Details 패널 자동 생성, 씬 직렬화, PIE 복제, 실행 취소에 그대로 쓰인다.
  새 타입은 `RegisterEngineTypes()` 에도 추가 (정적 라이브러리 링크 시 등록 누락 방지).

```cpp
class Rotator : public Component
{
    CE_CLASS(Rotator, Component)
public:
    Vec3 degreesPerSecond{ 0, 90, 0 };
    void Tick(float dt) override;
};
CE_IMPLEMENT_CLASS(Rotator, "회전")
{
    type.Property(&Rotator::degreesPerSecond, "degreesPerSecond", "초당 회전(도)").Speed(1.0f);
}
```

기본 컴포넌트: MeshRenderer(정육면체/구/평면/원기둥, 색), BoxCollider, DirectionalLight, CameraComponent,
FirstPersonController(WASD·마우스·점프, 충돌, 움직이는 발판 태우기), Rotator, Oscillator.

## GC · 델타 직렬화
- **CDO**: `TypeInfo::DefaultObject()` 가 타입마다 기본 인스턴스를 하나 만든다 (지연 생성).
  - 씬 저장·PIE 복제·실행 취소 스냅샷·복사에서는 CDO 와 같은 속성을 쓰지 않는다 (델타).
  - 애셋·프로젝트 설정·MCP 는 지금처럼 전체를 쓴다.
- **GC**: 모든 Object 가 전역 목록에 등록된다.
  - 루트(External 소유 오브젝트·`AddToRoot`·캐시 밖에서 잡힌 애셋·저장 안 한 애셋)에서 리플렉션 애셋 참조와 `AddReferencedObjects` 를 따라 마크한다.
  - 닿지 않는 `GC::NewObject` 오브젝트는 지우고, 닿지 않는 애셋은 캐시에서 내린다.
  - 기본 1분 주기이고, 프레임당 1ms 예산으로 나눠 진행하는 증분 GC 다 (쓰기 장벽·검정 할당).
  - `ObjectPtr<T>` 는 대상이 해제되면 nullptr 이 된다.
- 자세한 내용은 [GC.md](GC.md).

## 플레이
| 방식 | 동작 |
|---|---|
| 뷰포트 (PIE) | 에디터 월드를 직렬화→역직렬화로 복제해 BeginPlay. 씬의 주 카메라로 Viewport 에 그림. 정지하면 복제본을 버림 |
| 독립 창 | 현재 월드를 `<프로젝트>/Saved/PlayTemp_*.scene` 로 저장 → `ce_game.exe --project <.ceproject> --scene ...` (C++ 프로젝트는 `<이름>.exe`) |
| PIP | `ce_game.exe --pip --scene ...` (투명 오버레이, 크기 잠금·버튼 옵션) |
| 트레이 | `ce_game.exe --tray --scene ...` (Ctrl+좌우 클릭 드래그 또는 Ctrl+Alt+P 로 PIP. 숨어 있는 동안은 전역 단축키만 받음) |

모든 모드에서 게임 UI 는 화면에 보이면 클릭할 수 있다 (PIP 은 UI 가 있는 곳만 창 이동 대신 UI 가 클릭을 받음).
개발용 동영상 녹화는 [RECORDING.md](RECORDING.md).

PIE 단축키: Alt+P 시작, Esc 정지, Shift+F1 마우스 놓기, Pause 일시정지. Details 의 "값을 에디터에 유지" 로 플레이 중 값을 반영.

## 2D
XY 평면 + 직교 카메라로 2D 게임 — 스프라이트·시트 애니메이션·플랫포머 이동·카메라 따라가기·2D 물리(Box2D v3: 강체·충돌체·트리거)·타일맵(팔레트 칠하기)·스프라이트 아틀라스 자르기·9-슬라이스·에디터 2D 보기. 컴포넌트는 `Require` 로 필수 컴포넌트를 선언해 빈 오브젝트에 하나만 붙여도 동작한다. 조인트·충돌 레이어, 그리고 월드 이벤트 버스(EventSender·TriggerEvent2D·UIButton → EventResponse)로 코드 없이 데이터·이벤트 드리븐 연결. 자세한 내용은 [2D.md](2D.md).

## 게임 UI
화면 위 2D UI — 캔버스·영역·이미지·텍스트(한글)·버튼·진행 막대·자동 배치. 자세한 내용은 [UI.md](UI.md).

## 에디터 편집 기능
- Hierarchy: 트리, 드래그(가운데=자식 / 위·아래 가장자리=순서), 우클릭 메뉴, F2 이름, 검색
- Viewport: 클릭 선택, W/E/R 기즈모(로컬/월드, 스냅), 우클릭 비행, 휠·팬·Alt 궤도, F 초점
- Details: Transform + 컴포넌트 속성, 컴포넌트 추가/제거/순서/초기화, 선택이 없으면 월드 설정
- 실행 취소/다시 실행 (씬 스냅샷 + 애셋 상태 한 기록, 이름 붙은 항목, Undo History 창에서 클릭 점프, 변화 없는 항목 자동 제거, 저장 지점 기준 dirty — [UNDO.md](UNDO.md)), 복제·복사·붙여넣기, 저장하지 않은 변경 확인
- 기능별 로그(카테고리·카테고리별 출력 수준, Output Log 카테고리 필터, `<앱>.log` + Saved/Logs 보관)와 크래시 보고(미니덤프 + 심볼 콜스택·앱 상태·최근 동작·최근 로그, 다음 시작 때 알림) — [LOGGING.md](LOGGING.md)
- 다른 엔진 애셋 포팅: Unity 프로젝트(YAML 직접 읽기)·Unreal(UE 에디터 Python 내보내기) → 텍스처·메시·머티리얼·사운드·프리팹·씬·uGUI — [PORTING.md](PORTING.md)

## 자동 테스트 인자
- `ce_editor --frames N --autoplay` / `--autolaunch standalone|pip|tray` / `--scene 경로` / `--reset-layout`
- `ce_game --frames N --scene 경로`
- `tools/test/editor_shots.ps1` : 에디터 화면·선택·PIE 이동 캡처 (build/shots)

## 애셋 (2차)
프로젝트 `Content/` 아래 파일, 모두 GUID 로 참조 (`AssetRef`). `AssetManager` 가 목록·로드 캐시·저장 담당.

| 확장자 | 클래스 | 만드는 방법 | 비고 |
|---|---|---|---|
| `.mesh` | MeshAsset | FBX 가져오기 | 서브메시(재질 색), 스키닝이면 스켈레톤 참조 + 뼈별 역바인드 |
| `.skeleton` | SkeletonAsset | FBX 가져오기 | **공유**: 같은 뼈 이름 구조의 FBX 는 기존 스켈레톤을 자동 재사용 (또는 직접 지정) |
| `.anim` | AnimClipAsset | FBX 가져오기 (애니메이션 스택마다) | 뼈 **이름**으로 대응 → 같은 스켈레톤의 모든 메시에 재생 |
| `.sound` | SoundAsset | WAV 가져오기 | 원본 WAV 를 옆에 복사, 볼륨·피치·반복 |
| `.effect` | EffectAsset | 콘텐츠 브라우저 + 새로 만들기 | CPU 파티클: 방출 모양·수명·속도·중력·크기/색 변화, 반투명/더하기 |
| `.ensemble` | EnsembleAsset | 콘텐츠 브라우저 + 새로 만들기 | 트랙(애니메이션/이펙트/사운드/이벤트) × 태스크 타임라인 |

FBX 는 ufbx(MIT)로 읽는다 — `UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY` 로 Y-up·미터에 맞추고, 정점은 바인드 월드 공간에 저장.
저장 시 파일이 읽기 전용(P4 제출 상태)이면 에디터가 `p4 edit` 로 자동 체크아웃한다.

컴포넌트: ModelRenderer(메시, GPU 스키닝 최대 128뼈), Animator(클립 재생·크로스페이드·에디터 미리보기),
ParticleSystem, AudioSource, EnsemblePlayer.

### 앙상블
`EnsembleTask` 파생 리플렉션 클래스가 태스크 종류다 (PlayAnimation / SpawnEffect / PlaySound / LogEvent).
새 종류는 클래스 하나 + `RegisterEngineTypes` 등록이면 편집기 메뉴·속성 편집·저장·MCP 에 자동으로 나타난다 (`Ensemble.h` 주석 참고).
편집기: 트랙 빈 곳 우클릭 → 태스크 추가, 막대 끌기 → 이동, 오른쪽 끝 → 길이, 애셋을 트랙에 끌어다 놓기, 눈금자 끌기 → 스크럽,
선택 오브젝트로 즉시 미리보기 (애니메이션·이펙트·사운드).

## MCP
`docs/MCP.md` 참고 — 에디터 내장 HTTP MCP 서버(44개 도구) + stdio 브리지(`ce_mcp_bridge`).

## 테스트 애셋
`tools/blender/make_test_character.py` (Blender 로 직접 생성: Bot / BotHeavy / Bot_Dance FBX),
`tools/test/make_test_sound.ps1` (효과음 합성) — 외부 저작물 없음.

## 렌더링 (3차)
패스: 그림자(방향광 2048 섀도맵, 텍셀 스냅, 슬로프 바이어스) → HDR(RGBA16F) [절차적 하늘 → PBR 메시·스키닝 모델 → 파티클]
→ 블룸(13탭 다운샘플 6단계 + 텐트 업샘플) → 톤매핑(ACES 근사·노출·감마) → 격자·보조선.

- PBR: GGX / 높이 상관 스미스 / 슐릭, 에너지 보존 확산, 반구 주변광 + 환경 BRDF 근사(Karis), 12탭 포아송 PCF, 점광원 8개, 지수 안개
- 머티리얼 애셋(.material): 베이스 컬러(+맵, sRGB), 금속성·거칠기(+ORM 맵: R 차폐 G 거칠기 B 금속), 노멀맵(탄젠트 없이 화면 미분 TBN —
  Schüler 2013), 발광(+맵), UV 반복, 언릿. 텍스처 애셋(.texture)은 PNG·JPG·TGA 를 stb_image 로 가져와 GPU 밉맵 생성
- FBX 가져오기 시 재질·텍스처를 머티리얼/텍스처 애셋으로 자동 생성. 뷰포트에 머티리얼을 끌어다 놓으면 대상에 지정
- 월드 설정: 하늘 3색·주변광·태양 크기·안개·그림자(거리·바이어스·부드러움)·노출·블룸(세기·임계값)
- 렌더 통계: `SceneRenderer::Stats()` (드로콜·삼각형·그림자 캐스터·파티클·점광원)

## 패키징·Steam·최적화 (4~6차)
- `docs/PACKAGING.md` — Windows 패키지(완료), Android/iOS 준비
- `docs/STEAM.md` — steam_api64.dll 동적 로드 연동
- `docs/OPTIMIZATION.md` — 프로파일러, 절두체 컬링, 인스턴싱, 변환 캐시, 자동 LOD (측정 차트 포함)
