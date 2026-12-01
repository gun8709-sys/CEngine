#include "EditorGc.h"
#include "EditorContext.h"
#include "ce/GC.h"

namespace ce::editor {

void TickEditorGc(EditorContext& ctx, float dt)
{
    static bool s_registered = false;
    if (!s_registered) {
        s_registered = true;
        EditorContext* c = &ctx; // 에디터 컨텍스트는 앱이 끝날 때까지 산다
        GC::AddRootProvider([c](GcCollector& col) {
            for (const std::string& guid : c->dirtyAssets) col.AddAsset(guid);
        });
    }
    GC::Tick(dt);
}

} // namespace ce::editor
