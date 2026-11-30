#pragma once
#include <memory>
#include <string>

namespace ce { class TextureAsset; }

namespace ce::editor {

// 이미지 파일(PNG·JPG·TGA·BMP·PSD 일부, stb_image — MIT/Public Domain)을 텍스처 애셋으로.
// srgb: 1 = 색, 0 = 데이터(노멀·ORM), -1 = 파일 이름으로 추정 (normal/nrm/orm/rough/metal/ao → 데이터)
// 같은 경로의 애셋이 있으면 GUID 를 유지하고 덮어쓴다
std::shared_ptr<TextureAsset> ImportTexture(const std::string& imagePath, const std::string& relDir, int srgb = -1,
                                            const std::string& nameOverride = "");

bool IsImageFile(const std::string& path);

} // namespace ce::editor
