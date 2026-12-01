#pragma once
#include <string>

namespace ce {

// 애셋 종류 (파일 확장자와 1:1)
enum class AssetType : int
{
    Unknown = 0,
    Mesh,      // .mesh     — 정점·인덱스·서브메시, (스킨이면) 스켈레톤 참조
    Skeleton,  // .skeleton — 뼈 계층·바인드 포즈. 여러 메시·애니메이션이 공유
    AnimClip,  // .anim     — 스켈레톤 뼈별 키 (이름으로 대응)
    Sound,     // .sound    — 원본 오디오 파일 + 볼륨 등 설정
    Effect,    // .effect   — 파티클 이미터 정의
    Ensemble,  // .ensemble — 트랙·태스크 타임라인 연출
    Texture,   // .texture  — RGBA8 픽셀 (PNG·JPG·TGA 가져오기)
    Material,  // .material — PBR 재질 (색·맵·금속성·거칠기·발광)
    Video,     // .video    — 원본 동영상 파일 + 재생·패키징 압축 설정 (docs/VIDEO.md)
    Count
};

const char* AssetTypeName(AssetType t);        // "메시" 등 표시 이름
const char* AssetTypeExtension(AssetType t);   // ".mesh" 등
AssetType   AssetTypeFromExtension(const char* ext);

// 애셋 참조 (GUID 문자열). 씬·애셋 파일에는 GUID 로 저장되어 파일을 옮기거나 이름을 바꿔도 끊기지 않는다
struct AssetRef
{
    std::string guid;

    bool IsSet() const { return !guid.empty(); }
    bool operator==(const AssetRef& o) const { return guid == o.guid; }
    bool operator!=(const AssetRef& o) const { return guid != o.guid; }
};

} // namespace ce
