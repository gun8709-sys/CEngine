#include "PortingCommon.h"

#include "ce/GameObject.h"
#include "ce/Log.h"
#include "ce/Serialization.h"
#include "ce/World.h"

#include <SDL3/SDL.h>
#include "stb_image.h"

#include <algorithm>
#include <cctype>

namespace ce::editor::port {

std::filesystem::path U8Path(const std::string& s)
{
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

std::string PathStr(const std::filesystem::path& p)
{
    const std::u8string u = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

std::string SafeName(std::string s)
{
    for (char& c : s)
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|' || c == '.') c = '_';
    while (!s.empty() && (s.back() == ' ' || s.back() == '_')) s.pop_back();
    if (s.empty()) s = "Unnamed";
    return s;
}

std::string Stem(const std::string& path)
{
    const size_t sl = path.find_last_of("/\\");
    std::string f = sl == std::string::npos ? path : path.substr(sl + 1);
    const size_t d = f.find_last_of('.');
    return d == std::string::npos || d == 0 ? f : f.substr(0, d);
}

std::string ToLower(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string LowerExt(const std::string& path)
{
    const size_t sl = path.find_last_of("/\\");
    const size_t d = path.find_last_of('.');
    if (d == std::string::npos || (sl != std::string::npos && d < sl)) return "";
    return ToLower(path.substr(d));
}

bool FileExists(const std::string& path)
{
    SDL_PathInfo info;
    return SDL_GetPathInfo(path.c_str(), &info) && info.type == SDL_PATHTYPE_FILE;
}

bool SaveAssetAt(Asset& a, const std::string& relDir, const std::string& name)
{
    const std::string dir = AssetManager::ContentDir() + (relDir.empty() ? "" : "/" + relDir);
    SDL_CreateDirectory(dir.c_str());
    a.name = name;
    a.path = dir + "/" + name + AssetTypeExtension(a.Type());
    if (const AssetManager::Entry* e = AssetManager::FindByPath(a.path)) a.guid = e->guid;
    if (a.guid.empty()) a.guid = AssetManager::NewGuid();
    AssetManager::Unload(a.guid);
    return AssetManager::Save(a);
}

std::string ImportSound(const std::string& src, const std::string& relDir, float volume, bool loop)
{
    const std::string dir = AssetManager::ContentDir() + "/" + relDir;
    SDL_CreateDirectory(dir.c_str());
    const std::string stem = SafeName(Stem(src));
    const std::string fileName = stem + LowerExt(src);
    const std::string dst = dir + "/" + fileName;
    if (!SDL_CopyFile(src.c_str(), dst.c_str())) {
        CE_LOGE(Import, "사운드 복사 실패: %s (%s)", src.c_str(), SDL_GetError());
        return "";
    }
    SoundAsset snd;
    snd.source = fileName;
    snd.volume = volume;
    snd.loop = loop;
    if (!SaveAssetAt(snd, relDir, stem)) return "";
    return snd.guid;
}

Mat4 MakeTRS(const Vec3& t, const Quat& q, const Vec3& s)
{
    return Mat4::Translation(t) * q.ToMatrix() * Mat4::Scale(s);
}

void ApplyLocal(GameObject& obj, const Mat4& local)
{
    local.Decompose(obj.position, obj.rotation, obj.scale);
}

bool LoadRgba(const std::string& path, int& w, int& h, std::vector<uint8_t>& px)
{
    // 경로가 UTF-8 이므로 SDL 로 읽어 메모리에서 디코딩한다 (stbi_load 는 ANSI 경로)
    size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (!data) return false;
    int n = 0;
    stbi_uc* img = stbi_load_from_memory(static_cast<const stbi_uc*>(data), static_cast<int>(size), &w, &h, &n, 4);
    SDL_free(data);
    if (!img) return false;
    px.assign(img, img + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    stbi_image_free(img);
    return true;
}

std::string SaveScene(World& world, const std::string& relDir, const std::string& name)
{
    const std::string dir = AssetManager::ContentDir() + "/" + relDir;
    std::error_code ec;
    std::filesystem::create_directories(U8Path(dir), ec);
    const std::string path = dir + "/" + SafeName(name) + ".scene";
    world.name = SafeName(name);
    return Serialization::SaveWorld(world, path) ? path : std::string();
}

} // namespace ce::editor::port

namespace ce::editor {

std::string PortResult::Summary() const
{
    std::string s = ok ? "포팅 완료" : "포팅 실패";
    if (!error.empty()) s += ": " + error;
    s += " — 텍스처 " + std::to_string(textures) + ", 메시 " + std::to_string(meshes) + ", 머티리얼 " + std::to_string(materials) +
         ", 사운드 " + std::to_string(sounds) + ", 프리팹 " + std::to_string(prefabs) + ", 씬 " + std::to_string(scenes) +
         " (오브젝트 " + std::to_string(objects) + "), 경고 " + std::to_string(warnings.size());
    if (!targetDir.empty()) s += " → content/" + targetDir;
    return s;
}

std::string DetectPortSource(const std::string& path)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path p = port::U8Path(path);
    if (fs::exists(p / "ce_export.json", ec)) return "unreal";
    if (fs::is_directory(p / "Assets", ec) && fs::is_directory(p / "ProjectSettings", ec)) return "unity";
    // Assets 하위 폴더
    for (fs::path q = p; !q.empty() && q.has_relative_path(); q = q.parent_path()) {
        if (q.filename() == "Assets" && fs::is_directory(q.parent_path() / "ProjectSettings", ec)) return "unity";
        if (q == q.parent_path()) break;
    }
    return "";
}

} // namespace ce::editor
