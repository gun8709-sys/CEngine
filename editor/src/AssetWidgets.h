#pragma once
#include <initializer_list>
#include "ce/Asset.h"
#include "imgui.h"

namespace ce::editor {

class EditorContext;

inline constexpr const char* kAssetPayload = "CE_ASSET"; // 드래그 앤 드롭: GUID 문자열(널 포함)

ImU32 AssetTypeColor(AssetType t);
const char* AssetTypeShort(AssetType t); // 아이콘 글자 ("M", "S" ...)
// 사각 아이콘 (종류 색 + 글자)
void DrawAssetIcon(ImDrawList* dl, ImVec2 mn, ImVec2 mx, AssetType t);
// 직전 아이템을 애셋 드래그 원본으로
void AssetDragSource(const AssetManager::Entry& e);
// 직전 아이템에 type 애셋을 떨어뜨리면 GUID 반환 (Unknown 이면 아무 종류)
bool AcceptAssetDrop(AssetType type, std::string& outGuid);
// 애셋 참조 선택 위젯 (목록 팝업 + 드롭 대상). 바뀌면 true
bool AssetPicker(const char* id, AssetRef& ref, AssetType type);

// 리플렉션 속성 표 (Details·앙상블 편집기 공용). assetMode = 애셋 편집 (씬 실행 취소 대신 변경 표시만). 바뀌면 true
bool DrawReflectedProperties(EditorContext& ctx, Object& obj, bool assetMode, std::initializer_list<const char*> skip = {});

} // namespace ce::editor
