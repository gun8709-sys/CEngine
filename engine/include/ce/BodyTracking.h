#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "ce/GameObject.h"
#include "ce/Math.h"

// ─────────────────────────────────────────────────────────────────────────────
// 몸 추적 (docs/BODY_TRACKING.md) — 카메라 영상에서 사람 골격(관절 위치)을 찾는다 (키넥트식 동작 인식)
//   추론: ONNX Runtime (MIT) C API 를 실행 시 불러온다 (Windows onnxruntime.dll, Android libonnxruntime.so, iOS 정적 링크)
//   모델: MoveNet SinglePose Lightning (Google, Apache-2.0) — 17 관절 + 목·골반(어깨·엉덩이 가운데)
//   입력: 카메라 (SDL3 카메라 — Windows Media Foundation, Android Camera2, iOS AVFoundation),
//         같은 오브젝트의 VideoPlayer 프레임 (시험·녹화 재생), 코드에서 넣는 프레임 (SubmitFrame)
// 좌표는 영상 기준 정규화 (0..1, 왼쪽 위가 원점). mirror 이면 x 를 뒤집어 화면(거울) 기준으로 준다
// ─────────────────────────────────────────────────────────────────────────────

namespace ce {

class TextureAsset;

enum class BodyJoint : int
{
    Nose = 0, LeftEye, RightEye, LeftEar, RightEar,
    LeftShoulder, RightShoulder, LeftElbow, RightElbow, LeftWrist, RightWrist,
    LeftHip, RightHip, LeftKnee, RightKnee, LeftAnkle, RightAnkle,
    Neck,   // 두 어깨 가운데 (계산 값)
    Pelvis, // 두 엉덩이 가운데 (계산 값)
    Count
};
constexpr int kBodyJointCount = static_cast<int>(BodyJoint::Count);

struct BodyKeypoint
{
    float x = 0.0f, y = 0.0f; // 영상 기준 정규화 좌표 (0..1, 왼쪽 위 원점, y 아래 방향)
    float score = 0.0f;       // 신뢰도 0..1
};

struct BodyPose
{
    std::array<BodyKeypoint, kBodyJointCount> joints{};
    float    score = 0.0f;     // 몸 전체 신뢰도 (관절 평균)
    bool     detected = false; // 사람을 찾았다 (score·보이는 관절 수 기준)
    int      imageWidth = 0, imageHeight = 0;
    uint64_t frame = 0;        // 추론한 입력 프레임 번호
    double   inferMs = 0.0;    // 전처리 + 추론 시간
    double   timeSec = 0.0;    // 입력 프레임을 받은 시각 (초, SDL_GetTicksNS 기준) — 떨림 필터의 시간 간격
    bool     switched = false; // 다른 사람으로 바꿔 잡았다 (여러 사람 중 더 크게 보이는 쪽)

    const BodyKeypoint& operator[](BodyJoint j) const { return joints[static_cast<size_t>(j)]; }
    BodyKeypoint&       operator[](BodyJoint j) { return joints[static_cast<size_t>(j)]; }
};

namespace BodyTracking {

const char* JointName(BodyJoint j);          // "left_wrist" 등 (MoveNet 이름 + neck·pelvis)
const char* JointDisplayName(BodyJoint j);   // "왼 손목" 등
// 골격 선 (관절 쌍)
const std::vector<std::pair<BodyJoint, BodyJoint>>& Bones();

// 추론 런타임을 쓸 수 있는가 (빌드에 포함 + 라이브러리 로드 성공). 아니면 why 에 이유
bool RuntimeAvailable(std::string* why = nullptr);
// 이 빌드에 몸 추적이 들어 있는가 (CE_BODY_TRACKING=ON 으로 컴파일). 런타임 라이브러리 유무와는 별개
bool CompiledIn();
// 엔진 기본 모델 경로 (실행 파일 옆 models/, Android 는 APK 애셋. 묶음 파일이면 Vfs 로 읽힌다)
std::string DefaultModelPath();

// 한 장씩 추론하는 추정기. 스레드 하나에서만 쓴다 (BodyTracker 는 작업 스레드에서 쓴다)
class Estimator
{
public:
    Estimator();
    ~Estimator();
    Estimator(const Estimator&) = delete;
    Estimator& operator=(const Estimator&) = delete;

