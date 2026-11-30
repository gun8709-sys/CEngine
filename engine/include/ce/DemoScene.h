#pragma once

namespace ce {

class World;

// 기본 데모 씬: 바닥, 방향광, 1인칭 플레이어(+카메라 자식), 상자들, 회전하는 계층 예시.
// 에디터 "새 씬(데모)" 와 씬 파일 없이 실행한 게임이 같은 내용을 쓴다.
void BuildDemoWorld(World& world);

// PIP 기본 씬: 바닥·격자 없이 회전하는 녹색 큐브 하나
void BuildPipDemoWorld(World& world);

} // namespace ce
