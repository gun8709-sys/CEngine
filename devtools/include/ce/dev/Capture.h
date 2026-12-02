#pragma once
#include <SDL3/SDL.h>
#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <string>

// 개발용 화면 캡처 도우미 (에디터 viewport_capture · 게임 game_capture)
namespace ce::dev {

// GPU 텍스처(색 대상, RGBA8·BGRA8)를 내려받아 PNG 로 저장 (GPU 가 끝날 때까지 기다린다). 폴더가 없으면 만든다
bool SaveTexturePng(SDL_GPUDevice* dev, SDL_GPUTexture* tex, uint32_t w, uint32_t h, SDL_GPUTextureFormat format, const std::string& pngPath);

std::string Base64(const uint8_t* data, size_t size);
// 파일을 MCP 이미지 콘텐츠 {type: image, data, mimeType} 로. 읽기 실패면 null
nlohmann::json McpImageContent(const std::string& path, const char* mimeType = "image/png");

} // namespace ce::dev