    // ONNX 모델 (MoveNet SinglePose 형식: 입력 [1,S,S,3] RGB, 출력 [1,1,17,3] y·x·점수)
    bool Load(const std::string& modelPath, std::string* error = nullptr);
    bool IsLoaded() const;
    int  InputSize() const; // S (Lightning 192, Thunder 256)
    // rgba (w*h*4) 한 장. tracking = 앞 결과로 잘라낼 영역을 좁힌다 (연속 프레임). minScore = 관절 신뢰도 기준
    bool Estimate(const uint8_t* rgba, int w, int h, BodyPose& out, bool tracking, float minScore, std::string* error = nullptr);
    void ResetTracking(); // 다음 Estimate 는 전체 영상부터

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

// rgba 위에 골격을 그린다 (미리보기·시험 이미지). 신뢰도 minScore 미만 관절은 생략
void DrawSkeleton(uint8_t* rgba, int w, int h, const BodyPose& pose, float minScore);

// 관절 떨림 줄이기 (1€ 필터: 느릴 때 강하게, 빠를 때 약하게)
class PoseSmoother
{
public:
    float minCutoff = 1.5f; // Hz — 낮을수록 정지 시 떨림이 적고 늦다
    float beta = 0.5f;      // 속도에 따른 반응 — 높을수록 빠른 동작을 덜 늦춘다
    void  Reset();
    void  Apply(BodyPose& pose, double timeSec, float minScore);

private:
    struct Axis { float value = 0, deriv = 0; bool init = false; };
    std::array<Axis, kBodyJointCount * 2> m_axes{};
    double m_lastTime = -1.0;
};

} // namespace BodyTracking

enum class BodyTrackingSource : int
{
    Camera = 0,      // 기기 카메라 (SDL3 카메라, 권한 요청 포함)
    VideoPlayer = 1, // 같은 오브젝트 VideoPlayer 의 프레임 (녹화 영상으로 시험)
    Manual = 2,      // 코드에서 SubmitFrame 으로 넣는다
};

// 몸 추적기 (키넥트식). 같은 오브젝트에 UIImage 가 있으면 영상 + 골격 미리보기를 그린다.
// 추론은 작업 스레드에서 — 게임 프레임을 막지 않고, 새 결과가 오면 Pose() 가 바뀐다.
// 이벤트: 사람을 찾으면 detectedEvent, 놓치면 lostEvent (EventResponse 로 코드 없이 연결)
class BodyTracker : public Component
{
    CE_CLASS(BodyTracker, Component)
public:
    BodyTrackingSource source = BodyTrackingSource::Camera;
    bool        frontCamera = true;   // 전면(셀카) 카메라 우선
    int         cameraWidth = 640;    // 요청 해상도 (기기가 가까운 값을 고른다)
    int         cameraHeight = 480;
    std::string modelPath;            // 비우면 엔진 기본 (MoveNet Lightning)
    float       minScore = 0.3f;      // 관절 신뢰도 기준
    float       maxFps = 30.0f;       // 추론 상한 (0 = 제한 없음)
    bool        mirror = true;        // 좌우 반전 (전면 카메라를 거울처럼)
    bool        smoothing = true;     // 1€ 필터
    float       smoothMinCutoff = 1.5f;
    float       smoothBeta = 0.5f;
    bool        showPreview = true;   // 같은 오브젝트 UIImage 에 영상 + 골격
    bool        drawSkeleton = true;
    std::string detectedEvent = "body_detected";
    std::string lostEvent = "body_lost";
    float       detectHoldSec = 0.1f; // 찾음으로 바꾸기 전 유지 시간 (경계에서 이벤트가 깜빡이지 않게)
    float       lostHoldSec = 0.4f;   // 놓침으로 바꾸기 전 유지 시간 (그동안 마지막 자세 유지)

