# MCP — Claude · Codex 로 에디터 조작

에디터(`ce_editor.exe`)가 켜지면 내장 MCP 서버가 `http://127.0.0.1:8765/mcp` 에서 대기한다
(Streamable HTTP, JSON-RPC 2.0, 로컬 전용). 리플렉션 기반이라 **새 컴포넌트·태스크·애셋 속성도 별도 코드 없이 도구로 조작**된다.

- 포트 변경: `ce_editor --mcp-port 9000` / 끄기: `--no-mcp`
- 도구 실행은 에디터 메인 스레드에서 한 프레임 안에 처리된다 (에디터 상태와 경합 없음)
- 개발 빌드(Debug·Development) **게임 exe** 도 따로 게임 MCP(`http://127.0.0.1:8766/mcp`, `.mcp.json` 의 `customengine-game`)를 연다 — 입력 재현·화면 캡처·상태 조회. 출시용(Shipping)에는 없다. [DEV_TOOLS.md](DEV_TOOLS.md)
- 통신부는 에디터·게임 공용 `ce_devtools` (`devtools/include/ce/dev/McpServer.h`)

## 연결

### Claude Code
저장소 루트의 `.mcp.json` 이 이미 등록해 둔다 (프로젝트 범위). 수동 등록:
```
claude mcp add --transport http customengine http://127.0.0.1:8765/mcp
```

### Codex
`~/.codex/config.toml`
```toml
[mcp_servers.customengine]
url = "http://127.0.0.1:8765/mcp"
```
HTTP 를 지원하지 않는 버전이면 stdio 브리지를 쓴다:
```toml
[mcp_servers.customengine]
command = "C:/CustomEngine/build/bin/Debug/ce_mcp_bridge.exe"
args = ["--port", "8765"]
```

### 그 밖의 클라이언트 / 스크립트
- stdio 전용 클라이언트: `ce_mcp_bridge.exe [--port 8765]`
- PowerShell: `tools/mcp/mcp_call.ps1 <도구> '<JSON 인자>'` (예: `mcp_call.ps1 tools/list`)
- 예시 시나리오: `tools/mcp/demo_scenario.ps1` — FBX 가져오기 → 캐릭터 배치 → 앙상블 구성 → 저장 → 캡처

## 도구

