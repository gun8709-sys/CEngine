#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "ce/Math.h"

// 2D 다각형 도구 (충돌체·스프라이트 외곽용). 모두 순수 함수라 물리·렌더와 무관하게 시험할 수 있다.

namespace ce::geom2d {

// 부호 있는 넓이 (반시계 = 양수)
float SignedArea(const std::vector<Vec2>& poly);
// 겹치는 점·일직선 위 점 제거 후 반시계로 맞춘다. 3점 미만이 되면 false
bool  Normalize(std::vector<Vec2>& poly, float eps = 1e-5f);
// 이웃하지 않는 변끼리 교차·접촉이 없으면 true (n² 검사)
bool  IsSimple(const std::vector<Vec2>& poly);
bool  IsConvex(const std::vector<Vec2>& poly, float eps = 1e-6f); // 반시계 가정
// 볼록 껍질 (반시계, Andrew 단조 사슬)
std::vector<Vec2> ConvexHull(std::vector<Vec2> pts);

// 단순 다각형(오목 가능, 반시계)을 꼭짓점 maxVerts 개 이하 볼록 조각으로 나눈다.
// 귀 자르기 삼각분할 → Hertel-Mehlhorn 병합 (조각 수 ≤ 최적의 4배, 보통 거의 최적). 실패하면 false
bool  DecomposeConvex(const std::vector<Vec2>& poly, std::vector<std::vector<Vec2>>& out, int maxVerts = 8);

// 닫힌 다각형 Douglas-Peucker 단순화 (tolerance = 허용 거리)
std::vector<Vec2> SimplifyClosed(const std::vector<Vec2>& poly, float tolerance);

// RGBA 이미지 영역 [x0,x1)x[y0,y1) 에서 알파 > threshold 인 가장 큰 덩어리의 바깥 외곽선.
// 결과는 픽셀 모서리 좌표 (이미지 기준, y 아래로), 계단 그대로. 구멍은 무시. 없으면 빈 벡터
std::vector<Vec2> TraceAlphaOutline(const uint8_t* rgba, int width, int height, int x0, int y0, int x1, int y1,
                                    int threshold = 8);

// "x y; x y; ..." ↔ 점 목록 (쉼표·세미콜론·줄바꿈 구분 모두 허용). 형식이 틀리면 false
bool        ParsePoints(const std::string& text, std::vector<Vec2>& out);
std::string FormatPoints(const std::vector<Vec2>& pts);

} // namespace ce::geom2d
