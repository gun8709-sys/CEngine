#include "ce/BodyTracking.h"

#include "ce/Asset.h"
#include "ce/Console.h"
#include "ce/Events.h"
#include "ce/Log.h"
#include "ce/Pak.h"
#include "ce/UI.h"
#include "ce/Video.h"
#include "ce/World.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>

#if CE_HAS_ONNXRUNTIME
#include <onnxruntime_c_api.h>
#endif

// 몸 추적 (docs/BODY_TRACKING.md). 추론 런타임(ONNX Runtime)은 실행 시 불러오므로, 라이브러리가 없으면
// 몸 추적만 꺼지고 게임은 그대로 실행된다 (상태·로그로 알림)

namespace ce {

CE_IMPLEMENT_CLASS(BodyTracker, "몸 추적 (카메라 골격)")
{
    type.EnumProperty(&BodyTracker::source, "source", "입력",
                      { { 0, "Camera", "카메라" }, { 1, "VideoPlayer", "같은 오브젝트 VideoPlayer" }, { 2, "Manual", "코드 (SubmitFrame)" } });
    type.Property(&BodyTracker::frontCamera, "frontCamera", "전면 카메라").Tooltip("셀카 카메라 우선 (없으면 첫 카메라)");
    type.Property(&BodyTracker::cameraWidth, "cameraWidth", "카메라 너비").Range(64, 4096);
    type.Property(&BodyTracker::cameraHeight, "cameraHeight", "카메라 높이").Range(64, 4096);
    type.Property(&BodyTracker::modelPath, "modelPath", "모델 경로").Tooltip("비우면 엔진 기본 MoveNet Lightning (models/)");
    type.Property(&BodyTracker::minScore, "minScore", "관절 신뢰도 기준").Range(0.0f, 1.0f).Speed(0.01f);
    type.Property(&BodyTracker::maxFps, "maxFps", "추론 상한 FPS").Range(0.0f, 240.0f).Tooltip("0 = 제한 없음");
    type.Property(&BodyTracker::mirror, "mirror", "좌우 반전 (거울)");
    type.Property(&BodyTracker::smoothing, "smoothing", "떨림 줄이기 (1€ 필터)");
    type.Property(&BodyTracker::smoothMinCutoff, "smoothMinCutoff", "필터 최소 차단 주파수").Range(0.01f, 20.0f).Speed(0.05f);
    type.Property(&BodyTracker::smoothBeta, "smoothBeta", "필터 속도 반응").Range(0.0f, 10.0f).Speed(0.01f);
    type.Property(&BodyTracker::showPreview, "showPreview", "UIImage 에 미리보기");
    type.Property(&BodyTracker::drawSkeleton, "drawSkeleton", "미리보기에 골격");
    type.Property(&BodyTracker::detectedEvent, "detectedEvent", "찾음 이벤트");
    type.Property(&BodyTracker::lostEvent, "lostEvent", "놓침 이벤트");
}

namespace BodyTracking {

namespace {

constexpr int kModelJoints = 17; // MoveNet 출력 관절 수
constexpr int kFullCheckInterval = 15; // 좁힌 영역으로 추적 중에도 이 프레임마다 전체 영상을 다시 본다

const char* const kJointNames[kBodyJointCount] = {
    "nose", "left_eye", "right_eye", "left_ear", "right_ear",
    "left_shoulder", "right_shoulder", "left_elbow", "right_elbow", "left_wrist", "right_wrist",
    "left_hip", "right_hip", "left_knee", "right_knee", "left_ankle", "right_ankle", "neck", "pelvis",
};
const char* const kJointDisplay[kBodyJointCount] = {
    "코", "왼 눈", "오른 눈", "왼 귀", "오른 귀", "왼 어깨", "오른 어깨", "왼 팔꿈치", "오른 팔꿈치", "왼 손목", "오른 손목",
    "왼 엉덩이", "오른 엉덩이", "왼 무릎", "오른 무릎", "왼 발목", "오른 발목", "목", "골반",
};

float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

// 두 관절 가운데 (목·골반)
void Midpoint(BodyPose& p, BodyJoint out, BodyJoint a, BodyJoint b)
{
    const BodyKeypoint& ka = p[a];
    const BodyKeypoint& kb = p[b];
    p[out] = BodyKeypoint{ (ka.x + kb.x) * 0.5f, (ka.y + kb.y) * 0.5f, std::min(ka.score, kb.score) };
}

#if CE_HAS_ONNXRUNTIME
// ── ONNX Runtime 불러오기 (한 번) ──
struct OrtLib
{
    std::once_flag once;
    const OrtApi*  api = nullptr;
    OrtEnv*        env = nullptr;
    std::string    error;
};
OrtLib g_ort;

void LoadOrt()
{
    using GetApiBaseFn = const OrtApiBase*(ORT_API_CALL*)();
    GetApiBaseFn getBase = nullptr;
#if CE_ORT_STATIC
    getBase = &OrtGetApiBase; // iOS: 정적 링크
#else
#if defined(_WIN32)
    // 반드시 실행 파일 옆 것을 쓴다 — Windows 에는 버전이 다른 System32\onnxruntime.dll 이 있을 수 있다
    const char* base = SDL_GetBasePath();
    const std::string lib = std::string(base ? base : "") + "onnxruntime.dll";
#elif defined(__APPLE__)
    const std::string lib = "libonnxruntime.dylib";
#else
    const std::string lib = "libonnxruntime.so"; // Android: APK 의 jniLibs
#endif
    SDL_SharedObject* so = SDL_LoadObject(lib.c_str()); // 프로그램 끝까지 유지 (해제하지 않는다)
    if (!so) {
        g_ort.error = "추론 런타임을 불러오지 못했습니다 (" + lib + "): " + SDL_GetError();
        return;
    }
    getBase = reinterpret_cast<GetApiBaseFn>(SDL_LoadFunction(so, "OrtGetApiBase"));
    if (!getBase) {
        g_ort.error = "OrtGetApiBase 를 찾지 못했습니다 (" + lib + ")";
        return;
    }
#endif
    const OrtApiBase* apiBase = getBase();
    const OrtApi* api = apiBase ? apiBase->GetApi(ORT_API_VERSION) : nullptr;
    if (!api) {
        g_ort.error = std::string("추론 런타임 버전이 맞지 않습니다 (필요 API ") + std::to_string(ORT_API_VERSION) + ", 런타임 " +
                      (apiBase ? apiBase->GetVersionString() : "?") + ")";
        return;
    }
    OrtEnv* env = nullptr;
    if (OrtStatus* st = api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "ce", &env)) {
        g_ort.error = std::string("추론 환경 생성 실패: ") + api->GetErrorMessage(st);
        api->ReleaseStatus(st);
        return;
    }
    if (OrtStatus* ts = api->DisableTelemetryEvents(env)) api->ReleaseStatus(ts);
    g_ort.api = api;
    g_ort.env = env;
    CE_LOGI(Body, "추론 런타임 ONNX Runtime %s", apiBase->GetVersionString());
}

const OrtApi* Ort(std::string* why)
{
    std::call_once(g_ort.once, LoadOrt);
    if (!g_ort.api && why) *why = g_ort.error;
    return g_ort.api;
}

// OrtStatus → 오류 글 (status 해제). 성공이면 true
bool OrtOk(const OrtApi* api, OrtStatus* st, std::string* error, const char* what)
{
    if (!st) return true;
    if (error) *error = std::string(what) + ": " + api->GetErrorMessage(st);
    api->ReleaseStatus(st);
    return false;
}
#endif

} // namespace

const char* JointName(BodyJoint j)
{
    const int i = static_cast<int>(j);
    return i >= 0 && i < kBodyJointCount ? kJointNames[i] : "?";
}

const char* JointDisplayName(BodyJoint j)
{
    const int i = static_cast<int>(j);
    return i >= 0 && i < kBodyJointCount ? kJointDisplay[i] : "?";
}

const std::vector<std::pair<BodyJoint, BodyJoint>>& Bones()
{
    using J = BodyJoint;
    static const std::vector<std::pair<J, J>> bones = {
        { J::Nose, J::LeftEye },        { J::Nose, J::RightEye },         { J::LeftEye, J::LeftEar },     { J::RightEye, J::RightEar },
        { J::Nose, J::Neck },           { J::LeftShoulder, J::RightShoulder },
        { J::LeftShoulder, J::LeftElbow }, { J::LeftElbow, J::LeftWrist }, { J::RightShoulder, J::RightElbow }, { J::RightElbow, J::RightWrist },
        { J::LeftShoulder, J::LeftHip }, { J::RightShoulder, J::RightHip }, { J::LeftHip, J::RightHip },
        { J::LeftHip, J::LeftKnee },    { J::LeftKnee, J::LeftAnkle },    { J::RightHip, J::RightKnee },  { J::RightKnee, J::RightAnkle },
        { J::Neck, J::Pelvis },
    };
    return bones;
}

bool CompiledIn()
{
#if CE_HAS_ONNXRUNTIME
    return true;
#else
    return false;
#endif
}

bool RuntimeAvailable(std::string* why)
{
#if CE_HAS_ONNXRUNTIME
    return Ort(why) != nullptr;
#else
    if (why) *why = "이 빌드에는 몸 추적 런타임이 없습니다 (CE_BODY_TRACKING=OFF 또는 지원하지 않는 플랫폼)";
    return false;
#endif
}

std::string DefaultModelPath()
{
#if defined(__ANDROID__)
    return "models/movenet_singlepose_lightning.onnx"; // SDL 이 상대 경로를 APK 애셋으로 연다
#else
    const char* base = SDL_GetBasePath();
    return std::string(base ? base : "") + "models/movenet_singlepose_lightning.onnx";
#endif
}

// ─────────────────────────────────────────────────────────────────────────────
// 추정기
// ─────────────────────────────────────────────────────────────────────────────

struct Estimator::Impl
{
#if CE_HAS_ONNXRUNTIME
    const OrtApi*      api = nullptr;
    OrtSession*        session = nullptr;
    OrtMemoryInfo*     memInfo = nullptr;
    std::string        inputName, outputName;
    ONNXTensorElementDataType inputType = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
#endif
    int                size = 0;           // 입력 S
    std::vector<uint8_t> input;            // S*S*3 원소 (자료형 크기만큼)
    std::vector<float>  sampled;           // S*S*3 RGB (0..255)
    // 잘라낼 영역 (픽셀, 정사각형). 다음 프레임에 앞 결과로 좁힌다
    bool  haveCrop = false;
    float cropX = 0, cropY = 0, cropSize = 0;
    int   sinceFull = 0; // 전체 영상을 마지막으로 본 뒤 프레임 수
    int   cropW = 0, cropH = 0; // 영역을 정한 영상 크기
#if CE_HAS_ONNXRUNTIME
    // 영상의 정사각형 영역(픽셀, 밖은 검은색) 하나를 추론한다
    bool Infer(const uint8_t* rgba, int w, int h, float cx0, float cy0, float cs, float minScore, BodyPose& out, std::string* error);
#endif

