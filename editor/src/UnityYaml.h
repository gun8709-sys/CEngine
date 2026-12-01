#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// Unity 직렬화 YAML(.unity/.prefab/.mat/.meta) 읽기 전용 파서.
// Unity 가 쓰는 부분 집합만 다룬다: 문서 머리(--- !u!<클래스> &<fileID> [stripped]), 블록 매핑·시퀀스
// (키와 같은 들여쓰기의 "- " 시퀀스 포함), 흐름 매핑·시퀀스({a: 1}, [..]), 따옴표 문자열(\uXXXX 포함), 여러 줄 평문.
namespace ce::editor::unity {

struct YNode
{
    enum class Kind { Null, Scalar, Map, Seq };
    Kind kind = Kind::Null;
    std::string scalar;
    std::vector<std::pair<std::string, YNode>> map;
    std::vector<YNode> seq;

    bool IsNull() const { return kind == Kind::Null; }
    // 없으면 빈 노드 (연쇄 호출이 안전하도록)
    const YNode& operator[](const std::string& key) const;
    const YNode& operator[](size_t i) const;
    size_t Size() const { return kind == Kind::Map ? map.size() : kind == Kind::Seq ? seq.size() : 0; }
    const std::string& Str() const { return scalar; }
    double Num(double def = 0.0) const;
    int64_t Int(int64_t def = 0) const;
    // {fileID: n, guid: g} 참조
    int64_t FileId() const { return (*this)["fileID"].Int(); }
    const std::string& Guid() const { return (*this)["guid"].scalar; }
};

struct YDoc
{
    int         classId = 0;
    int64_t     fileId = 0;
    bool        stripped = false;
    std::string typeName; // 최상위 키 (GameObject, Transform, Material ...)
    YNode       body;     // 최상위 키 아래 매핑
};

// 텍스트 전체 → 문서 목록. 문서 머리가 없는 파일(.meta)은 문서 하나(classId 0)로
std::vector<YDoc> Parse(const std::string& text);
bool ParseFile(const std::string& path, std::vector<YDoc>& out);

} // namespace ce::editor::unity
