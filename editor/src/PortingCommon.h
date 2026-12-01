#pragma once
// 포팅 내부 공용 도구 (PortUnity.cpp / PortUnreal.cpp)
#include "Porting.h"
#include "ce/Asset.h"
#include "ce/Math.h"

#include <filesystem>
#include <memory>
#include <string>

namespace ce { class World; class GameObject; }

namespace ce::editor::port {

std::filesystem::path U8Path(const std::string& s);
std::string           PathStr(const std::filesystem::path& p); // UTF-8, '/' 구분
std::string           SafeName(std::string s);
std::string           Stem(const std::string& path);
std::string           LowerExt(const std::string& path);
std::string           ToLower(std::string s);
bool                  FileExists(const std::string& path);

// 같은 경로 애셋이 있으면 GUID 를 이어받아 덮어쓴다 (다시 포팅해도 씬 참조 유지)
bool SaveAssetAt(Asset& a, const std::string& relDir, const std::string& name);

// 사운드: 원본 WAV 를 relDir 로 복사하고 .sound 를 만든다. GUID (실패 시 "")
std::string ImportSound(const std::string& src, const std::string& relDir, float volume, bool loop);

// 원본 엔진 좌표계 로컬 변환 → 엔진 로컬 행렬
Mat4 MakeTRS(const Vec3& t, const Quat& q, const Vec3& s);
void ApplyLocal(GameObject& obj, const Mat4& local);

// RGBA8 이미지 읽기 (stb_image). 실패 시 false
bool LoadRgba(const std::string& path, int& w, int& h, std::vector<uint8_t>& px);

// 씬 저장 (content 기준 relDir/name.scene). 절대 경로 (실패 시 "")
std::string SaveScene(World& world, const std::string& relDir, const std::string& name);

} // namespace ce::editor::port
