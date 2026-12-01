#pragma once

// 에디터 콘솔 명령 (docs/CONSOLE.md). 엔진 기본 명령(help·log.level·gc.* 등, engine/src/Console.cpp)에 더해
// 플레이·씬·오브젝트·컴포넌트·핫 리로드 명령과 모든 MCP 도구(mcp <도구> {json})를 등록하고,
// 인자 자동 완성 후보(object·scene·component·objcomponent·compprop·mcptool·mcpargs)를 제공한다.
namespace ce::editor {

class EditorApp;
class EditorContext;

void InstallEditorConsole(EditorApp& app, EditorContext& ctx);

} // namespace ce::editor
