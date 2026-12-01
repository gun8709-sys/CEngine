#pragma once
#include <string>
#include <vector>

// 다른 엔진 애셋 포팅 (docs/PORTING.md)
//   Unity : 프로젝트 폴더(Assets/)를 직접 읽는다. .meta GUID 로 참조를 따라가 텍스처(스프라이트 슬라이스)·FBX 모델·
//           머티리얼(.mat)·사운드·프리팹·씬(.unity)을 content/<대상>/ 아래로 옮긴다.
//   Unreal: .uasset 은 비공개 형식이라 UE 에디터 안에서 tools/porting/unreal/ce_export.py 로 FBX·TGA·WAV·JSON 으로
//           내보낸 폴더(ce_export.json)를 읽는다.
// 좌표: Unity(왼손 Y 위 +Z 앞) → Z 반전, Unreal(왼손 Z 위 +X 앞, cm) → (Y, Z, -X)·0.01. 카메라·빛 앞 방향이 엔진(-Z)과 맞는다.
//       FBX 메시는 같은 변환이 되도록 Y 축으로 돌려 가져온다 (Unity 180도, Unreal 90도).
namespace ce::editor {

struct PortOptions
{
    std::string targetDir;          // content 기준 폴더. 비우면 "Ported/<프로젝트 이름>"
    std::string subFolder;          // Unity: Assets 기준 일부 폴더만 (비우면 Assets 전체). Unreal 은 무시
    bool        importScenes = true;   // .unity 씬 / UE 레벨 → .scene
    bool        importPrefabs = true;  // .prefab → .scene (프리팹마다 씬 하나, 씬 안에서는 펼쳐서 배치)
    bool        importAnimations = true;
    bool        dryRun = false;     // 파일을 만들지 않고 목록·경고만
};

struct PortResult
{
    bool                     ok = false;
    std::string              error;
    std::string              targetDir;
    int                      textures = 0, meshes = 0, materials = 0, sounds = 0, scenes = 0, prefabs = 0, objects = 0;
    std::vector<std::string> scenePaths;   // 만든 .scene 절대 경로
    std::vector<std::string> warnings;     // 바꾸지 못한 것 (지원하지 않는 컴포넌트·셰이더 등)
    std::string Summary() const;
};

// unityPath = Unity 프로젝트 폴더(Assets 를 가진 폴더) 또는 그 안의 Assets 하위 폴더
PortResult PortUnityProject(const std::string& unityPath, const PortOptions& options);
// exportDir = ce_export.py 결과 폴더 (ce_export.json 이 있는 곳)
PortResult PortUnrealExport(const std::string& exportDir, const PortOptions& options);

// 폴더 종류 판별: "unity" / "unreal" / "" (모름)
std::string DetectPortSource(const std::string& path);
// source: 0 Unity, 1 Unreal, -1 자동 판별 (에디터 창·MCP 공용)
PortResult RunPort(const std::string& path, int source, const PortOptions& options);

} // namespace ce::editor
