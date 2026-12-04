// 엔진 유체(ce/Fluid)·3D 강체(ce/Physics3D) 헤드리스 시험 실행기. 연동 시험은 여기, 각 모듈 시험은 FluidTest.cpp·Physics3DTest.cpp
#include "TestUtil.h"

void CouplingTests() {}

int main()
{
    FluidTests();
    Physics3DTests();
    CouplingTests();
    std::printf("\n결과: 통과 %d, 실패 %d\n", simtest::g_pass, simtest::g_fail);
    return simtest::g_fail ? 1 : 0;
}
