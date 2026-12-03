#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "ce/AssetRef.h"
#include "ce/Math.h"
#include "ce/Object.h"

// ─────────────────────────────────────────────────────────────────────────────
// 애셋 (content/ 아래 파일). 모든 애셋은 GUID 를 가지며 AssetManager 가 GUID → 경로 → 로드(캐시)를 맡는다.
//   메시·스켈레톤·애니메이션: FBX 임포트로 생성 (편집 불가 데이터 + 일부 설정)
//   사운드·이펙트·앙상블: 에디터에서 만들고 Details/전용 편집기로 수정 (리플렉션 속성)
// 파일 형식: JSON 텍스트, 큰 숫자 데이터(정점·키프레임)가 있으면 "CEASSET1" 컨테이너(JSON 헤더 + 바이너리 블롭)
// ─────────────────────────────────────────────────────────────────────────────

namespace ce {

class Asset : public Object
{
    CE_CLASS(Asset, Object)
public:
    std::string guid;
    std::string name;
    std::string path; // 절대 경로 (런타임 정보, 파일에는 저장 안 함)

    virtual AssetType Type() const = 0;

    // 파일 데이터 읽기/쓰기. jsonData = "data" 객체(JSON 텍스트), blob = 큰 숫자 데이터.
    // 기본 구현은 리플렉션 속성만 쓴다 (사운드·이펙트 등). 메시·스켈레톤·애니메이션은 재정의
    virtual void WriteData(std::string& jsonData, std::vector<uint8_t>& blob) const;
    virtual bool ReadData(const std::string& jsonData, const uint8_t* blob, size_t blobSize);

    // 에디터 실행 취소용 상태 (편집할 수 있는 부분만, 큰 블롭 제외). 기본 = 리플렉션 속성
    virtual std::string UndoState() const;
    virtual bool        RestoreUndoState(const std::string& state);
};

// ─── 메시 ───────────────────────────────────────────────────────────────────

struct SkinnedVertex
{
    float   pos[3];
    float   normal[3];
    float   uv[2];
    uint8_t bones[4];   // 스켈레톤 뼈 인덱스
    float   weights[4]; // 합 1
};
static_assert(sizeof(SkinnedVertex) == 52, "정점 배치가 셰이더와 맞아야 합니다");

struct SubMesh
{
    std::string name;     // 재질 이름
    uint32_t    indexStart = 0;
    uint32_t    indexCount = 0;
    Color       color{ 0.8f, 0.8f, 0.8f, 1 }; // 재질 기본색
    std::string material;               // 머티리얼 애셋 GUID (비어 있으면 color 사용)
};

class MeshAsset : public Asset
{
    CE_CLASS(MeshAsset, Asset)
public:
    AssetType Type() const override { return AssetType::Mesh; }
    void WriteData(std::string& jsonData, std::vector<uint8_t>& blob) const override;
    bool ReadData(const std::string& jsonData, const uint8_t* blob, size_t blobSize) override;

    AssetRef                   skeleton;    // 비어 있으면 정적 메시
    std::vector<SkinnedVertex> vertices;
    std::vector<uint32_t>      indices;
    std::vector<SubMesh>       submeshes;
    // 자동 LOD (임포트 시 meshoptimizer 로 생성). lods[i] 는 화면 크기가 screenSize 보다 작아지면 쓴다. 서브메시 순서·재질은 LOD0 과 같다
    struct Lod { float screenSize = 0.0f; std::vector<SubMesh> submeshes; };
    std::vector<Lod>           lods;
    std::vector<Mat4>          inverseBind; // 스켈레톤 뼈 수만큼 (이 메시의 바인드 포즈 기준)
    Vec3                       boundsMin{ -0.5f, -0.5f, -0.5f };
    Vec3                       boundsMax{ 0.5f, 0.5f, 0.5f };
    // 런타임 전용 (저장 안 함): 코드가 정점·인덱스를 바꾸면 증가 → 렌더러가 GPU 버퍼를 다시 올린다 (천·물결 같은 절차적 메시)
    uint32_t                   revision = 0;

    bool IsSkinned() const { return skeleton.IsSet() && !inverseBind.empty(); }
    // GC: 스켈레톤·서브메시 머티리얼(GUID 문자열)도 이 메시가 살아 있는 동안 캐시에 남긴다
    void AddReferencedObjects(GcCollector& c) const override;
};

// ─── 스켈레톤 (여러 메시·애니메이션이 공유) ───────────────────────────────────

struct Bone
{
    std::string name;
    int         parent = -1; // 부모 인덱스 (항상 자기보다 앞)
    Transform   bindLocal;   // 기준 포즈 (부모 기준)
};

class SkeletonAsset : public Asset
{
    CE_CLASS(SkeletonAsset, Asset)
public:
    AssetType Type() const override { return AssetType::Skeleton; }
    void WriteData(std::string& jsonData, std::vector<uint8_t>& blob) const override;
    bool ReadData(const std::string& jsonData, const uint8_t* blob, size_t blobSize) override;

    std::vector<Bone> bones;

