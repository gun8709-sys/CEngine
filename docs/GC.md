# GC 와 델타 직렬화

## 1. 클래스 기본 오브젝트 (CDO) · 델타 직렬화

- `TypeInfo::DefaultObject()` — 리플렉션 타입마다 기본 인스턴스를 하나 둔다 (UE Class Default Object).
  - 처음 부를 때 `factory` 로 만든다 (보통 첫 씬 저장·스냅샷 때). 추상 타입은 `nullptr`.
  - 프로그램이 끝날 때까지 지우지 않는다. 정적 소멸 순서(타입 정보·GC 목록·전역 설정)에 얽히지 않게 일부러 남긴다.
- `detail::WritePropertiesDelta(obj, json)` — 속성 값이 CDO 와 같으면 쓰지 않는다.
  - 실수는 비트 단위로 비교한다.
  - Vec2·Vec3·Color 는 성분별로, AssetRef 는 GUID 로, Enum·Int 는 정수 값으로 비교한다.
- 읽기는 그대로 `ReadProperties` 를 쓴다. 새로 만든 객체(= 생성자 기본값 = CDO)에 파일에 있는 키만 덮으므로, 예전에 전체 값으로 저장한 씬도 그대로 읽힌다.

| 경로 | 쓰기 방식 |
|---|---|
| 씬 저장 `.scene`, PIE 월드 복제, 실행 취소 스냅샷, 복제·복사/붙여넣기 (`Serialization.cpp` 의 `ObjectToJson`·월드 설정) | **델타** |
| 애셋 파일, 프로젝트 설정(`project.json`·`game.json`), MCP 속성 조회·결과, 앙상블 태스크 | 전체 (`WriteProperties`) |

- 델타가 맞으려면, 역직렬화가 `ReadProperties` 를 부르기 직전 객체가 기본값 그대로여야 한다.
  - 씬 읽기는 `World::CreateWithId` + `AddComponent` 로 만든다. 필수 컴포넌트 자동 추가(`init` 이 값을 바꿈)는 하지 않는다.
  - 월드 설정은 `WorldSettings{}` 로 되돌린 뒤 읽는다.
- 생성자 기본값을 바꾸면, 그 속성을 기본값으로 저장했던 씬은 새 기본값을 따른다 (UE 와 같은 의미).
- 검증: MCP `serialization_verify`
  - 현재 월드를 델타로 쓴 뒤 새 월드로 읽는다.
  - 모든 오브젝트·컴포넌트·월드 설정의 **전체** 속성과 ID 를 비교한다.
  - 다시 쓴 문자열이 처음 쓴 것과 글자까지 같은지도 확인한다.
  - 전체 대비 델타 크기(%)를 함께 보고한다.

## 2. 도달 가능성 GC

### 등록과 소유 방식
모든 `Object` 는 생성자에서 전역 GC 목록에 등록되고, 소멸자에서 빠진다.
- 목록은 4096칸 블록으로 나뉘어 있어 항목 주소가 고정된다.
- 항목이 비워질 때마다 번호(serial)가 올라간다.

| 소유 | 누가 지우나 | 예 |
|---|---|---|
| External (기본) | C++ 소유자 (`unique_ptr`·멤버·전역) | 월드의 GameObject·Component, WorldSettings, 프로젝트 설정, CDO, 앙상블 태스크 |
| Gc | GC — 루트에서 닿지 않거나 `MarkPendingKill` 이면 `delete` | `GC::NewObject<T>()` / `GC::NewObjectOfType(type)` |
| Cache | GC 가 AssetManager 캐시에서 내림 (다음 `Load` 때 파일에서 다시 읽음) | 캐시에 든 애셋 |

### 루트
- **External 오브젝트 전부.** 다른 소유자가 살려 두고 있으므로 살아 있는 동안 루트다. 활성 월드(에디터·PIE·미리보기)의 오브젝트가 여기에 들어간다.
- `AddToRoot()` 한 오브젝트.
- 루트 제공자(`GC::AddRootProvider`):
  - AssetManager: 캐시 밖에서 `shared_ptr` 로 잡힌 애셋. 예: 재생 중인 소리, 이펙트 인스턴스, 앙상블 편집기.
  - 에디터: 저장하지 않은 애셋(`dirtyAssets`). 캐시에서 내리면 편집 내용이 사라지기 때문이다.

### 참조 따라가기(마크)
- 리플렉션 `Asset` 속성(AssetRef GUID)을 따라 캐시된 애셋으로 간다.
- `Object::AddReferencedObjects(GcCollector&)` 재정의도 따라간다.
  - `MeshAsset` 은 스켈레톤과 서브메시·LOD 머티리얼 GUID 를 알린다.
  - GC 오브젝트를 가리키는 멤버는 `ObjectPtr<T>` 로 들고 `c.Add(ptr)` 로 알린다 (UE `TObjectPtr` + `UPROPERTY`).
