#pragma once
#include <vector>

#include "ce/Math.h"

// 수면 잔물결 (높이장 파동 방정식). 입자 유체 위에 얹는 고해상도 잔물결 층 — 클릭 물방울 파문, 드래그 항적 파동.
// 수면 평면 좌표: 중심 원점, x ∈ [-sizeX/2, sizeX/2], z ∈ [-sizeZ/2, sizeZ/2]. 높이는 +가 위 (m).
// 벽(가장자리)에서 반사되고, damping 으로 잔잔해진다. 렌더·GPU 와 무관한 순수 로직 (Data() 를 텍스처로 올려 쓴다).
//
//   WaterRipple r; r.Init({ 4.5f, 1.5f });
//   r.AddDrop(x, z, 0.04f, 0.015f);           // 탭: 그 자리를 1.5 cm 눌러 동심원 파문
//   r.AddStroke(x0, z0, x1, z1, 0.03f, 0.01f); // 드래그: 한 프레임 이동 구간을 따라 누름 → 항적
//   r.Step(dt);  float h = r.Height(x, z);  Vec3 n = r.Normal(x, z);
namespace ce {

struct WaterRippleParams
{
    float sizeX = 1.0f, sizeZ = 1.0f;
    float cell = 0.01f;       // 격자 간격 m (작을수록 섬세, 칸 수는 면적/cell²)
    float waveSpeed = 0.6f;   // 파동 속력 m/s
    float damping = 0.8f;     // 초당 감쇠 (진폭 ~ e^(-damping·t))
    float maxHeight = 0.04f;  // 높이 상한 ±m (연타·과한 드래그에도 터지지 않게)
};

class WaterRipple
{
public:
    static constexpr float kPressHold = 0.04f; // 한 번 누른 칸이 눌린 채 있는 시간 s (탭 한 번 = 이만큼 눌렀다 뗌)
    void Init(const WaterRippleParams& p);
    void Reset(); // 잔잔하게

    // radius 안을 매끄러운 종 모양으로 |depth|(m, 아래로) 깊이까지 누른다. 누름은 칸마다 40 ms(kPressHold) 동안 유지된다 (프레임레이트와 무관) —
    // 손가락을 대고 있으면 매 프레임 다시 부른다 (가만히 누르고 있어도 에너지가 쌓이지 않고, 떼면 자연스럽게 되돌아온다)
    void AddDrop(float x, float z, float radius, float depth);
    // 선분을 따라 반지름 절반 간격으로 누른다 (드래그 한 프레임 이동분). 겹쳐도 depth 를 넘지 않는다
    void AddStroke(float x0, float z0, float x1, float z1, float radius, float depth);

    void Step(float dt); // 고정 하위 스텝(≤1/240 초, 안정 조건)으로 진행 — 프레임레이트와 무관. 0·음수·NaN 무시, 밀린 시간 0.1 초 넘는 부분은 버린다

    float Height(float x, float z) const; // 쌍선형 보간, 범위 밖은 가장자리 값
    Vec3  Normal(float x, float z) const; // 단위 법선 (+Y 쪽)

    int          ResX() const { return m_nx; }
    int          ResZ() const { return m_nz; }
    const float* Data() const { return m_h.data(); } // 행 우선: [z * ResX + x]
    float        Energy() const;                     // Σ(h² + (v/c)²) · cell² — 시험·개발 도구용
    const WaterRippleParams& Params() const { return m_p; }

private:
    void  Stamp(float x, float z, float radius, float depth);
    void  ApplyPress(float elapsed);
    float At(int i, int k) const { return m_h[static_cast<size_t>(k) * m_nx + i]; }

    WaterRippleParams  m_p;
    int                m_nx = 0, m_nz = 0;
    float              m_subDt = 1.0f / 240.0f, m_acc = 0;
    std::vector<float> m_h, m_v, m_lap, m_press, m_pressT; // m_press: 누르는 깊이 (+), m_pressT: 남은 누름 시간 s
    bool               m_pressed = false;
};

} // namespace ce