    ~Impl()
    {
#if CE_HAS_ONNXRUNTIME
        if (api) {
            if (session) api->ReleaseSession(session);
            if (memInfo) api->ReleaseMemoryInfo(memInfo);
        }
#endif
    }
};

Estimator::Estimator() : m(std::make_unique<Impl>()) {}
Estimator::~Estimator() = default;

bool Estimator::IsLoaded() const
{
#if CE_HAS_ONNXRUNTIME
    return m->session != nullptr;
#else
    return false;
#endif
}

int Estimator::InputSize() const { return m->size; }

void Estimator::ResetTracking()
{
    m->haveCrop = false;
    m->sinceFull = 0;
}

bool Estimator::Load(const std::string& modelPath, std::string* error)
{
#if CE_HAS_ONNXRUNTIME
    std::string why;
    const OrtApi* api = Ort(&why);
    if (!api) {
        if (error) *error = why;
        return false;
    }
    std::vector<uint8_t> bytes;
    if (!Vfs::ReadFile(modelPath, bytes) || bytes.empty()) {
        if (error) *error = "모델 파일을 읽지 못했습니다: " + modelPath;
        return false;
    }
    auto im = std::make_unique<Impl>(); // 다 채운 뒤에만 바꾼다 — 실패하면 이전 상태 그대로, 새 세션은 소멸자가 해제
    im->api = api;
    OrtSessionOptions* opts = nullptr;
    if (!OrtOk(api, api->CreateSessionOptions(&opts), error, "세션 옵션")) return false;
    // 작은 모델이라 스레드 2개면 충분하다 (게임 스레드·렌더와 다투지 않게)
    const int threads = std::clamp(SDL_GetNumLogicalCPUCores() / 4, 1, 2);
    bool ok = OrtOk(api, api->SetIntraOpNumThreads(opts, threads), error, "스레드 수") &&
              OrtOk(api, api->SetSessionGraphOptimizationLevel(opts, ORT_ENABLE_ALL), error, "그래프 최적화") &&
              // 추론 사이에 작업 스레드가 돌며 기다리지 않게 (모바일 배터리)
              OrtOk(api, api->AddSessionConfigEntry(opts, "session.intra_op.allow_spinning", "0"), error, "스레드 대기 설정") &&
              OrtOk(api, api->CreateSessionFromArray(g_ort.env, bytes.data(), bytes.size(), opts, &im->session), error, "모델 열기");
    api->ReleaseSessionOptions(opts);
    if (!ok) return false;
    ok = OrtOk(api, api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &im->memInfo), error, "메모리 정보");
    if (!ok) return false;

    // 입력·출력 이름과 모양 (MoveNet: [1,S,S,3] → [1,1,17,3])
    OrtAllocator* alloc = nullptr;
    if (!OrtOk(api, api->GetAllocatorWithDefaultOptions(&alloc), error, "할당기")) return false;
    size_t nIn = 0, nOut = 0;
    if (!OrtOk(api, api->SessionGetInputCount(im->session, &nIn), error, "입력 수") ||
        !OrtOk(api, api->SessionGetOutputCount(im->session, &nOut), error, "출력 수"))
        return false;
    if (nIn != 1 || nOut < 1) {
        if (error) *error = "MoveNet 형식이 아닙니다 (입력 " + std::to_string(nIn) + "개, 출력 " + std::to_string(nOut) + "개)";
        return false;
    }
    char* name = nullptr;
    if (!OrtOk(api, api->SessionGetInputName(im->session, 0, alloc, &name), error, "입력 이름")) return false;
    im->inputName = name;
    api->AllocatorFree(alloc, name);
    if (!OrtOk(api, api->SessionGetOutputName(im->session, 0, alloc, &name), error, "출력 이름")) return false;
    im->outputName = name;
    api->AllocatorFree(alloc, name);

