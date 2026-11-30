# CustomEngine 구조 (1차: 에디터 + 플레이)

## 모듈
| 폴더 | 산출물 | 내용 |
|---|---|---|
| `engine/` | `ce_engine.lib` | 수학, 리플렉션, 오브젝트 모델(World·GameObject·Component), 직렬화, 입력, 렌더러 |
| `editor/` | `ce_editor.exe` | Dear ImGui 도킹 에디터 (Hierarchy · Viewport · Details · Output Log) |
| `game/` | `ce_game.exe` | 독립 실행 런타임 — 일반 창 / `--pip` / `--tray` |
| `shaders/` | `build/shaders/*.dxil, *.spv` | HLSL 단일 소스, DXC 로 D3D12·Vulkan 용 컴파일 |
| `content/scenes/` | `*.scene` | 씬 파일 (UTF-8 JSON) |

모든 실행 파일은 `build/bin/<구성>/` 한 폴더에 모인다 (에디터가 옆의 `ce_game.exe` 를 띄움).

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
FirstPersonController(WASD·마우스·점프, 충돌), Rotator, Oscillator.

## 플레이
| 방식 | 동작 |
|---|---|
| 뷰포트 (PIE) | 에디터 월드를 직렬화→역직렬화로 복제해 BeginPlay. 씬의 주 카메라로 Viewport 에 그림. 정지하면 복제본을 버림 |
| 독립 창 | 현재 월드를 `Saved/PlayTemp_*.scene` 로 저장 → `ce_game.exe --scene ...` |
| PIP | `ce_game.exe --pip --scene ...` (투명 오버레이, 크기 잠금·버튼 옵션) |
| 트레이 | `ce_game.exe --tray --scene ...` (Ctrl+좌우 클릭 드래그로 PIP) |

PIE 단축키: Alt+P 시작, Esc 정지, Shift+F1 마우스 놓기, Pause 일시정지. Details 의 "값을 에디터에 유지" 로 플레이 중 값을 반영.

## 에디터 편집 기능
- Hierarchy: 트리, 드래그(가운데=자식 / 위·아래 가장자리=순서), 우클릭 메뉴, F2 이름, 검색
- Viewport: 클릭 선택, W/E/R 기즈모(로컬/월드, 스냅), 우클릭 비행, 휠·팬·Alt 궤도, F 초점
- Details: Transform + 컴포넌트 속성, 컴포넌트 추가/제거/순서/초기화, 선택이 없으면 월드 설정
- 실행 취소/다시 실행(월드 스냅샷), 복제·복사·붙여넣기, 저장하지 않은 변경 확인

## 자동 테스트 인자
- `ce_editor --frames N --autoplay` / `--autolaunch standalone|pip|tray` / `--scene 경로` / `--reset-layout`
- `ce_game --frames N --scene 경로`
- `tools/test/editor_shots.ps1` : 에디터 화면·선택·PIE 이동 캡처 (build/shots)