    int  FindBone(const std::string& boneName) const;
    // 로컬 포즈 → 모델 공간 뼈 행렬 (부모 순서대로 누적)
    void LocalToModel(const std::vector<Transform>& local, std::vector<Mat4>& model) const;
    void BindPose(std::vector<Transform>& local) const;
};

// ─── 애니메이션 클립 (뼈 이름으로 대응 → 같은 뼈 이름을 가진 스켈레톤이면 재생 가능) ─────

class AnimClipAsset : public Asset
{
    CE_CLASS(AnimClipAsset, Asset)
public:
    AssetType Type() const override { return AssetType::AnimClip; }
    void WriteData(std::string& jsonData, std::vector<uint8_t>& blob) const override;
    bool ReadData(const std::string& jsonData, const uint8_t* blob, size_t blobSize) override;

    AssetRef                 skeleton;   // 임포트 기준 스켈레톤 (목록 필터용)
    float                    duration = 0.0f;
    float                    frameRate = 30.0f;
    uint32_t                 frameCount = 0;
    std::vector<std::string> trackBones; // 트랙 i 의 뼈 이름
    std::vector<Transform>   keys;       // [트랙][프레임] = trackBones.size() * frameCount

    // time 의 포즈를 skeleton 뼈 순서로 out 에 기록 (트랙 없는 뼈는 그대로). boneMap = 스켈레톤 뼈 → 트랙 (-1 없음)
    void Sample(float time, const std::vector<int>& boneMap, std::vector<Transform>& out) const;
    std::vector<int> BuildBoneMap(const SkeletonAsset& skel) const;
};

// ─── 사운드 ─────────────────────────────────────────────────────────────────

class SoundAsset : public Asset
{
    CE_CLASS(SoundAsset, Asset)
public:
    AssetType Type() const override { return AssetType::Sound; }
    bool RestoreUndoState(const std::string& state) override; // 원본 파일이 바뀌었을 수 있으니 다시 디코딩하게

    std::string source;   // 사운드 애셋 옆 원본 파일 이름 (.wav)
    float       volume = 1.0f;
    bool        loop = false;
    float       pitch = 1.0f;

    // 런타임: 디코딩된 PCM (AudioSystem 장치 형식, float32)
    std::vector<float> pcm;
    int                channels = 0;
    int                sampleRate = 0;
    bool               decoded = false;
    float              Length() const { return (channels && sampleRate) ? static_cast<float>(pcm.size()) / channels / sampleRate : 0.0f; }
};

// ─── 이펙트 (파티클) ────────────────────────────────────────────────────────

enum class ParticleBlend : int { Alpha = 0, Additive = 1 };
enum class EmitterShape : int { Point = 0, Sphere = 1, Box = 2, Cone = 3 };

class EffectAsset : public Asset
{
    CE_CLASS(EffectAsset, Asset)
public:
    AssetType Type() const override { return AssetType::Effect; }

    // 방출
    float         duration = 1.0f;     // 방출 시간 (초). loop 면 반복
    bool          loop = true;
    float         emitRate = 30.0f;    // 초당
    int           burstCount = 0;      // 시작 순간 한꺼번에
    int           maxParticles = 500;
    EmitterShape  shape = EmitterShape::Cone;
    Vec3          shapeSize{ 0.2f, 0.2f, 0.2f }; // 구 반지름(x) / 상자 크기 / 원뿔 바닥 반지름(x)
    float         coneAngle = 25.0f;   // 도
    // 입자
    float         lifetimeMin = 0.8f, lifetimeMax = 1.4f;
    float         speedMin = 1.5f, speedMax = 3.0f;
    Vec3          direction{ 0, 1, 0 };
    Vec3          gravity{ 0, -2.0f, 0 };
    float         drag = 0.5f;
    float         sizeStart = 0.25f, sizeEnd = 0.05f;
    Color         colorStart{ 1.0f, 0.75f, 0.25f, 1.0f };
    Color         colorEnd{ 1.0f, 0.15f, 0.05f, 0.0f };
    ParticleBlend blend = ParticleBlend::Additive;
    bool          worldSpace = true;   // false 면 소유 오브젝트를 따라 움직임
};

// ─── 텍스처 (RGBA8, GPU 업로드 시 밉맵 생성) ───────────────────────────────────

// 스프라이트 슬라이스 (Unity Sprite Editor 의 한 칸): 텍스처 안의 사각형 하나 = 스프라이트 하나.
// 좌표는 픽셀, 왼쪽 위 원점. border = 9-슬라이스 테두리(픽셀) — 늘여도 모서리·테두리는 그대로 두고 가운데만 늘인다
struct SpriteSlice
{
    std::string name;
    int  x = 0, y = 0, w = 0, h = 0;
    Vec2 pivot{ 0.5f, 0.5f };          // 0,0 = 왼쪽 아래
    int  borderL = 0, borderB = 0, borderR = 0, borderT = 0;
    bool HasBorder() const { return borderL > 0 || borderB > 0 || borderR > 0 || borderT > 0; }
};

class TextureAsset : public Asset
{
    CE_CLASS(TextureAsset, Asset)
public:
    AssetType Type() const override { return AssetType::Texture; }
    void WriteData(std::string& jsonData, std::vector<uint8_t>& blob) const override;
    bool ReadData(const std::string& jsonData, const uint8_t* blob, size_t blobSize) override;
    std::string UndoState() const override;                     // 속성 + 슬라이스 (픽셀 제외)
    bool        RestoreUndoState(const std::string& state) override;