    // 출력: float [.., 17, 3] (y·x·점수). 다른 자료형·배치(fp16, MultiPose 등)는 범위 밖을 읽게 되므로 거부
    {
        OrtTypeInfo* oti = nullptr;
        if (!OrtOk(api, api->SessionGetOutputTypeInfo(im->session, 0, &oti), error, "출력 형식")) return false;
        const OrtTensorTypeAndShapeInfo* oinfo = nullptr;
        ONNXTensorElementDataType otype = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
        size_t odims = 0;
        int64_t oshape[8] = {};
        bool good = OrtOk(api, api->CastTypeInfoToTensorInfo(oti, &oinfo), error, "출력 텐서") && oinfo &&
                    OrtOk(api, api->GetTensorElementType(oinfo, &otype), error, "출력 자료형") &&
                    OrtOk(api, api->GetDimensionsCount(oinfo, &odims), error, "출력 차원") && odims >= 2 && odims <= 8 &&
                    OrtOk(api, api->GetDimensions(oinfo, oshape, odims), error, "출력 모양");
        api->ReleaseTypeInfo(oti);
        if (!good) return false;
        const int64_t last = oshape[odims - 1], joints = oshape[odims - 2];
        if (otype != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || (last > 0 && last != 3) || (joints > 0 && joints != kModelJoints)) {
            if (error) *error = "MoveNet SinglePose 출력 형식(float [1,1,17,3])이 아닙니다";
            return false;
        }
    }
    OrtTypeInfo* ti = nullptr;
    if (!OrtOk(api, api->SessionGetInputTypeInfo(im->session, 0, &ti), error, "입력 형식")) return false;
    const OrtTensorTypeAndShapeInfo* tinfo = nullptr;
    size_t dims = 0;
    int64_t shape[4] = { 0, 0, 0, 0 };
    ok = OrtOk(api, api->CastTypeInfoToTensorInfo(ti, &tinfo), error, "입력 텐서") && tinfo &&
         OrtOk(api, api->GetTensorElementType(tinfo, &im->inputType), error, "입력 자료형") &&
         OrtOk(api, api->GetDimensionsCount(tinfo, &dims), error, "입력 차원") && dims == 4 &&
         OrtOk(api, api->GetDimensions(tinfo, shape, 4), error, "입력 모양");
    api->ReleaseTypeInfo(ti);
    if (!ok || dims != 4) {
        if (error && error->empty()) *error = "입력이 4차원이 아닙니다";
        return false;
    }
    // 크기가 고정이 아니면(-1) 다른 축 값, 둘 다 없으면 Lightning 기본 192
    const int64_t side = shape[1] > 0 ? shape[1] : (shape[2] > 0 ? shape[2] : 192);
    im->size = static_cast<int>(std::clamp<int64_t>(side, 0, 4096));
    if (shape[3] > 0 && shape[3] != 3) {
        if (error) *error = "입력 채널이 3(RGB)이 아닙니다";
        return false;
    }
    if (im->size < 32 || im->size > 1024 || (shape[1] > 0 && shape[2] > 0 && shape[2] != shape[1])) {
        if (error) *error = "입력 크기가 정사각형 32~1024 가 아닙니다";
        return false;
    }
    size_t elem = 0;
    switch (im->inputType) {
    case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32:
    case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT: elem = 4; break;
    case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8: elem = 1; break;
    default:
        if (error) *error = "지원하지 않는 입력 자료형 " + std::to_string(static_cast<int>(im->inputType)) + " (int32·float·uint8)";
        return false;
    }
    const size_t n = static_cast<size_t>(im->size) * im->size * 3;
    im->input.assign(n * elem, 0);
    im->sampled.assign(n, 0.0f);
    CE_LOGI(Body, "몸 추적 모델: %s (입력 %dx%d, %s)", modelPath.c_str(), im->size, im->size,
            im->inputType == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32 ? "int32" : (im->inputType == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT ? "float" : "uint8"));
    m = std::move(im);
    return true;
#else
    (void)modelPath;
    RuntimeAvailable(error);
    return false;
#endif
}

namespace {

// 앞 결과(픽셀 좌표)로 다음 잘라낼 영역: 몸통 가운데를 중심으로, 몸 전체가 들어가게 여유를 둔다
bool CropFromPose(const BodyPose& p, int w, int h, float minScore, float& x0, float& y0, float& size)
{
    if (!p.detected) return false;
    using J = BodyJoint;
    const J torso[] = { J::LeftShoulder, J::RightShoulder, J::LeftHip, J::RightHip };
    float cx = 0, cy = 0;
    int n = 0;
    for (J j : torso)
        if (p[j].score >= minScore) {
            cx += p[j].x * static_cast<float>(w);
            cy += p[j].y * static_cast<float>(h);
            ++n;
        }
    if (n < 2) return false;
    cx /= static_cast<float>(n);
    cy /= static_cast<float>(n);
    float torsoRange = 0, bodyRange = 0;
    for (int i = 0; i < kModelJoints; ++i) {
        const BodyKeypoint& k = p.joints[static_cast<size_t>(i)];
        if (k.score < minScore) continue;
        const float d = std::max(std::fabs(k.x * static_cast<float>(w) - cx), std::fabs(k.y * static_cast<float>(h) - cy));
        bodyRange = std::max(bodyRange, d);
        for (J j : torso)
            if (static_cast<int>(j) == i) torsoRange = std::max(torsoRange, d);
    }
    const float full = static_cast<float>(std::max(w, h));
    float half = std::max(torsoRange * 1.9f, bodyRange * 1.2f);
    half = std::max(half, full * 0.08f);
    if (half * 2.0f >= full * 0.95f) return false; // 거의 전체 — 전체 영상으로
    x0 = cx - half;
    y0 = cy - half;
    size = half * 2.0f;
    return true;
}

} // namespace

#if CE_HAS_ONNXRUNTIME
bool Estimator::Impl::Infer(const uint8_t* rgba, int w, int h, float cx0, float cy0, float cs, float minScore, BodyPose& out, std::string* error)
{
    // 잘라낸 영역 → S×S (쌍선형). 영상 밖은 0
    const int S = size;
    const float scale = cs / static_cast<float>(S);
    float* dst = sampled.data();
    for (int iy = 0; iy < S; ++iy) {
        const float sy = cy0 + (static_cast<float>(iy) + 0.5f) * scale - 0.5f;
        const int y0 = static_cast<int>(std::floor(sy));
        const float fy = sy - static_cast<float>(y0);
        for (int ix = 0; ix < S; ++ix, dst += 3) {
            const float sx = cx0 + (static_cast<float>(ix) + 0.5f) * scale - 0.5f;
            const int x0 = static_cast<int>(std::floor(sx));
            const float fx = sx - static_cast<float>(x0);
            float acc[3] = { 0, 0, 0 };
            for (int dy = 0; dy < 2; ++dy) {
                const int yy = y0 + dy;
                if (yy < 0 || yy >= h) continue;
                const float wy = dy ? fy : 1.0f - fy;
                for (int dx = 0; dx < 2; ++dx) {
                    const int xx = x0 + dx;
                    if (xx < 0 || xx >= w) continue;
                    const float wgt = wy * (dx ? fx : 1.0f - fx);
                    const uint8_t* p = rgba + (static_cast<size_t>(yy) * static_cast<size_t>(w) + static_cast<size_t>(xx)) * 4;
                    acc[0] += wgt * p[0];
                    acc[1] += wgt * p[1];
                    acc[2] += wgt * p[2];
                }
            }
            dst[0] = acc[0];
            dst[1] = acc[1];
            dst[2] = acc[2];
        }
    }
    const size_t n = sampled.size();
    switch (inputType) {
    case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32: {
        auto* d = reinterpret_cast<int32_t*>(input.data());
        for (size_t i = 0; i < n; ++i) d[i] = static_cast<int32_t>(std::lround(sampled[i]));
        break;
    }
    case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT: std::memcpy(input.data(), sampled.data(), n * sizeof(float)); break;
    default: {
        uint8_t* d = input.data();
        for (size_t i = 0; i < n; ++i) d[i] = static_cast<uint8_t>(std::clamp(std::lround(sampled[i]), 0L, 255L));
        break;
    }
    }

    const int64_t shape[4] = { 1, S, S, 3 };
    OrtValue* in = nullptr;
    OrtValue* outVal = nullptr;
    if (!OrtOk(api, api->CreateTensorWithDataAsOrtValue(memInfo, input.data(), input.size(), shape, 4, inputType, &in), error, "입력 텐서"))
        return false;
    const char* inNames[] = { inputName.c_str() };
    const char* outNames[] = { outputName.c_str() };
    const OrtValue* ins[] = { in };
    bool ok = OrtOk(api, api->Run(session, nullptr, inNames, ins, 1, outNames, 1, &outVal), error, "추론");
    api->ReleaseValue(in);
    if (!ok) return false;
    float* data = nullptr;
    OrtTensorTypeAndShapeInfo* oinfo = nullptr;
    size_t count = 0;
    ONNXTensorElementDataType otype = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
    ok = OrtOk(api, api->GetTensorMutableData(outVal, reinterpret_cast<void**>(&data)), error, "출력") &&
         OrtOk(api, api->GetTensorTypeAndShape(outVal, &oinfo), error, "출력 모양") &&
         OrtOk(api, api->GetTensorShapeElementCount(oinfo, &count), error, "출력 크기") &&
         OrtOk(api, api->GetTensorElementType(oinfo, &otype), error, "출력 자료형");
    if (oinfo) api->ReleaseTensorTypeAndShapeInfo(oinfo);
    if (ok && (otype != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || count != static_cast<size_t>(kModelJoints) * 3 || !data)) {
        ok = false;
        if (error) *error = "출력이 float 17관절×3 이 아닙니다 (원소 " + std::to_string(count) + "개)";
    }
    if (!ok) {
        api->ReleaseValue(outVal);
        return false;
    }

    BodyPose p;
    p.imageWidth = w;
    p.imageHeight = h;
    float sum = 0;
    int visible = 0;
    for (int i = 0; i < kModelJoints; ++i) {
        const float ky = data[i * 3 + 0], kx = data[i * 3 + 1], ks = data[i * 3 + 2];
        BodyKeypoint& k = p.joints[static_cast<size_t>(i)];
        k.x = (cx0 + kx * cs) / static_cast<float>(w);
        k.y = (cy0 + ky * cs) / static_cast<float>(h);
        k.score = Clamp01(ks);
        // 영상 밖 (여백) 으로 나간 관절은 믿지 않는다
        if (k.x < -0.02f || k.x > 1.02f || k.y < -0.02f || k.y > 1.02f) k.score = 0.0f;
        k.x = Clamp01(k.x); // 약속한 0..1 범위로
        k.y = Clamp01(k.y);
        sum += k.score;
        if (k.score >= minScore) ++visible;
    }
    api->ReleaseValue(outVal);
    Midpoint(p, BodyJoint::Neck, BodyJoint::LeftShoulder, BodyJoint::RightShoulder);
    Midpoint(p, BodyJoint::Pelvis, BodyJoint::LeftHip, BodyJoint::RightHip);
    p.score = sum / static_cast<float>(kModelJoints);
    p.detected = visible >= 5 && p.score >= 0.2f;
    out = p;
    return true;
}
#endif

