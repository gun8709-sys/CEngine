#pragma once

namespace ce::editor {

class EditorContext;

// 에디터 프레임마다 한 번: 처음 부를 때 "저장 안 한 애셋" 을 GC 루트로 등록하고, 증분 GC 를 진행한다
// (캐시에서 내리면 저장 안 한 편집이 사라지므로 dirtyAssets 는 항상 살린다)
void TickEditorGc(EditorContext& ctx, float dt);

} // namespace ce::editor