- `MarkPendingKill` 된 오브젝트는 루트가 되지 않고, 그 안의 참조도 따라가지 않는다.
  - `World::Destroy` 는 플레이 중 지우기를 프레임 끝으로 미룬다.
  - 그래도 서브트리 전체를 바로 pending-kill 로 표시하므로, `ObjectPtr` 은 그 순간부터 `nullptr` 이다.

### 약한 참조
- `ObjectPtr<T>` 는 (번호, serial) 을 들고 있다. 대상이 어떤 이유로든 해제되면 `Get()` 이 `nullptr` 이다 (해제된 메모리를 가리키지 않는다).
- 정리 단계 중에는 이번 주기 쓰레기로 판정된 GC·캐시 오브젝트도 `nullptr` 로 돌려준다 (되살림 방지).
- 날 포인터는 프레임을 넘겨 들지 않는다 (UE 와 같은 규칙).

### 주기와 증분
- 기본 설정
  - 주기: 직전 주기가 끝나고 **60초** 뒤.
  - 예산: 프레임당 **1ms**.
- 앱 루프가 프레임마다 `GC::Tick(dt)` 를 부른다.
  - 에디터: `TickEditorGc`
  - 게임: `GameApp`
  - PIP·트레이: `PipApp`
- 한 주기는 세 단계로 나뉘고, 각 단계가 예산을 넘으면 다음 프레임에 이어서 한다.
  1. **Roots** — 목록을 256칸씩 훑어 루트를 회색으로.
  2. **Mark** — 회색을 꺼내 검사(검정)한다. 32개마다 시간을 확인한다.
  3. **Sweep** — 256칸씩 훑는다. 표시되지 않은(또는 pending-kill 인) Gc 오브젝트는 `delete`, Cache 오브젝트는 캐시에서 내린다. 지우기·내리기는 목록 잠금 밖에서 한다.
- 표시 방식: 주기 번호(epoch)로 표시하므로 표시를 지우는 단계가 따로 없다.

### 증분 마크 중 참조 변경 처리
| 위험 | 처리 |
|---|---|
| 이미 검사한(검정) 오브젝트에 흰 오브젝트 참조를 새로 넣음 | **쓰기 장벽**: `ObjectPtr` 대입·복사가 `GC::MarkAlive(대상)` 을 부른다 → 대상이 회색이 된다 (Dijkstra 삽입 장벽). 마크 중이 아니면 비용이 없다 |
| 주기 도중 새로 만든 오브젝트 | **검정으로 할당**: 이번 주기 번호로 표시된 채 태어난다 |
| 주기 도중 `AddToRoot`·소유 변경 | 바로 표시한다 |
| AssetRef(GUID 문자열) 대입은 장벽을 걸 수 없음 | `AssetManager::Load` 캐시 적중이 `MarkAlive` 를 부른다 (읽기 장벽). 이번 주기에 실제로 쓰인 애셋은 산다. 내리기 직전에는 `shared_ptr` 로 밖에서 잡혔는지 다시 확인한다. 잘못 내려도 다음 `Load` 때 다시 읽을 뿐 메모리 안전에는 영향이 없다 |
| 참조를 지워 생긴 쓰레기 | 이번 주기에는 남을 수 있다 (floating garbage). 다음 주기에 정리된다 |

### 설정·도구
- 설정 방법
  - 환경 변수: `CE_GC="interval=60,budget=1,enabled=1,cacheBudget=512"`
  - 코드: `GC::SetConfig`
  - MCP: `gc_config`
- 즉시 실행
  - `GC::Collect(true)`: 지금 끝까지 한다.
  - `GC::Collect(false)`: 증분 주기를 지금 시작한다.
- MCP 도구

  | 도구 | 하는 일 |
  |---|---|
  | `gc_stats` | 단계, 오브젝트 수, 지난 주기의 도달·해제·내린 애셋 수, 단계 수, 최대 단계 ms |
  | `gc_collect {full}` | 즉시 실행 |
  | `gc_config` | 설정 변경 |
  | `gc_selftest` | 도달 가능성·약한 참조·쓰기 장벽·검정 할당·pending-kill 시험 |
  | `serialization_verify` | 델타 직렬화 검증 |

- 프로파일러에는 `GC` 구간이 나온다. 로그 카테고리는 `GC` 다 (주기 끝 Info, 애셋 내림 Debug).

