#pragma once
// 유체·강체 시험 공용 (창·GPU 없음). 시험 함수는 g_pass/g_fail 을 센다
#include <cstdio>
#include <string>

namespace simtest {
inline int g_pass = 0, g_fail = 0;
inline void Check(bool ok, const char* what, const std::string& detail = {})
{
    (ok ? g_pass : g_fail)++;
    std::printf("[%s] %s%s%s\n", ok ? "통과" : "실패", what, detail.empty() ? "" : " — ", detail.c_str());
}
inline std::string F(const char* f, double a = 0, double b = 0, double c = 0, double d = 0)
{
    char buf[256];
    std::snprintf(buf, sizeof(buf), f, a, b, c, d);
    return buf;
}
} // namespace simtest

void FluidTests();     // FluidTest.cpp
void Physics3DTests(); // Physics3DTest.cpp
void CouplingTests();  // FluidPhysicsMain.cpp (유체 + 강체 연동)