    bool srgb = true;         // 색 데이터(베이스 컬러·발광). 노멀/ORM 맵은 false
    bool generateMips = true;
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> pixels; // width*height*4
    uint32_t revision = 0;       // 내용이 바뀌면 증가 (렌더러 캐시 갱신)
    bool dynamic = false;        // 런타임 전용 (동영상 프레임): 렌더러가 GPU 텍스처를 다시 만들지 않고 내용만 올린다
    std::vector<SpriteSlice> slices; // 비어 있으면 텍스처 전체가 스프라이트 하나 (스프라이트 편집기에서 자른다)

    int  FindSlice(const std::string& sliceName) const;
    // 자르기 (기존 슬라이스는 지운다). 이름 = "<애셋 이름>_<번호>". 만든 개수
    int  SliceGrid(int cellW, int cellH, int offsetX = 0, int offsetY = 0, int padX = 0, int padY = 0, bool skipEmpty = true);
    int  SliceAuto(int minSize = 2, int alphaThreshold = 8); // 투명으로 떨어진 덩어리마다 하나 (위→아래, 왼→오른 순)
    int  SliceSingle();                                      // 텍스처 전체 하나 (9-슬라이스 패널용)
    bool IsRectEmpty(int x, int y, int w, int h, int alphaThreshold = 8) const;};

// ─── 머티리얼 (메탈릭·러프니스 PBR) ──────────────────────────────────────────

class MaterialAsset : public Asset
{
    CE_CLASS(MaterialAsset, Asset)
public:
    AssetType Type() const override { return AssetType::Material; }

    Color    baseColor{ 1, 1, 1, 1 };
    AssetRef baseColorMap;
    float    metallic = 0.0f;
    float    roughness = 0.6f;
    AssetRef ormMap;              // R 차폐(AO), G 거칠기, B 금속성 (glTF 규약) — 위 값과 곱한다
    AssetRef normalMap;
    float    normalStrength = 1.0f;
    bool     normalGreenDown = false; // DirectX 식 노멀맵(초록 아래)이면 켠다
    Color    emissive{ 0, 0, 0, 1 };
    float    emissiveIntensity = 0.0f;
    AssetRef emissiveMap;
    Vec3     tiling{ 1, 1, 0 };   // UV 반복 (x, y)
    bool     unlit = false;
};

// ─── 애셋 관리자 ────────────────────────────────────────────────────────────

class AssetManager
{
public:
    struct Entry
    {
        std::string guid;
        std::string path;      // 절대 경로
        std::string name;      // 파일 이름(확장자 제외)
        std::string relDir;    // content 기준 폴더 ("" = 루트)
        AssetType   type = AssetType::Unknown;
        std::string skeleton;  // 메시·애니메이션의 스켈레톤 GUID (목록 필터용)
    };

    static void        Initialize(const std::string& contentDir); // content/ 전체를 훑어 GUID 목록 생성
    static void        Rescan();
    static const std::string& ContentDir();
    static const std::vector<Entry>& Entries();
    static const Entry* Find(const std::string& guid);
    static const Entry* FindByPath(const std::string& path);
    static std::string NewGuid();

    // 로드 (캐시). 실패하면 nullptr
    static std::shared_ptr<Asset> Load(const std::string& guid);
    template <class T> static std::shared_ptr<T> Get(const AssetRef& ref)
    {
        if (!ref.IsSet()) return nullptr;
        auto a = Load(ref.guid);
        return (a && a->IsA<T>()) ? std::static_pointer_cast<T>(a) : nullptr;
    }
    // 저장 (asset.path 로). 새 애셋이면 목록에 추가
    static bool Save(Asset& asset);
    // 새 애셋을 relDir 폴더에 name 으로 만든다 (GUID 발급, 저장, 캐시 등록)
    template <class T> static std::shared_ptr<T> Create(const std::string& relDir, const std::string& name)
    {
        auto a = std::make_shared<T>();
        if (!CreateImpl(*a, relDir, name)) return nullptr;
        Cache(a);
        return a;
    }
    static void Unload(const std::string& guid);   // 캐시에서 제거 (다음 Load 때 파일에서 다시 읽음)
    static bool Delete(const std::string& guid);   // 파일 삭제
    static bool Rename(const std::string& guid, const std::string& newName);
    static void ClearCache();
    // 패키징: 현재 목록을 manifest.json 으로 / 읽기
    static bool WriteManifest(const std::string& path);
    static bool LoadManifest(const std::string& path);

    // 오디오 디코딩 등 로드 후처리 훅 (AudioSystem 이 등록)
    static void SetSoundDecoder(bool (*decoder)(SoundAsset&));

private:
    static bool CreateImpl(Asset& a, const std::string& relDir, const std::string& name);
    static void Cache(const std::shared_ptr<Asset>& a);
};

} // namespace ce