### 애셋 캐시 메모리 예산
- `cacheBudgetMB` (기본 **512**, 0 = 끔): 캐시에 든 애셋의 CPU 쪽 추정 크기 (GPU 메모리 제외 — 텍스처 픽셀·메시 정점/인덱스·애니메이션 키·사운드 PCM·뼈)가 예산을 넘으면 60초 주기를 기다리지 않고 GC 를 시작해 닿지 않는 애셋을 내린다.
- 1초에 한 번 잰다 (`AssetManager` 가 캐시를 훑어 합산 — 캐시 항목 수만큼만 돈다).
- 닿는 애셋만으로 예산을 넘어 주기를 마친 뒤에도 넘으면, 그 크기보다 예산의 4분의 1(최소 16MB) 더 늘 때까지 다시 앞당기지 않는다 (매초 GC 가 도는 것 방지).
- `gc_stats`: `cacheBytes`(마지막으로 잰 크기), `pressureCycles`(앞당긴 주기 수), `lastTrigger`(지난 주기 까닭: 주기·메모리·수동). 로그: "애셋 캐시 …MB 가 예산 …MB 를 넘어 GC 를 앞당김".
- 설정: `CE_GC="cacheBudget=256"`, `gc_config {cacheBudgetMB}`.

### 조사 도구 (UE `obj list` · `obj refs` · PIE 누수 검사 대응)
| 도구 | 콘솔 | 하는 일 |
|---|---|---|
| `gc_objects {filter, limit}` | `gc.list [filter]` | 타입별 개수 · 소유(GC·캐시·C++) · 루트 · pending-kill · 추정 크기 |
| `gc_why {id, component, componentIndex}` | `gc.why <id> [component]` | 루트에서 대상까지 가장 짧은 참조 경로. 대상 = 오브젝트 ID·이름(컴포넌트 타입·`componentIndex`) 또는 **캐시에 올라온** 애셋 GUID·이름 (조사하려고 불러오지 않는다). 이름이 겹치면 오브젝트가 먼저, `asset:이름` 은 애셋만. 같은 이름 애셋이 여럿이면 GUID 목록과 함께 실패. 예: `SpriteRenderer ('GcSprite' 의 컴포넌트) [C++ 소유 (External)] → TextureAsset 'Tiles' (속성 texture)` |
| `gc_leaks {run, checkOnStop}` | `gc.leaks [run]` | PIE 누수 검사 결과 |

- 경로의 간선 이름: `속성 <이름>`(리플렉션 Asset 속성) · `AddReferencedObjects`. 루트 이름: `C++ 소유 (External)` · `AddToRoot` · `루트 제공자`. 정리(Sweep) 단계에 부르면 이번 주기 쓰레기로 판정된 것은 닿지 않는 것으로 본다 (`ObjectPtr` 과 같은 규칙).
- **PIE 누수 검사**: PIE 를 시작할 때와 멈출 때의 생성 순번(`GC::BirthMark`)을 기억하고, 멈춘 뒤 **새 전체 GC 를 한 번 끝까지** 돈 다음 그 사이에 만든 것 중 아직 살아 있는 **GC 소유 오브젝트 · GameObject · 컴포넌트**를 찾는다.
  - 빼는 것: 애셋 캐시(남아도 정상), 클래스 기본 오브젝트(CDO — 플레이 월드 복제가 처음 만들 수 있다), 에디터 월드 소속 오브젝트(플레이 중 핫 리로드가 새로 만든 컴포넌트 등).
  - 있으면 경고 로그. GC 소유 앞 8개는 루트 경로를 붙인다 (GameObject·컴포넌트는 C++ 소유라 경로 대신 이름에 주인이 나온다). 목록은 최대 50줄.
  - 검사하는 때: 플레이 정지(툴바·Esc·`stop`·`play_stop`). 씬 열기·새 씬·저장 후 동작·에디터 종료로 멈출 때는 전체 GC 비용 때문에 건너뛴다. 외부 실행(Standalone·PIP·트레이)은 대상이 아니다. `run` 은 플레이 중이거나 PIE 기록이 없으면 거절한다.
  - 끄기: `gc_leaks {checkOnStop:false}` (끈 동안의 플레이도 `run` 으로 검사할 수 있다).
  - 시험용: `gc_leaks {makeTestLeak:true}` 는 루트에 붙인 GC 오브젝트를 만들고, `{clearTestLeaks:true}` 는 놓아준다.
- 코드: `GC::ForEachObject` · `GC::FindRootPath` · `GC::FindRootPaths`(여러 대상을 너비 우선 탐색 한 번으로) · `GC::FormatPath` · `GC::Describe` · `GC::EstimateBytes` · `GC::Census` · `GC::FindLeaksSince`. 메인 스레드 디버그용 — `ForEachObject` 는 목록 잠금을 잡은 채 부르므로 콜백 안에서 오브젝트를 만들거나 지우지 않는다.
- 시험: `tools/mcp/test_gc_tools.ps1`

### 스레드
- GC 는 메인 스레드에서만 진행한다.
- 오브젝트 등록·해제와 `MarkAlive` 는 잠금으로 보호되어 다른 스레드에서 불러도 된다.
- 다른 스레드가 오브젝트를 만드는 중에 GC 가 그 오브젝트를 검사하지는 않는다.
  - 주기 중에 생성된 오브젝트는 검정으로 할당된다.
  - 검정 오브젝트는 검사하지 않는다.