#if CE_HAS_ONNXRUNTIME
namespace {
// 몸 크기 (보이는 관절 범위의 넓이, 정규화가 아닌 픽셀²) — 여러 사람 중 가장 크게(가깝게) 보이는 사람을 고른다
float BodyArea(const BodyPose& p, float minScore)
{
    if (!p.detected) return 0.0f;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < kModelJoints; ++i) {
        const BodyKeypoint& k = p.joints[static_cast<size_t>(i)];
        if (k.score < minScore) continue;
        x0 = std::min(x0, k.x); x1 = std::max(x1, k.x);
        y0 = std::min(y0, k.y); y1 = std::max(y1, k.y);
    }
    if (x1 < x0) return 0.0f;
    return (x1 - x0) * static_cast<float>(p.imageWidth) * (y1 - y0) * static_cast<float>(p.imageHeight);
}
} // namespace
#endif

bool Estimator::Estimate(const uint8_t* rgba, int w, int h, BodyPose& out, bool tracking, float minScore, std::string* error)
{
#if CE_HAS_ONNXRUNTIME
    if (!m->session) {
        if (error) *error = "모델이 열려 있지 않습니다";
        return false;
    }
    if (!rgba || w <= 0 || h <= 0) {
        if (error) *error = "빈 영상";
        return false;
    }
    // 전체 영상을 가운데 정사각형으로 (모자란 쪽은 검은 여백) — 비율을 지켜야 정확하다
    const float full = static_cast<float>(std::max(w, h));
    const float fullX = (static_cast<float>(w) - full) * 0.5f, fullY = (static_cast<float>(h) - full) * 0.5f;
    const auto t0 = std::chrono::steady_clock::now();
    BodyPose p;
    if (w != m->cropW || h != m->cropH) m->haveCrop = false; // 영상 크기·방향이 바뀌면 앞 영역은 무의미
    m->cropW = w;
    m->cropH = h;
    if (!tracking || !m->haveCrop) {
        if (!m->Infer(rgba, w, h, fullX, fullY, full, minScore, p, error)) return false;
        m->sinceFull = 0;
    } else {
        if (!m->Infer(rgba, w, h, m->cropX, m->cropY, m->cropSize, minScore, p, error)) return false;
        // 좁힌 영역은 처음 잡은 사람에게 붙어 있다 — 가끔 전체를 다시 보고, 더 크게(가깝게) 보이는 사람이나
        // 놓친 사람을 찾으면 그쪽으로 바꾼다 (여러 사람이 비치는 장면·플레이어 교대)
        if (++m->sinceFull >= kFullCheckInterval || !p.detected) {
            m->sinceFull = 0;
            BodyPose f;
            if (!m->Infer(rgba, w, h, fullX, fullY, full, minScore, f, error)) return false;
            if (f.detected && (!p.detected || BodyArea(f, minScore) > BodyArea(p, minScore) * 1.5f)) {
                // 전체 영상 결과를 쓰고, 다음 프레임부터 그 사람 주변을 좁혀 본다 (한 프레임 추론은 최대 2번)
                f.switched = p.detected; // 보던 사람이 있었으면 다른 사람으로 바뀐 것 (떨림 필터를 새로 시작)
                p = f;
            }
        }
    }
    p.inferMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    // 다음 프레임 영역
    m->haveCrop = tracking && CropFromPose(p, w, h, minScore, m->cropX, m->cropY, m->cropSize);
    out = p;
    return true;
#else
    (void)rgba; (void)w; (void)h; (void)out; (void)tracking; (void)minScore;
    RuntimeAvailable(error);
    return false;
#endif
}

// ─────────────────────────────────────────────────────────────────────────────
// 골격 그리기
// ─────────────────────────────────────────────────────────────────────────────

namespace {

struct Rgb { uint8_t r, g, b; };

void Disc(uint8_t* rgba, int w, int h, float cx, float cy, float rad, Rgb c)
{
    const int x0 = std::max(0, static_cast<int>(std::floor(cx - rad))), x1 = std::min(w - 1, static_cast<int>(std::ceil(cx + rad)));
    const int y0 = std::max(0, static_cast<int>(std::floor(cy - rad))), y1 = std::min(h - 1, static_cast<int>(std::ceil(cy + rad)));
    const float r2 = rad * rad;
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            const float dx = static_cast<float>(x) + 0.5f - cx, dy = static_cast<float>(y) + 0.5f - cy;
            if (dx * dx + dy * dy > r2) continue;
            uint8_t* p = rgba + (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4;
            p[0] = c.r;
            p[1] = c.g;
            p[2] = c.b;
            p[3] = 255;
        }
}

void Segment(uint8_t* rgba, int w, int h, float ax, float ay, float bx, float by, float rad, Rgb c)
{
    const float len = std::hypot(bx - ax, by - ay);
    const int steps = std::max(1, static_cast<int>(len / std::max(1.0f, rad * 0.5f)));
    for (int i = 0; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        Disc(rgba, w, h, ax + (bx - ax) * t, ay + (by - ay) * t, rad, c);
    }
}

Rgb SideColor(BodyJoint a, BodyJoint b)
{
    const char* na = JointName(a);
    const char* nb = JointName(b);
    const bool left = std::strncmp(na, "left", 4) == 0 || std::strncmp(nb, "left", 4) == 0;
    const bool right = std::strncmp(na, "right", 5) == 0 || std::strncmp(nb, "right", 5) == 0;
    if (left && !right) return { 255, 150, 30 };  // 왼쪽 주황
    if (right && !left) return { 40, 170, 255 };  // 오른쪽 하늘색
    return { 80, 230, 110 };                      // 가운데 초록
}

} // namespace

