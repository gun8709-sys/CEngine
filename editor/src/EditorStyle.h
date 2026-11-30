#pragma once

namespace ce::editor {

// 에디터 외형(색·간격·폰트). UE 에디터의 FAppStyle/FEditorStyle 대응.
// dpiScale: 모니터 콘텐츠 배율(SDL_GetDisplayContentScale)
void ApplyEditorStyle(float dpiScale);

// 한글 폰트(맑은 고딕) 로드. 실패 시 ImGui 기본 폰트 사용
void LoadEditorFonts();

} // namespace ce::editor
