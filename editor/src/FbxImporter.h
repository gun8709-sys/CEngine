#pragma once
#include <string>
#include <vector>

namespace ce::editor {

struct FbxImportOptions
{
    std::string targetDir = "Models"; // content 기준 폴더
    bool        importMesh = true;
    bool        importAnimations = true;
    // 스켈레톤 공유: useSkeletonGuid 가 있으면 그 스켈레톤에 뼈 이름으로 맞춘다.
    // 없고 autoShareSkeleton 이면 같은 뼈 이름을 모두 가진 기존 스켈레톤을 찾아 재사용, 없으면 새로 만든다
    std::string useSkeletonGuid;
    bool        autoShareSkeleton = true;
    float       scale = 1.0f;
    float       sampleRate = 30.0f; // 애니메이션 샘플링 (프레임/초)
    // 포팅: 가져온 데이터를 Y 축으로 돌린다 (0·90·180·270도). Unity 씬 = 180, Unreal 씬 = 90 (docs/PORTING.md)
    int         yawDegrees = 0;
    bool        importMaterials = true; // false 면 FBX 재질로 머티리얼 애셋을 만들지 않는다 (포팅 도구가 원본 엔진 머티리얼로 채운다)
};

struct FbxImportResult
{
    bool                     ok = false;
    std::string              error;
    std::string              meshGuid;
    std::string              skeletonGuid;
    bool                     skeletonShared = false; // 기존 스켈레톤을 재사용했는지
    std::vector<std::string> animGuids;
    std::vector<std::string> messages; // 사용자에게 보여 줄 요약
};

// FBX 파일을 읽어 content/<targetDir>/ 에 .mesh / .skeleton / .anim 애셋을 만든다 (ufbx, MIT).
// 같은 이름의 애셋이 이미 있으면 GUID 를 유지한 채 덮어쓴다 (씬 참조가 끊기지 않는 재임포트)
FbxImportResult ImportFbx(const std::string& fbxPath, const FbxImportOptions& options);

} // namespace ce::editor