    // 최신 결과 (smoothing 적용, mirror 반영)
    const BodyPose& Pose() const { return m_pose; }
    bool  IsDetected() const { return m_pose.detected; }
    // 관절 위치 (정규화) — 신뢰도가 minScore 미만이면 false
    bool  JointPosition(BodyJoint j, Vec2& out) const;
    const std::string& Status() const { return m_status; } // "추적 중", "카메라 권한 대기" 등
    double InferMs() const { return m_inferMs; }          // 최근 평균 추론 시간
    double TrackFps() const { return m_trackFps; }        // 초당 추론 결과 수
    uint64_t Results() const { return m_results; }

    // Manual: rgba (w*h*4) 한 프레임을 넣는다 (복사). 추론이 밀려 있으면 이전 대기 프레임을 바꾼다
    void SubmitFrame(const uint8_t* rgba, int w, int h);

    // 렌더러용 미리보기 (없으면 nullptr)
    const std::shared_ptr<TextureAsset>& Preview() const { return m_preview; }
    bool HasPreview() const;

    // 살아 있는 추적기 (콘솔 body.status·MCP)
    static const std::vector<BodyTracker*>& Instances();

    void BeginPlay() override;
    void Tick(float dt) override;
    void EndPlay() override;
    BodyTracker();
    ~BodyTracker() override;

private:
    struct Worker;
    struct CameraState;
    void Start();
    void Stop(bool emitLost);
    void ApplySettingChanges(); // 플레이 중 Details 에서 바꾼 값 반영
    bool PollCamera();
    bool PollVideoPlayer();
    void Submit(double frameTime); // m_frame 을 작업 스레드로 (m_spare 재사용)
    void TakeResult();
    void UpdateDetected(bool raw, double now);
    void UpdatePreview();
    void SetStatus(const std::string& s);

    std::unique_ptr<Worker> m_worker;
    std::unique_ptr<CameraState> m_camera;
    BodyTracking::PoseSmoother m_smoother;
    BodyPose    m_pose;
    std::string m_status = "정지";
    std::vector<uint8_t> m_frame;     // 마지막 입력 프레임 (미리보기)
    std::vector<uint8_t> m_spare;     // 작업 스레드로 넘길 버퍼 (주고받으며 재사용 — 프레임마다 할당하지 않는다)
    int         m_frameW = 0, m_frameH = 0;
    bool        m_frameDirty = false, m_poseDirty = false;
    const TextureAsset* m_videoTexture = nullptr; // VideoPlayer 프레임 (바뀌면 revision 을 다시 본다)
    uint32_t    m_videoRevision = 0;
    uint64_t    m_submitted = 0;
    double      m_lastSubmit = -1.0;
    double      m_inferMs = 0.0, m_trackFps = 0.0;
    uint64_t    m_results = 0;
    double      m_fpsWindowStart = -1.0, m_lastResultTime = -1.0;
    uint64_t    m_fpsWindowCount = 0;
    double      m_detectChangeSince = -1.0; // 원래 판정이 지금 상태와 달라진 시각 (유지 시간 판정)
    bool        m_running = false;
    bool        m_gaveUp = false;           // 런타임·모델이 없어 멈춤 (같은 플레이 동안 다시 시도하지 않는다)
    // 마지막으로 적용한 설정 (플레이 중 변경 감지)
    BodyTrackingSource m_appliedSource = BodyTrackingSource::Camera;
    bool        m_appliedMirror = true, m_appliedSmoothing = true, m_appliedFront = true;
    int         m_appliedCamW = 0, m_appliedCamH = 0;
    std::string m_appliedModel;
    std::shared_ptr<TextureAsset> m_preview;
};

} // namespace ce
