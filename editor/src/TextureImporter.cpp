#include "TextureImporter.h"
#include "ce/Asset.h"
#include "ce/CrashReporter.h"
#include "ce/Log.h"

#include <SDL3/SDL.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#include "stb_image.h"

#include <algorithm>
#include <cstring>

namespace ce::editor {

namespace {
std::string Lower(std::string s)
{
    for (char& c : s) c = static_cast<char>(SDL_tolower(static_cast<unsigned char>(c)));
    return s;
}
std::string Stem(const std::string& p)
{
    size_t s = p.find_last_of("/\\");
    std::string f = s == std::string::npos ? p : p.substr(s + 1);
    size_t d = f.find_last_of('.');
    return d == std::string::npos ? f : f.substr(0, d);
}
} // namespace

bool IsImageFile(const std::string& path)
{
    const std::string l = Lower(path);
    for (const char* e : { ".png", ".jpg", ".jpeg", ".tga", ".bmp", ".psd", ".gif" })
        if (l.size() > std::strlen(e) && l.compare(l.size() - std::strlen(e), std::strlen(e), e) == 0) return true;
    return false;
}

std::shared_ptr<TextureAsset> ImportTexture(const std::string& imagePath, const std::string& relDir, int srgb, const std::string& nameOverride)
{
    Crash::Breadcrumb("Import", "텍스처 " + imagePath);
    CE_LOGD(Import, "텍스처 가져오기 시작: %s (sRGB 인자 %d)", imagePath.c_str(), srgb);
    size_t size = 0;
    void* file = SDL_LoadFile(imagePath.c_str(), &size); // UTF-8 경로 처리를 위해 SDL 로 읽고 메모리에서 디코딩
    if (!file) {
        CE_LOGW(Import, "이미지 읽기 실패: %s", imagePath.c_str());
        return nullptr;
    }
    int w = 0, h = 0, comp = 0;
    stbi_uc* px = stbi_load_from_memory(static_cast<const stbi_uc*>(file), static_cast<int>(size), &w, &h, &comp, 4);
    SDL_free(file);
    if (!px) {
        CE_LOGW(Import, "이미지 디코딩 실패 %s: %s", imagePath.c_str(), stbi_failure_reason());
        return nullptr;
    }
    auto tex = std::make_shared<TextureAsset>();
    tex->width = static_cast<uint32_t>(w);
    tex->height = static_cast<uint32_t>(h);
    tex->pixels.assign(px, px + static_cast<size_t>(w) * h * 4);
    stbi_image_free(px);
    if (srgb < 0) {
        const std::string n = Lower(Stem(imagePath));
        const bool data = n.find("normal") != std::string::npos || n.find("_nrm") != std::string::npos || (n.size() >= 2 && n.compare(n.size() - 2, 2, "_n") == 0) ||
                          n.find("orm") != std::string::npos || n.find("rough") != std::string::npos || n.find("metal") != std::string::npos ||
                          n.find("_ao") != std::string::npos || n.find("occlusion") != std::string::npos;
        tex->srgb = !data;
    } else {
        tex->srgb = srgb != 0;
    }
    const std::string name = nameOverride.empty() ? Stem(imagePath) : nameOverride;
    const std::string dir = AssetManager::ContentDir() + (relDir.empty() ? "" : "/" + relDir);
    SDL_CreateDirectory(dir.c_str());
    tex->name = name;
    tex->path = dir + "/" + name + AssetTypeExtension(AssetType::Texture);
    if (const AssetManager::Entry* e = AssetManager::FindByPath(tex->path)) tex->guid = e->guid;
    if (!tex->guid.empty()) {
        // 다시 가져오기: 사용자가 고친 속성(sRGB 등)과 슬라이스는 옛 애셋에서 옮긴다 (슬라이스는 새 크기에 맞게 잘림).
        // 픽셀·크기는 새 이미지 그대로 — RestoreUndoState 가 그렇게 동작한다
        if (auto old = AssetManager::Get<TextureAsset>(AssetRef{ tex->guid })) {
            tex->RestoreUndoState(old->UndoState());
            if (srgb >= 0) tex->srgb = srgb != 0; // 호출자가 직접 정한 값은 그대로 따른다
        }
    }
    if (tex->guid.empty()) tex->guid = AssetManager::NewGuid();
    AssetManager::Unload(tex->guid);
    if (!AssetManager::Save(*tex)) return nullptr;
    CE_LOGI(Import, "텍스처 가져옴: %s (%dx%d, %s)", name.c_str(), w, h, tex->srgb ? "색" : "데이터");
    return tex;
}

} // namespace ce::editor
