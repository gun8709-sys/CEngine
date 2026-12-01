#include "ce/Font.h"
#include "ce/Log.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstring>

#if defined(_MSC_VER)
#pragma warning(push, 0)
#pragma warning(disable : 4505)
#endif
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace ce {

struct Font::Impl
{
    stbtt_fontinfo info{};
    int ascent = 0, descent = 0, lineGap = 0;
    bool hasKern = false;
};

Font::Font() : m_impl(new Impl()) { ResetAtlas(); }
Font::~Font() { delete m_impl; }

bool Font::Load(const std::string& path)
{
    size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (!data) {
        CE_LOG_ERROR("글꼴 읽기 실패 %s: %s", path.c_str(), SDL_GetError());
        return false;
    }
    m_data.assign(static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + size);
    SDL_free(data);
    const int offset = stbtt_GetFontOffsetForIndex(m_data.data(), 0);
    if (offset < 0 || !stbtt_InitFont(&m_impl->info, m_data.data(), offset)) {
        CE_LOG_ERROR("글꼴 형식 오류: %s", path.c_str());
        m_data.clear();
        return false;
    }
    stbtt_GetFontVMetrics(&m_impl->info, &m_impl->ascent, &m_impl->descent, &m_impl->lineGap);
    m_impl->hasKern = m_impl->info.kern != 0 || m_impl->info.gpos != 0; // OTF 는 커닝이 GPOS 에 있다
    m_glyphs.clear();
    ResetAtlas();
    return true;
}

bool Font::LoadDefault()
{
#if defined(__ANDROID__)
    return Load("fonts/NotoSansKR-Regular.otf"); // SDL 이 상대 경로를 APK 애셋으로 연다
#else
    const char* base = SDL_GetBasePath();
    return Load(std::string(base ? base : "") + "fonts/NotoSansKR-Regular.otf");
#endif
}

void Font::ResetAtlas()
{
    m_atlas.assign(static_cast<size_t>(kAtlasSize) * kAtlasSize, 0);
    m_glyphs.clear();
    m_shelfX = m_shelfY = m_shelfH = 0;
    m_dirtyY0 = 0;
    m_dirtyY1 = kAtlasSize;
    ++m_generation;
}

// 글리프 비트맵 최대 크기 — 줄 높이·어센트·커닝도 같은 크기로 계산해야 글자 간격이 맞는다
static constexpr int kMaxGlyphPx = 512;
static float EmScale(const stbtt_fontinfo& info, int px)
{
    return stbtt_ScaleForMappingEmToPixels(&info, static_cast<float>(std::min(px, kMaxGlyphPx)));
}

float Font::Ascent(int px) const { return IsLoaded() ? m_impl->ascent * EmScale(m_impl->info, px) : std::min(px, kMaxGlyphPx) * 0.8f; }

float Font::LineHeight(int px) const
{
    return IsLoaded() ? (m_impl->ascent - m_impl->descent + m_impl->lineGap) * EmScale(m_impl->info, px) : std::min(px, kMaxGlyphPx) * 1.2f;
}

float Font::Kerning(uint32_t a, uint32_t b, int px) const
{
    if (!IsLoaded() || !m_impl->hasKern) return 0.0f;
    return stbtt_GetCodepointKernAdvance(&m_impl->info, static_cast<int>(a), static_cast<int>(b)) * EmScale(m_impl->info, px);
}

const Font::Glyph* Font::GetGlyph(uint32_t cp, int px)
{
    if (!IsLoaded() || px <= 0) return nullptr;
    px = std::min(px, kMaxGlyphPx);
    const uint64_t key = (static_cast<uint64_t>(px) << 32) | cp;
    if (auto it = m_glyphs.find(key); it != m_glyphs.end()) return &it->second;

    stbtt_fontinfo& info = m_impl->info;
    int gi = stbtt_FindGlyphIndex(&info, static_cast<int>(cp));
    if (gi == 0 && cp != ' ') gi = stbtt_FindGlyphIndex(&info, 0xFFFD); // 없는 글자 → 대체 문자
    const float scale = EmScale(info, px);
    int adv = 0, lsb = 0;
    stbtt_GetGlyphHMetrics(&info, gi, &adv, &lsb);
    int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    stbtt_GetGlyphBitmapBox(&info, gi, scale, scale, &bx0, &by0, &bx1, &by1);
    const int w = bx1 - bx0, h = by1 - by0;

    Glyph g{};
    g.advance = adv * scale;
    if (w > 0 && h > 0) {
        constexpr int pad = 1;
        auto place = [&](int& ox, int& oy) {
            if (m_shelfX + w + pad > kAtlasSize) { // 다음 선반
                m_shelfY += m_shelfH + pad;
                m_shelfX = 0;
                m_shelfH = 0;
            }
            if (m_shelfY + h + pad > kAtlasSize || w + pad > kAtlasSize) return false;
            ox = m_shelfX;
            oy = m_shelfY;
            m_shelfX += w + pad;
            m_shelfH = std::max(m_shelfH, h);
            return true;
        };
        int ox = 0, oy = 0;
        if (!place(ox, oy)) {
            CE_LOG_INFO("글꼴 아틀라스가 가득 차 다시 채웁니다 (글리프 %zu개)", m_glyphs.size());
            ResetAtlas();
            if (!place(ox, oy)) return nullptr;
        }
        stbtt_MakeGlyphBitmap(&info, m_atlas.data() + static_cast<size_t>(oy) * kAtlasSize + ox, w, h, kAtlasSize, scale, scale, gi);
        m_dirtyY0 = std::min(m_dirtyY0, oy);
        m_dirtyY1 = std::max(m_dirtyY1, oy + h);
        const float inv = 1.0f / kAtlasSize;
        g.u0 = ox * inv;
        g.v0 = oy * inv;
        g.u1 = (ox + w) * inv;
        g.v1 = (oy + h) * inv;
        g.x0 = static_cast<float>(bx0);
        g.y0 = static_cast<float>(by0);
        g.x1 = static_cast<float>(bx1);
        g.y1 = static_cast<float>(by1);
    }
    return &(m_glyphs[key] = g);
}

uint32_t DecodeUtf8(const char*& p, const char* end)
{
    const auto c = static_cast<unsigned char>(*p++);
    if (c < 0x80) return c;
    int extra = 0;
    uint32_t cp = 0;
    if ((c & 0xE0) == 0xC0) { extra = 1; cp = c & 0x1F; }
    else if ((c & 0xF0) == 0xE0) { extra = 2; cp = c & 0x0F; }
    else if ((c & 0xF8) == 0xF0) { extra = 3; cp = c & 0x07; }
    else return 0xFFFD;
    for (int i = 0; i < extra; ++i) {
        if (p >= end || (static_cast<unsigned char>(*p) & 0xC0) != 0x80) return 0xFFFD;
        cp = (cp << 6) | (static_cast<unsigned char>(*p++) & 0x3F);
    }
    return cp;
}

void LayoutText(Font& font, const std::string& text, int px, float lineSpacing, bool wrap, float boxW, float boxH, int alignH, int alignV,
                std::vector<TextQuad>& out, float* outW, float* outH)
{
    std::vector<uint32_t> cps;
    cps.reserve(text.size());
    for (const char *p = text.data(), *e = p + text.size(); p < e;) cps.push_back(DecodeUtf8(p, e));

    auto adv = [&](size_t i) {
        const Font::Glyph* g = font.GetGlyph(cps[i], px);
        return g ? g->advance : 0.0f;
    };
    struct Line { size_t b, e; float w; };
    std::vector<Line> lines;
    size_t start = 0;
    float x = 0.0f;
    size_t lastSpace = SIZE_MAX;
    float widthAtSpace = 0.0f;
    for (size_t i = 0; i < cps.size(); ++i) {
        const uint32_t cp = cps[i];
        if (cp == '\n') {
            lines.push_back({ start, i, x });
            start = i + 1;
            x = 0.0f;
            lastSpace = SIZE_MAX;
            continue;
        }
        const float a = adv(i);
        if (wrap && boxW > 0.0f && x + a > boxW && i > start) {
            if (lastSpace != SIZE_MAX && lastSpace >= start) { // 단어 단위 (공백에서 끊기)
                lines.push_back({ start, lastSpace, widthAtSpace });
                start = lastSpace + 1;
                x = 0.0f;
                for (size_t k = start; k < i; ++k) x += adv(k);
            } else { // 공백 없는 긴 단어·한글 연속은 글자 단위
                lines.push_back({ start, i, x });
                start = i;
                x = 0.0f;
            }
            lastSpace = SIZE_MAX;
        }
        if (cp == ' ') {
            lastSpace = i;
            widthAtSpace = x;
        }
        x += a;
    }
    lines.push_back({ start, cps.size(), x });

    const float baseLine = font.LineHeight(px);
    const float lineH = baseLine * lineSpacing;
    const float totalH = baseLine + lineH * static_cast<float>(lines.size() - 1);
    float maxW = 0.0f;
    for (const Line& l : lines) maxW = std::max(maxW, l.w);
    const float ascent = font.Ascent(px);
    // 배치 도중 아틀라스가 가득 차 비워지면(Generation 증가) 앞서 만든 사각형의 UV 가 무효가 된다.
    // 그러면 이번 호출의 결과를 버리고 한 번 다시 배치한다 (두 번째는 빈 아틀라스에서 시작하므로 보통 들어간다)
    const size_t outStart = out.size();
    for (int attempt = 0; attempt < 2; ++attempt) {
        const uint32_t gen = font.Generation();
        float y = alignV == 1 ? (boxH - totalH) * 0.5f : alignV == 2 ? boxH - totalH : 0.0f;
        for (const Line& l : lines) {
            float pen = alignH == 1 ? (boxW - l.w) * 0.5f : alignH == 2 ? boxW - l.w : 0.0f;
            pen = std::round(pen);
            const float base = std::round(y + ascent);
            for (size_t i = l.b; i < l.e; ++i) {
                const Font::Glyph* g = font.GetGlyph(cps[i], px);
                if (!g) continue;
                if (g->x1 > g->x0) {
                    const float gx = std::round(pen) + g->x0;
                    out.push_back({ gx, base + g->y0, gx + (g->x1 - g->x0), base + g->y1, g->u0, g->v0, g->u1, g->v1 });
                }
                pen += g->advance;
                if (i + 1 < l.e) pen += font.Kerning(cps[i], cps[i + 1], px);
            }
            y += lineH;
        }
        if (font.Generation() == gen || attempt == 1) break; // 두 번째도 넘치면(글자가 아틀라스보다 많음) 그대로 둔다
        out.resize(outStart);
    }
    if (outW) *outW = maxW;
    if (outH) *outH = totalH;
}

} // namespace ce
