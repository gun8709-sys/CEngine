#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace ce {

// 글꼴 + 글리프 아틀라스 (stb_truetype). 필요한 글자를 그 픽셀 크기로 그때그때 래스터화해 2048² R8 아틀라스에 넣는다.
// 한글처럼 글자 수가 많아도 화면에 나온 글자만 들어간다. 아틀라스가 차면 비우고 다시 채운다.
class Font
{
public:
    static constexpr int kAtlasSize = 2048;

    struct Glyph
    {
        float u0, v0, u1, v1;   // 아틀라스 UV
        float x0, y0, x1, y1;   // 기준선·펜 위치 기준 사각형 (픽셀, y 아래 +)
        float advance;          // 다음 글자까지 (픽셀)
    };

    Font();
    ~Font();
    Font(const Font&) = delete;
    Font& operator=(const Font&) = delete;

    bool Load(const std::string& path);    // TTF·OTF
    bool LoadDefault();                    // <실행 파일>/fonts/NotoSansKR-Regular.otf (Android 는 APK assets/fonts)
    bool IsLoaded() const { return !m_data.empty(); }

    const Glyph* GetGlyph(uint32_t codepoint, int pixelSize);
    float Ascent(int pixelSize) const;
    float LineHeight(int pixelSize) const; // 줄 간격 1.0 기준
    float Kerning(uint32_t a, uint32_t b, int pixelSize) const;

    // 아틀라스 픽셀 (R8). 바뀐 행 범위 [dirtyY0, dirtyY1) — 렌더러가 업로드 후 ClearDirty
    const uint8_t* Pixels() const { return m_atlas.data(); }
    bool DirtyRows(int& y0, int& y1) const { y0 = m_dirtyY0; y1 = m_dirtyY1; return m_dirtyY1 > m_dirtyY0; }
    void ClearDirty() { m_dirtyY0 = kAtlasSize; m_dirtyY1 = 0; }
    uint32_t Generation() const { return m_generation; } // 아틀라스를 비울 때마다 증가

private:
    void ResetAtlas();
    struct Impl;
    Impl* m_impl = nullptr;
    std::vector<uint8_t> m_data;
    std::vector<uint8_t> m_atlas;
    std::unordered_map<uint64_t, Glyph> m_glyphs; // (pixelSize << 32) | codepoint
    int m_shelfX = 0, m_shelfY = 0, m_shelfH = 0;
    int m_dirtyY0 = kAtlasSize, m_dirtyY1 = 0;
    uint32_t m_generation = 0;
};

// UTF-8 → 코드포인트 (잘못된 바이트는 U+FFFD)
uint32_t DecodeUtf8(const char*& p, const char* end);

// 글자 배치 결과 (픽셀, 영역 왼쪽 위 기준)
struct TextQuad { float x0, y0, x1, y1, u0, v0, u1, v1; };
// text 를 maxWidth(픽셀, wrap=true 일 때) 안에서 줄바꿈해 배치. alignH 0/1/2 = 왼/가운데/오른, alignV 0/1/2 = 위/가운데/아래.
// boxW·boxH = 정렬 기준 영역 크기. 반환: 전체 글자 묶음 크기 (outW, outH)
// 주의: 배치 중 아틀라스가 비워지면 이 호출의 결과는 다시 배치하지만, 같은 프레임에 앞서 다른 글자로 만든 사각형의 UV 는
// 무효가 된다. 여러 글자 묶음을 배치하는 쪽은 시작 전후 font.Generation() 을 비교해 바뀌었으면 전체를 다시 배치해야 한다.
void LayoutText(Font& font, const std::string& text, int pixelSize, float lineSpacing, bool wrap, float boxW, float boxH, int alignH,
                int alignV, std::vector<TextQuad>& out, float* outW = nullptr, float* outH = nullptr);

} // namespace ce