void DrawSkeleton(uint8_t* rgba, int w, int h, const BodyPose& pose, float minScore)
{
    if (!rgba || w <= 0 || h <= 0) return;
    const float thick = std::max(1.5f, static_cast<float>(std::min(w, h)) / 220.0f);
    const float fw = static_cast<float>(w), fh = static_cast<float>(h);
    for (const auto& [a, b] : Bones()) {
        const BodyKeypoint& ka = pose[a];
        const BodyKeypoint& kb = pose[b];
        if (ka.score < minScore || kb.score < minScore) continue;
        Segment(rgba, w, h, ka.x * fw, ka.y * fh, kb.x * fw, kb.y * fh, thick, SideColor(a, b));
    }
    for (int i = 0; i < kBodyJointCount; ++i) {
        const BodyKeypoint& k = pose.joints[static_cast<size_t>(i)];
        if (k.score < minScore) continue;
        Disc(rgba, w, h, k.x * fw, k.y * fh, thick * 2.2f, { 255, 255, 255 });
        Disc(rgba, w, h, k.x * fw, k.y * fh, thick * 1.4f, { 230, 40, 60 });
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// 1€ 필터 (Casiez·Roussel·Vogel 2012 의 공개 알고리즘을 직접 구현)
// ─────────────────────────────────────────────────────────────────────────────

void PoseSmoother::Reset()
{
    m_axes = {};
    m_lastTime = -1.0;
}

void PoseSmoother::Apply(BodyPose& pose, double timeSec, float minScore)
{
    const double dt = m_lastTime < 0.0 ? 0.0 : timeSec - m_lastTime;
    m_lastTime = timeSec;
    if (dt <= 0.0 || dt > 1.0) { // 처음·긴 공백: 필터를 지금 값으로 맞춘다
        for (int i = 0; i < kBodyJointCount; ++i) {
            const BodyKeypoint& k = pose.joints[static_cast<size_t>(i)];
            m_axes[static_cast<size_t>(i * 2)] = { k.x, 0, k.score >= minScore };
            m_axes[static_cast<size_t>(i * 2 + 1)] = { k.y, 0, k.score >= minScore };
        }
        return;
    }
    const float fdt = static_cast<float>(dt);
    auto alpha = [fdt](float cutoff) {
        const float tau = 1.0f / (2.0f * 3.14159265f * cutoff);
        return 1.0f / (1.0f + tau / fdt);
    };
    constexpr float kDerivCutoff = 1.0f;
    // 속도는 x·y 를 같은 단위(영상 긴 변 / 초)로 — 정규화 좌표 그대로면 가로·세로 반응이 다르다
    const float longSide = static_cast<float>(std::max(1, std::max(pose.imageWidth, pose.imageHeight)));
    const float axisScale[2] = { static_cast<float>(std::max(1, pose.imageWidth)) / longSide, static_cast<float>(std::max(1, pose.imageHeight)) / longSide };
    for (int i = 0; i < kModelJoints; ++i) { // 목·골반은 아래에서 평활된 어깨·엉덩이로 다시 계산
        BodyKeypoint& k = pose.joints[static_cast<size_t>(i)];
        for (int c = 0; c < 2; ++c) {
            Axis& a = m_axes[static_cast<size_t>(i * 2 + c)];
            float& v = c ? k.y : k.x;
            if (k.score < minScore || !a.init) { // 안 보이던 관절은 필터를 다시 시작
                a = { v, 0, k.score >= minScore };
                continue;
            }
            const float deriv = (v - a.value) / fdt;
            const float ad = alpha(kDerivCutoff);
            a.deriv += ad * (deriv - a.deriv);
            const float cutoff = minCutoff + beta * std::fabs(a.deriv) * axisScale[c];
            a.value += alpha(cutoff) * (v - a.value);
            v = a.value;
        }
    }
    Midpoint(pose, BodyJoint::Neck, BodyJoint::LeftShoulder, BodyJoint::RightShoulder);
    Midpoint(pose, BodyJoint::Pelvis, BodyJoint::LeftHip, BodyJoint::RightHip);
}

} // namespace BodyTracking

// ─────────────────────────────────────────────────────────────────────────────
// BodyTracker 컴포넌트
// ─────────────────────────────────────────────────────────────────────────────

namespace {
std::vector<BodyTracker*> g_trackers; // 메인 스레드 전용
double NowSec() { return static_cast<double>(SDL_GetTicksNS()) * 1e-9; }
constexpr double kCameraRetrySec = 2.0;     // 카메라 없음·열기 실패 후 다시 찾는 간격
constexpr double kCameraDeniedRetrySec = 5.0;
constexpr double kCameraStallSec = 3.0;     // 열린 카메라가 이만큼 프레임을 안 주면 닫고 다시 연다 (뽑힘·백그라운드)
} // namespace

struct BodyTracker::Worker
{
    std::mutex              mu;
    std::condition_variable cv;
    std::thread             thread;
    bool                    quit = false;
    // 입력 (가장 새 프레임 하나만 — 밀리면 바꿔치기)
    std::vector<uint8_t>    in;
    int                     inW = 0, inH = 0;
    uint64_t                inFrame = 0;
    double                  inTime = 0.0;
    bool                    hasIn = false;
    float                   minScore = 0.3f;
    // 결과
    BodyPose                out;
    bool                    hasOut = false;
    enum class LoadState { Pending, Ok, Failed } load = LoadState::Pending;
    std::string             error;
    bool                    newError = false; // 추론 오류 (상태로 알린다)
    std::string             modelPath;

    // 스레드는 항상 여기서 끝낸다 (joinable 인 std::thread 를 그냥 파괴하면 std::terminate)
    ~Worker()
    {
        {
            std::lock_guard<std::mutex> lock(mu);
            quit = true;
        }
        cv.notify_all();
        if (thread.joinable()) thread.join();
    }

    void Run()
    {
        BodyTracking::Estimator est;
        std::string err;
        const bool ok = est.Load(modelPath, &err);
        {
            std::lock_guard<std::mutex> lock(mu);
            load = ok ? LoadState::Ok : LoadState::Failed;
            error = err;
        }
        if (!ok) return;
        std::vector<uint8_t> buf;
        for (;;) {
            int w = 0, h = 0;
            uint64_t frame = 0;
            double time = 0.0;
            float ms = 0.3f;
            {
                std::unique_lock<std::mutex> lock(mu);
                cv.wait(lock, [this] { return quit || hasIn; });
                if (quit) return;
                buf.swap(in);
                w = inW;
                h = inH;
                frame = inFrame;
                time = inTime;
                ms = minScore;
                hasIn = false;
            }
            BodyPose p;
            std::string e;
            const bool good = est.Estimate(buf.data(), w, h, p, true, ms, &e);
            std::lock_guard<std::mutex> lock(mu);
            if (good) {
                p.frame = frame;
                p.timeSec = time;
                out = p;
                hasOut = true;
            } else {
                error = e;
                newError = true;
            }
        }
    }
};

// 카메라 서브시스템은 추적기가 도는 동안 한 번만 켠다 (핫플러그 알림·장치 목록 유지). 카메라 핸들만 다시 연다
struct BodyTracker::CameraState
{
    bool         subsystem = false;
    SDL_Camera*  camera = nullptr;
    SDL_Surface* rgba = nullptr;   // 변환 버퍼
    double       retryAt = 0.0;    // 카메라 핸들을 다시 열어 볼 시각
    double       lastFrameAt = 0.0;

    void CloseCamera(double retryAfter)
    {
        if (camera) SDL_CloseCamera(camera);
        camera = nullptr;
        retryAt = NowSec() + retryAfter;
    }
    ~CameraState()
    {
        if (rgba) SDL_DestroySurface(rgba);
        if (camera) SDL_CloseCamera(camera);
        if (subsystem) SDL_QuitSubSystem(SDL_INIT_CAMERA);
    }
};

BodyTracker::BodyTracker() { g_trackers.push_back(this); }

BodyTracker::~BodyTracker()
{
    Stop(false);
    g_trackers.erase(std::remove(g_trackers.begin(), g_trackers.end(), this), g_trackers.end());
}

const std::vector<BodyTracker*>& BodyTracker::Instances() { return g_trackers; }

bool BodyTracker::JointPosition(BodyJoint j, Vec2& out) const
{
    const int i = static_cast<int>(j);
    if (i < 0 || i >= kBodyJointCount || !m_pose.detected) return false;
    const BodyKeypoint& k = m_pose.joints[static_cast<size_t>(i)];
    if (k.score < minScore) return false;
    out = Vec2{ k.x, k.y };
    return true;
}

bool BodyTracker::HasPreview() const { return m_preview && m_preview->width > 0 && m_preview->height > 0; }

void BodyTracker::SetStatus(const std::string& s)
{
    if (s == m_status) return;
    m_status = s;
    CE_LOGI(Body, "몸 추적 [%s]: %s", Owner() ? Owner()->name.c_str() : "?", s.c_str());
}

void BodyTracker::BeginPlay()
{
    m_gaveUp = false;
    Start();
}

// 월드 종료 중에는 이벤트를 보내지 않는다 (응답이 끝나 가는 월드에 오브젝트를 만들 수 있다)
void BodyTracker::EndPlay() { Stop(false); }

void BodyTracker::Start()
{
    Stop(false);
    m_appliedSource = source;
    m_appliedMirror = mirror;
    m_appliedSmoothing = smoothing;
    m_appliedFront = frontCamera;
    m_appliedCamW = cameraWidth;
    m_appliedCamH = cameraHeight;
    m_appliedModel = modelPath;
    std::string why;
    if (!BodyTracking::RuntimeAvailable(&why)) {
        m_gaveUp = true;
        SetStatus("사용 불가: " + why);
        return;
    }
    m_worker = std::make_unique<Worker>();
    m_worker->modelPath = modelPath.empty() ? BodyTracking::DefaultModelPath() : modelPath;
    m_worker->minScore = minScore;
    Worker* w = m_worker.get();
    m_worker->thread = std::thread([w] { w->Run(); });
    m_pose = BodyPose{};
    m_smoother.Reset();
    m_videoTexture = nullptr;
    m_videoRevision = 0;
    m_submitted = 0;
    m_results = 0;
    m_lastSubmit = -1.0;
    m_fpsWindowStart = m_lastResultTime = -1.0;
    m_fpsWindowCount = 0;
    m_trackFps = 0.0;
    m_detectChangeSince = -1.0;
    m_running = true;
    SetStatus("모델 불러오는 중");
}

void BodyTracker::Stop(bool emitLost)
{
    m_worker.reset(); // ~Worker 가 스레드를 끝내고 기다린다 (모델 로드 중이면 그만큼)
    m_camera.reset();
    m_running = false;
    const bool was = m_pose.detected;
    m_pose = BodyPose{};
    if (emitLost && was && GetWorld() && !lostEvent.empty()) GetWorld()->Events().Emit(lostEvent, Owner());
    SetStatus("정지");
}

void BodyTracker::ApplySettingChanges()
{
    if (modelPath != m_appliedModel) { // 모델이 바뀌면 처음부터 (작업 스레드에서 다시 불러온다)
        Stop(true);
        Start();
        return;
    }
    if (source != m_appliedSource) {
        m_camera.reset(); // 카메라를 안 쓰게 되면 바로 닫는다 (OS 카메라 표시등)
        m_videoTexture = nullptr;
        m_appliedSource = source;
    }
    if (frontCamera != m_appliedFront || cameraWidth != m_appliedCamW || cameraHeight != m_appliedCamH) {
        if (m_camera) m_camera->CloseCamera(0.0); // 다음 Tick 에 새 설정으로 다시 연다
        m_appliedFront = frontCamera;
        m_appliedCamW = cameraWidth;
        m_appliedCamH = cameraHeight;
    }
    if (mirror != m_appliedMirror || smoothing != m_appliedSmoothing) {
        // 좌표계가 바뀌었다 — 필터를 새로 시작하고, 지금 자세도 바로 뒤집는다
        if (mirror != m_appliedMirror)
            for (BodyKeypoint& k : m_pose.joints) k.x = 1.0f - k.x;
        m_smoother.Reset();
        m_appliedMirror = mirror;
        m_appliedSmoothing = smoothing;
        m_poseDirty = true;
    }
}

bool BodyTracker::PollCamera()
{
    const double now = NowSec();
    if (!m_camera) {
        m_camera = std::make_unique<CameraState>();
        if (!SDL_InitSubSystem(SDL_INIT_CAMERA)) {
            SetStatus(std::string("카메라 초기화 실패: ") + SDL_GetError());
            return false;
        }
        m_camera->subsystem = true;
    }
    CameraState& cs = *m_camera;
    if (!cs.subsystem) return false;
    if (!cs.camera) {
        if (now < cs.retryAt) return false;
        cs.retryAt = now + kCameraRetrySec;
        int count = 0;
        SDL_CameraID* ids = SDL_GetCameras(&count);
        SDL_CameraID pick = 0;
        for (int i = 0; ids && i < count; ++i) {
            const SDL_CameraPosition pos = SDL_GetCameraPosition(ids[i]);
            if (!pick) pick = ids[i];
            if ((frontCamera && pos == SDL_CAMERA_POSITION_FRONT_FACING) || (!frontCamera && pos == SDL_CAMERA_POSITION_BACK_FACING)) {
                pick = ids[i];
                break;
            }
        }
        SDL_free(ids);
        if (!pick) {
            SetStatus("카메라 없음");
            return false;
        }
        SDL_CameraSpec spec{};
        spec.format = SDL_PIXELFORMAT_UNKNOWN; // 기기 기본 형식 (아래에서 RGBA 로 변환)
        spec.width = std::clamp(cameraWidth, 64, 4096);
        spec.height = std::clamp(cameraHeight, 64, 4096);
        spec.framerate_numerator = 30;
        spec.framerate_denominator = 1;
        cs.camera = SDL_OpenCamera(pick, &spec); // 정확히 맞는 형식이 없으면 SDL 이 가까운 것으로 변환한다
        if (!cs.camera) {
            SetStatus(std::string("카메라 열기 실패: ") + SDL_GetError());
            return false;
        }
        cs.lastFrameAt = now;
        CE_LOGI(Body, "카메라 열림: %s", SDL_GetCameraName(pick) ? SDL_GetCameraName(pick) : "?");
    }
    const SDL_CameraPermissionState perm = SDL_GetCameraPermissionState(cs.camera);
    if (perm == SDL_CAMERA_PERMISSION_STATE_PENDING) {
        cs.lastFrameAt = now; // 사용자가 고르는 동안은 멈춘 것으로 보지 않는다
        SetStatus("카메라 권한 대기");
        return false;
    }
    if (perm == SDL_CAMERA_PERMISSION_STATE_DENIED) {
        cs.CloseCamera(kCameraDeniedRetrySec); // SDL 권고대로 닫고, 설정에서 다시 허용하면 이어서 연다
        SetStatus("카메라 권한 거부");
        return false;
    }
    Uint64 ts = 0;
    SDL_Surface* frame = SDL_AcquireCameraFrame(cs.camera, &ts);
    if (!frame) {
        if (now - cs.lastFrameAt > kCameraStallSec) { // 뽑힘·앱 백그라운드 등으로 영상이 끊김
            cs.CloseCamera(0.0);
            SetStatus("카메라 신호 없음 (다시 여는 중)");
        }
        return false;
    }
    cs.lastFrameAt = now;
    // RGBA32 로 변환 (YUV·BGRA 등)
    if (!cs.rgba || cs.rgba->w != frame->w || cs.rgba->h != frame->h) {
        if (cs.rgba) SDL_DestroySurface(cs.rgba);
        cs.rgba = SDL_CreateSurface(frame->w, frame->h, SDL_PIXELFORMAT_RGBA32);
    }
    const bool converted = cs.rgba && SDL_ConvertPixelsAndColorspace(
        frame->w, frame->h, frame->format, SDL_GetSurfaceColorspace(frame), SDL_GetSurfaceProperties(frame), frame->pixels, frame->pitch,
        SDL_PIXELFORMAT_RGBA32, SDL_COLORSPACE_SRGB, 0, cs.rgba->pixels, cs.rgba->pitch);
    // 모바일: 기기 방향과 카메라 방향이 다르면 시계 방향 회전 각도가 붙는다 (90 단위만)
    const float rot = SDL_GetFloatProperty(SDL_GetSurfaceProperties(frame), SDL_PROP_SURFACE_ROTATION_FLOAT, 0.0f);
    SDL_ReleaseCameraFrame(cs.camera, frame);
    if (!converted) return false;
    const int sw = cs.rgba->w, sh = cs.rgba->h;
    const int quarter = ((static_cast<int>(std::lround(rot / 90.0f)) % 4) + 4) % 4;
    const int dw = (quarter % 2) ? sh : sw, dh = (quarter % 2) ? sw : sh;
    m_frame.resize(static_cast<size_t>(dw) * static_cast<size_t>(dh) * 4);
    const auto* src = static_cast<const uint8_t*>(cs.rgba->pixels);
    const size_t pitch = static_cast<size_t>(cs.rgba->pitch);
    if (quarter == 0) { // 회전 없음: 행 복사
        for (int y = 0; y < sh; ++y) std::memcpy(m_frame.data() + static_cast<size_t>(y) * static_cast<size_t>(sw) * 4, src + static_cast<size_t>(y) * pitch, static_cast<size_t>(sw) * 4);
    } else {
        auto* dst = reinterpret_cast<uint32_t*>(m_frame.data());
        const size_t udw = static_cast<size_t>(dw);
        for (int y = 0; y < sh; ++y) {
            const auto* row = reinterpret_cast<const uint32_t*>(src + static_cast<size_t>(y) * pitch);
            if (quarter == 1) { // 시계 90: (x, y) → (sh-1-y, x)
                const size_t dx = static_cast<size_t>(sh - 1 - y);
                for (int x = 0; x < sw; ++x) dst[static_cast<size_t>(x) * udw + dx] = row[x];
            } else if (quarter == 2) { // 180
                uint32_t* drow = dst + static_cast<size_t>(sh - 1 - y) * udw;
                for (int x = 0; x < sw; ++x) drow[sw - 1 - x] = row[x];
            } else { // 시계 270: (x, y) → (y, sw-1-x)
                const size_t dx = static_cast<size_t>(y);
                for (int x = 0; x < sw; ++x) dst[static_cast<size_t>(sw - 1 - x) * udw + dx] = row[x];
            }
        }
    }
    m_frameW = dw;
    m_frameH = dh;
    SetStatus("추적 중 (카메라)");
    return true;
}

bool BodyTracker::PollVideoPlayer()
{
    const VideoPlayer* vp = Owner() ? Owner()->GetComponent<VideoPlayer>() : nullptr;
    if (!vp) {
        SetStatus("같은 오브젝트에 VideoPlayer 가 없습니다");
        return false;
    }
    const std::shared_ptr<TextureAsset>& f = vp->Frame();
    if (!f || f->width == 0 || f->height == 0) return false;
    if (f.get() == m_videoTexture && f->revision == m_videoRevision) return false; // 새 프레임 없음
    const size_t bytes = static_cast<size_t>(f->width) * f->height * 4;
    if (f->pixels.size() < bytes) return false;
    m_videoTexture = f.get();
    m_videoRevision = f->revision;
    m_frame.assign(f->pixels.begin(), f->pixels.begin() + static_cast<std::ptrdiff_t>(bytes));
    m_frameW = static_cast<int>(f->width);
    m_frameH = static_cast<int>(f->height);
    SetStatus("추적 중 (동영상)");
    return true;
}

void BodyTracker::SubmitFrame(const uint8_t* rgba, int w, int h)
{
    if (!rgba || w <= 0 || h <= 0) return;
    m_frame.assign(rgba, rgba + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    m_frameW = w;
    m_frameH = h;
    m_frameDirty = true;
    if (m_running) Submit(NowSec());
}

void BodyTracker::Submit(double frameTime)
{
    if (!m_worker || m_frame.empty()) return;
    m_spare.assign(m_frame.begin(), m_frame.end()); // 용량이 같으면 할당 없이 복사만
    {
        std::lock_guard<std::mutex> lock(m_worker->mu);
        if (m_worker->load != Worker::LoadState::Ok) return;
        m_worker->in.swap(m_spare); // 작업 스레드가 다 쓴 버퍼가 돌아온다 (다음 프레임에 재사용)
        m_worker->inW = m_frameW;
        m_worker->inH = m_frameH;
        m_worker->inFrame = ++m_submitted;
        m_worker->inTime = frameTime;
        m_worker->minScore = minScore;
        m_worker->hasIn = true;
    }
    m_worker->cv.notify_one();
    m_lastSubmit = NowSec();
}

// 찾음·놓침은 원래 판정이 유지 시간 동안 이어질 때만 바꾼다 (경계에서 프레임마다 이벤트가 깜빡이지 않게)
void BodyTracker::UpdateDetected(bool raw, double now)
{
    if (raw == m_pose.detected) {
        m_detectChangeSince = -1.0;
        return;
    }
    if (m_detectChangeSince < 0.0) m_detectChangeSince = now;
    const double hold = static_cast<double>(std::max(0.0f, raw ? detectHoldSec : lostHoldSec));
    if (now - m_detectChangeSince < hold) return;
    m_detectChangeSince = -1.0;
    m_pose.detected = raw;
    m_poseDirty = true;
    if (!raw) m_smoother.Reset();
    if (GetWorld()) {
        const std::string& ev = raw ? detectedEvent : lostEvent;
        if (!ev.empty()) GetWorld()->Events().Emit(ev, Owner(), nullptr, m_pose.score);
    }
}

void BodyTracker::TakeResult()
{
    if (!m_worker) return;
    BodyPose p;
    bool have = false, failed = false;
    std::string err;
    {
        std::lock_guard<std::mutex> lock(m_worker->mu);
        if (m_worker->load == Worker::LoadState::Failed) {
            failed = true;
            err = m_worker->error;
        } else {
            if (m_worker->hasOut) {
                p = m_worker->out;
                m_worker->hasOut = false;
                have = true;
            }
            if (m_worker->newError) {
                err = m_worker->error;
                m_worker->newError = false;
            }
        }
    }
    if (failed) { // 잠금을 푼 뒤에 정리 (~Worker 가 끝난 스레드를 join)
        m_worker.reset();
        m_running = false;
        m_gaveUp = true;
        SetStatus("모델 불러오기 실패: " + err);
        return;
    }
    if (!err.empty()) SetStatus("추론 오류: " + err);
    const double now = NowSec();
    if (m_lastResultTime >= 0.0 && now - m_lastResultTime > 2.0) m_trackFps = 0.0; // 결과가 끊기면 0 으로
    if (!have) return;
    if (mirror)
        for (BodyKeypoint& k : p.joints) k.x = 1.0f - k.x;
    m_inferMs = m_results ? m_inferMs * 0.9 + p.inferMs * 0.1 : p.inferMs;
    ++m_results;
    m_lastResultTime = now;
    if (m_fpsWindowStart < 0.0) m_fpsWindowStart = now;
    ++m_fpsWindowCount;
    if (now - m_fpsWindowStart >= 1.0) {
        m_trackFps = static_cast<double>(m_fpsWindowCount) / (now - m_fpsWindowStart);
        m_fpsWindowStart = now;
        m_fpsWindowCount = 0;
    }
    const bool raw = p.detected;
    if (!raw) {
        // 놓침 유지 시간 동안은 마지막 자세를 그대로 둔다 (잠깐 가려진 경우)
        UpdateDetected(false, now);
        return;
    }
    if (smoothing) {
        m_smoother.minCutoff = std::max(0.01f, smoothMinCutoff);
        m_smoother.beta = std::max(0.0f, smoothBeta);
        if (p.switched || !m_pose.detected) m_smoother.Reset(); // 다른 사람·다시 찾음: 이전 위치에서 미끄러지지 않게
        m_smoother.Apply(p, p.timeSec > 0.0 ? p.timeSec : now, minScore);
    }
    const bool stable = m_pose.detected;
    m_pose = p;
    m_pose.detected = stable; // 바뀌는지는 유지 시간으로 판정
    m_poseDirty = true;
    UpdateDetected(true, now);
}

void BodyTracker::UpdatePreview()
{
    if (!showPreview || m_frame.empty() || (!m_frameDirty && !m_poseDirty)) return;
    if (!Owner() || !Owner()->GetComponent<UIImage>()) return; // 그릴 곳이 없으면 복사하지 않는다
    if (!m_preview) {
        m_preview = std::make_shared<TextureAsset>();
        m_preview->name = "BodyTrackerPreview";
        m_preview->srgb = true;
        m_preview->generateMips = false;
        m_preview->dynamic = true;
    }
    TextureAsset& t = *m_preview;
    const size_t bytes = static_cast<size_t>(m_frameW) * static_cast<size_t>(m_frameH) * 4;
    t.pixels.resize(bytes);
    if (mirror) {
        const auto* src = reinterpret_cast<const uint32_t*>(m_frame.data());
        auto* dst = reinterpret_cast<uint32_t*>(t.pixels.data());
        for (int y = 0; y < m_frameH; ++y) {
            const uint32_t* s = src + static_cast<size_t>(y) * static_cast<size_t>(m_frameW);
            uint32_t* d = dst + static_cast<size_t>(y) * static_cast<size_t>(m_frameW);
            for (int x = 0; x < m_frameW; ++x) d[x] = s[m_frameW - 1 - x];
        }
    } else {
        std::memcpy(t.pixels.data(), m_frame.data(), bytes);
    }
    if (drawSkeleton && m_pose.detected) BodyTracking::DrawSkeleton(t.pixels.data(), m_frameW, m_frameH, m_pose, minScore);
    t.width = static_cast<uint32_t>(m_frameW);
    t.height = static_cast<uint32_t>(m_frameH);
    ++t.revision;
    m_frameDirty = m_poseDirty = false;
}

void BodyTracker::Tick(float /*dt*/)
{
    if (!m_running) {
        // 처음에 꺼져 있다가 켜진 경우 (BeginPlay 를 받지 못함). 런타임·모델이 없어 멈춘 것은 다시 시도하지 않는다
        if (!m_gaveUp && GetWorld() && GetWorld()->IsPlaying()) Start();
        if (!m_running) {
            UpdatePreview();
            return;
        }
    }
    ApplySettingChanges();
    TakeResult();
    if (!m_running) return;
    bool loaded = false;
    {
        std::lock_guard<std::mutex> lock(m_worker->mu);
        loaded = m_worker->load == Worker::LoadState::Ok;
    }
    if (!loaded) return;
    bool fresh = false;
    double frameTime = NowSec();
    switch (source) {
    case BodyTrackingSource::Camera: fresh = PollCamera(); break;
    case BodyTrackingSource::VideoPlayer:
        fresh = PollVideoPlayer();
        if (!fresh && m_status == "모델 불러오는 중") SetStatus("동영상 프레임 대기");
        break;
    case BodyTrackingSource::Manual:
        if (m_status == "모델 불러오는 중") SetStatus("프레임 대기 (SubmitFrame)");
        break;
    }
    if (fresh) {
        m_frameDirty = true;
        if (maxFps <= 0.0f || m_lastSubmit < 0.0 || frameTime - m_lastSubmit >= 1.0 / static_cast<double>(maxFps) - 0.002) Submit(frameTime);
    }
    UpdatePreview();
}

// ─────────────────────────────────────────────────────────────────────────────
// 콘솔 (개발 빌드) — MCP console_exec 로 재현 가능한 시험
// ─────────────────────────────────────────────────────────────────────────────

namespace {

bool LoadRgbaPng(const std::string& path, std::vector<uint8_t>& rgba, int& w, int& h, std::string& err)
{
    SDL_Surface* s = SDL_LoadPNG(path.c_str());
    if (!s) {
        err = std::string("PNG 읽기 실패: ") + SDL_GetError();
        return false;
    }
    SDL_Surface* c = SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(s);
    if (!c) {
        err = std::string("RGBA 변환 실패: ") + SDL_GetError();
        return false;
    }
    w = c->w;
    h = c->h;
    rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    for (int y = 0; y < h; ++y)
        std::memcpy(rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4, static_cast<const uint8_t*>(c->pixels) + static_cast<size_t>(y) * static_cast<size_t>(c->pitch),
                    static_cast<size_t>(w) * 4);
    SDL_DestroySurface(c);
    return true;
}

void PrintPose(Console::Output& out, const BodyPose& p, float minScore)
{
    out.Print("찾음 %s · 몸 점수 %.3f · 영상 %dx%d · 추론 %.1fms", p.detected ? "예" : "아니오", static_cast<double>(p.score), p.imageWidth, p.imageHeight, p.inferMs);
    for (int i = 0; i < kBodyJointCount; ++i) {
        const BodyKeypoint& k = p.joints[static_cast<size_t>(i)];
        out.Print("  %-15s x=%.4f y=%.4f 점수=%.3f%s", BodyTracking::JointName(static_cast<BodyJoint>(i)), static_cast<double>(k.x), static_cast<double>(k.y),
                   static_cast<double>(k.score), k.score >= minScore ? "" : " (기준 미만)");
    }
}

} // namespace

CE_CONSOLE_COMMAND("body.image", "<in:string> [out:string] [model:string] [passes:int]",
                   "PNG 한 장에서 몸 골격을 찾아 관절 좌표를 출력한다. out 을 주면 골격을 그린 PNG 저장. passes = 같은 장을 영역을 좁히며 반복 (기본 2)")
{
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    std::string err;
    if (!LoadRgbaPng(args.Str("in"), rgba, w, h, err)) {
        out.Error("%s", err.c_str());
        return;
    }
    BodyTracking::Estimator est;
    const std::string model = args.Str("model", BodyTracking::DefaultModelPath());
    if (!est.Load(model, &err)) {
        out.Error("%s", err.c_str());
        return;
    }
    constexpr float kMin = 0.3f;
    BodyPose pose;
    const int passes = std::clamp(args.Int("passes", 2), 1, 8);
    for (int i = 0; i < passes; ++i)
        if (!est.Estimate(rgba.data(), w, h, pose, true, kMin, &err)) {
            out.Error("%s", err.c_str());
            return;
        }
    PrintPose(out, pose, kMin);
    const std::string outPath = args.Str("out");
    if (!outPath.empty()) {
        if (pose.detected) BodyTracking::DrawSkeleton(rgba.data(), w, h, pose, kMin);
        SDL_Surface* s = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, rgba.data(), w * 4);
        const bool ok = s && SDL_SavePNG(s, outPath.c_str());
        if (s) SDL_DestroySurface(s);
        if (ok) out.Print("저장: %s", outPath.c_str());
        else out.Error("PNG 저장 실패: %s", SDL_GetError());
    }
}

CE_CONSOLE_COMMAND("body.status", "[joints:bool]", "실행 중인 몸 추적기 상태 (joints=true 면 관절 좌표까지)")
{
    std::string why;
    out.Print("추론 런타임: %s", BodyTracking::RuntimeAvailable(&why) ? "사용 가능" : why.c_str());
    int shown = 0;
    for (const BodyTracker* t : BodyTracker::Instances()) {
        if (!t->Owner()) continue; // 리플렉션 기본 객체
        ++shown;
        const World* w = t->GetWorld();
        out.Print("[%s] 월드 %s · 상태 %s · 결과 %llu개 · %.1f회/초 · 평균 추론 %.1fms · 찾음 %s (%.3f)", t->Owner() ? t->Owner()->name.c_str() : "?",
                   w ? w->name.c_str() : "-", t->Status().c_str(), static_cast<unsigned long long>(t->Results()), t->TrackFps(), t->InferMs(),
                   t->IsDetected() ? "예" : "아니오", static_cast<double>(t->Pose().score));
        if (args.Bool("joints", false)) PrintPose(out, t->Pose(), t->minScore);
    }
    if (!shown) out.Print("몸 추적기 없음");
}

} // namespace ce