| 분류 | 도구 |
|---|---|
| 상태·조회 | `editor_get_state`, `list_types`(컴포넌트·태스크·애셋 속성 스키마), `scene_list_objects`, `object_get`(`ids` 로 여러 개를 같은 프레임에 읽음), `log_get`(category·level·filter·detailed) |
| 로그·크래시 | `log_categories`, `log_set_level`(예: `Physics=verbose`), `crash_list`, `crash_get`, `crash_mark_seen`, `debug_crash`(confirm=true, 에디터 종료) — [LOGGING.md](LOGGING.md) |
| 오브젝트 | `object_create`, `object_delete`, `object_duplicate`, `object_set_properties`, `object_reparent`, `object_select` |
| 컴포넌트 | `component_add`, `component_remove`, `component_set_properties` |
| 씬 | `scene_save`, `scene_open`, `scene_new` |
| 실행 취소 | `undo`·`redo`(steps), `undo_history`, `undo_jump`, `undo_clear` — [UNDO.md](UNDO.md) |
| 에디터 UI 자동 조작 | `editor_ui_rect`(패널 버튼·항목 화면 사각형), `panel_focus`(패널 탭 앞으로), `object_select` id 비우면 선택 해제 |
| 플레이 | `play_start`(viewport/standalone/pip/tray, `captureMouse=false` 면 PIE 가 마우스를 잡지 않음), `play_stop`, `play_pause` |
| 애셋 | `asset_list`, `asset_import`(FBX·WAV), `asset_create`(effect/ensemble/sound), `asset_get`, `asset_set_properties`, `asset_place` |
| 포팅 | `port_import`(Unity 프로젝트 / Unreal 내보내기 폴더 → content, `dryRun`·`target`·`subFolder`), `port_window` — [PORTING.md](PORTING.md) |
| 앙상블 | `ensemble_add_track`, `ensemble_add_task`, `ensemble_open`, `ensemble_preview` |
| 화면 | `viewport_set_camera`, `viewport_capture`(PNG 이미지), `editor_capture`(UI 포함 창 전체) |
| 녹화 | `record_start`(target viewport/editor, path, fps, seconds), `record_stop`, `record_status` — [RECORDING.md](RECORDING.md) |
| 월드 | `world_settings`(하늘·안개·그림자·노출·블룸·LOD·KillZ 조회·변경) |
| 프로젝트·패키징 | `project_get`(설정 + 프로젝트·콘텐츠·Saved·엔진 경로, C++ 모듈 여부), `project_set`, `project_generate_solution`, `project_add_cpp_component`, `project_package`(platform windows/android/ios, level Debug/Development/Shipping), `project_package_status` |
| 핫 리로드 | `hot_reload`, `hot_reload_status`(finishedCompiles 로 완료 확인), `live_coding` — [HOT_RELOAD.md](HOT_RELOAD.md) |
| 콘솔 | `console_exec`(명령 실행), `console_guide`(자동 완성 후보·사용법·오류, show 면 입력 줄에 표시) — [CONSOLE.md](CONSOLE.md) |
| 동영상 | `video_player_status`(재생·프레임·첫 프레임 ms), `video_pack_test`(패키징 압축 시험: 용량·로드 시간 전후), `asset_select` — [VIDEO.md](VIDEO.md) |
| Steam | `steam_status`, `steam_achievement` |
| 성능 | `profiler_stats`(프레임·CPU 구간·렌더 통계), `debug_spawn_grid`(부하 시험용 대량 생성) |
| GC | `gc_stats`(캐시 크기·앞당긴 주기 포함), `gc_collect`, `gc_config`(cacheBudgetMB), `gc_selftest`, `gc_objects`(타입별 집계), `gc_why`(참조 경로), `gc_leaks`(PIE 누수 검사), `serialization_verify` — [GC.md](GC.md) |
| 2D | `object_create` kind `sprite`·`player2d`·`camera2d`·`ground2d`·`crate2d`·`ball2d`·`trigger2d`·`tilemap2d`, 타일맵 `tilemap_set_tiles`·`tilemap_get`·`tile_tool`·`tilemap_autotile`(자동 타일), 마우스 자동 조작용 `viewport_world_to_screen`, 스프라이트 슬라이스 `texture_slice`·`sprite_editor_open`, 이벤트 `events_recent`·`event_emit`, 텍스처는 `asset_import`(PNG·JPG) — [2D.md](2D.md) |
| 게임 UI | `object_create` kind `ui_canvas`·`ui_panel`·`ui_text`·`ui_button`·`ui_progress`, `ui_layout`(화면 픽셀 영역·버튼 상태), `ui_click`(플레이 중 버튼 클릭), `ui_events`(최근 UI 이벤트) |

규칙
- 오브젝트는 16진수 ID 또는 이름으로 지정 (`"id": "Bot"`)
- 애셋 속성은 GUID 문자열, enum 은 이름 (`"shape": "Sphere"`), 벡터는 배열 (`"position": [0, 1, 0]`)
- 에디터에서 하는 편집(속성 변경·생성·삭제·애셋 변경)은 이름 붙은 실행 취소 항목으로 남는다 (`undo`, `undo_history`)

## 새 기능을 만들 때
리플렉션에 등록(`CE_CLASS` + `CE_IMPLEMENT_CLASS` + `RegisterEngineTypes`)하면
`list_types`·`component_add`·`*_set_properties`·`ensemble_add_task` 로 자동 노출된다.
리플렉션으로 표현되지 않는 동작(예: 새 편집기 창의 버튼)은 `editor/src/McpServer.cpp` 의 `Tools()` 에 도구를 추가한다.
