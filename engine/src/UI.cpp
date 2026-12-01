#include "ce/UI.h"
#include "ce/Log.h"
#include "ce/World.h"

#include <algorithm>
#include <cmath>

namespace ce {

// ─── 리플렉션 등록 ───────────────────────────────────────────────────────────

CE_IMPLEMENT_CLASS(UICanvas, "UI 캔버스")
{
    type.Property(&UICanvas::referenceSize, "referenceSize", "기준 해상도").Speed(1.0f).Range(1.0f, 16384.0f);
    type.Property(&UICanvas::matchWidthOrHeight, "matchWidthOrHeight", "폭/높이 맞춤").Range(0.0f, 1.0f).Speed(0.01f)
        .Tooltip("0 = 화면 폭에 맞춰 배율, 1 = 높이에 맞춰 배율");
    type.Property(&UICanvas::sortOrder, "sortOrder", "그리기 순서");
    type.Property(&UICanvas::showCursor, "showCursor", "커서 표시").Tooltip("플레이 중 마우스 커서를 보이고 시점 조작을 멈춘다 (메뉴 화면)");
}

CE_IMPLEMENT_CLASS(UIRect, "UI 영역")
{
    type.Property(&UIRect::anchorMin, "anchorMin", "앵커 최소").Range(0.0f, 1.0f).Speed(0.01f).Tooltip("부모 영역 비율 (0,0)=왼쪽 위");
    type.Property(&UIRect::anchorMax, "anchorMax", "앵커 최대").Range(0.0f, 1.0f).Speed(0.01f);
    type.Property(&UIRect::pivot, "pivot", "피벗").Range(0.0f, 1.0f).Speed(0.01f);
    type.Property(&UIRect::position, "position", "위치").Speed(1.0f);
    type.Property(&UIRect::size, "size", "크기").Speed(1.0f).Tooltip("앵커가 늘어나 있으면 여백 (음수 = 안쪽)");
}

namespace {
const std::initializer_list<EnumEntry> kAlignH = { { 0, "Left", "왼쪽" }, { 1, "Center", "가운데" }, { 2, "Right", "오른쪽" } };
const std::initializer_list<EnumEntry> kAlignV = { { 0, "Top", "위" }, { 1, "Middle", "가운데" }, { 2, "Bottom", "아래" } };
} // namespace

CE_IMPLEMENT_CLASS(UIImage, "UI 이미지")
{
    type.Require(UIRect::StaticType()); // 영역이 없으면 그릴 자리가 없다
    type.Property(&UIImage::color, "color", "색상");
    type.Property(&UIImage::texture, "texture", "텍스처").Accepts(AssetType::Texture);
    type.Property(&UIImage::cornerRadius, "cornerRadius", "모서리 반경").Range(0.0f, 1000.0f).Speed(0.5f);
    type.Property(&UIImage::sprite, "sprite", "스프라이트(슬라이스)").SliceOf("texture").Tooltip("스프라이트 편집기에서 자른 이름. 비우면 텍스처 전체");
    type.Property(&UIImage::sliced, "sliced", "9-슬라이스").Tooltip("슬라이스 테두리는 그대로 두고 가운데만 늘인다 (패널·버튼 틀)");
    type.Property(&UIImage::borderScale, "borderScale", "테두리 배율").Range(0.01f, 100.0f).Speed(0.05f).Tooltip("테두리 1픽셀 = 캔버스 몇 단위");
    type.Property(&UIImage::raycastTarget, "raycastTarget", "마우스 가로막기");
}

CE_IMPLEMENT_CLASS(UIText, "UI 텍스트")
{
    type.Require(UIRect::StaticType()); // 영역이 없으면 그릴 자리가 없다
    type.Property(&UIText::text, "text", "내용").Multiline();
    type.Property(&UIText::fontSize, "fontSize", "글자 크기").Range(1.0f, 512.0f).Speed(0.5f);
    type.Property(&UIText::color, "color", "색상");
    type.EnumProperty(&UIText::alignH, "alignH", "가로 정렬", kAlignH);
    type.EnumProperty(&UIText::alignV, "alignV", "세로 정렬", kAlignV);
    type.Property(&UIText::wrap, "wrap", "줄바꿈");
    type.Property(&UIText::lineSpacing, "lineSpacing", "줄 간격").Range(0.5f, 4.0f).Speed(0.01f);
}

CE_IMPLEMENT_CLASS(UIButton, "UI 버튼")
{
    type.Require(UIRect::StaticType()); // 영역이 없으면 그릴 자리가 없다
    type.Property(&UIButton::interactable, "interactable", "누를 수 있음");
    type.Property(&UIButton::eventName, "eventName", "이벤트 이름").Tooltip("클릭하면 이 이름으로 UI 이벤트 (world.UI().Subscribe)");
    type.Property(&UIButton::cornerRadius, "cornerRadius", "모서리 반경").Range(0.0f, 1000.0f).Speed(0.5f);
    type.Property(&UIButton::normalColor, "normalColor", "기본 색").Category("상태 색");
    type.Property(&UIButton::hoverColor, "hoverColor", "올렸을 때").Category("상태 색");
    type.Property(&UIButton::pressedColor, "pressedColor", "눌렀을 때").Category("상태 색");
    type.Property(&UIButton::disabledColor, "disabledColor", "비활성").Category("상태 색");
}

CE_IMPLEMENT_CLASS(UIProgressBar, "UI 진행 막대")
{
    type.Require(UIRect::StaticType()); // 영역이 없으면 그릴 자리가 없다
    type.Property(&UIProgressBar::value, "value", "값").Range(0.0f, 1.0f).Speed(0.005f);
    type.Property(&UIProgressBar::fillColor, "fillColor", "채움 색");
    type.Property(&UIProgressBar::backColor, "backColor", "배경 색");
    type.Property(&UIProgressBar::cornerRadius, "cornerRadius", "모서리 반경").Range(0.0f, 1000.0f).Speed(0.5f);
    type.Property(&UIProgressBar::padding, "padding", "안쪽 여백").Range(0.0f, 100.0f).Speed(0.2f);
    type.EnumProperty(&UIProgressBar::direction, "direction", "채우는 방향",
                      { { 0, "LeftToRight", "왼→오" }, { 1, "RightToLeft", "오→왼" }, { 2, "BottomToTop", "아래→위" }, { 3, "TopToBottom", "위→아래" } });
}

CE_IMPLEMENT_CLASS(UILayout, "UI 자동 배치")
{
    type.Require(UIRect::StaticType()); // 영역이 없으면 그릴 자리가 없다
    type.EnumProperty(&UILayout::direction, "direction", "방향", { { 0, "Vertical", "세로" }, { 1, "Horizontal", "가로" } });
    type.Property(&UILayout::spacing, "spacing", "간격").Range(0.0f, 1000.0f).Speed(0.5f);
    type.Property(&UILayout::padding, "padding", "안쪽 여백").Range(0.0f, 1000.0f).Speed(0.5f);
    type.EnumProperty(&UILayout::alignH, "alignH", "가로 정렬", kAlignH);
    type.EnumProperty(&UILayout::alignV, "alignV", "세로 정렬", kAlignV);
    type.Property(&UILayout::stretchCross, "stretchCross", "교차 축 늘이기").Tooltip("세로 배치면 자식 폭을, 가로 배치면 높이를 부모에 맞춘다");
}

// ─── 컴포넌트 ───────────────────────────────────────────────────────────────

float UICanvas::ScaleFor(float w, float h) const
{
    const float rw = std::max(referenceSize.x, 1.0f), rh = std::max(referenceSize.y, 1.0f);
    const float lw = std::log2(std::max(w, 1.0f) / rw), lh = std::log2(std::max(h, 1.0f) / rh);
    const float t = std::clamp(matchWidthOrHeight, 0.0f, 1.0f);
    return std::exp2(lw + (lh - lw) * t);
}

Color UIButton::CurrentColor() const
{
    if (!interactable) return disabledColor;
    if (pressed && hovered) return pressedColor;
    if (hovered) return hoverColor;
    return normalColor;
}

// ─── 레이아웃 ───────────────────────────────────────────────────────────────

namespace {

struct RectF { float x0, y0, x1, y1; };

RectF ApplyRect(const UIRect& r, const RectF& p)
{
    const float pw = p.x1 - p.x0, ph = p.y1 - p.y0;
    const float ax0 = p.x0 + pw * r.anchorMin.x, ax1 = p.x0 + pw * r.anchorMax.x;
    const float ay0 = p.y0 + ph * r.anchorMin.y, ay1 = p.y0 + ph * r.anchorMax.y;
    const float w = (ax1 - ax0) + r.size.x, h = (ay1 - ay0) + r.size.y;
    const float px = ax0 + (ax1 - ax0) * r.pivot.x + r.position.x;
    const float py = ay0 + (ay1 - ay0) * r.pivot.y + r.position.y;
    const float x0 = px - w * r.pivot.x, y0 = py - h * r.pivot.y;
    return { x0, y0, x0 + w, y0 + h };
}

template <class T> const T* Enabled(const GameObject& o)
{
    const T* c = o.GetComponent<T>();
    return c && c->enabled ? c : nullptr;
}

struct LayoutCtx { std::vector<UINode>* out; float scale; int canvas; };

void LayoutNode(const LayoutCtx& ctx, GameObject& o, const RectF& rect);

// 자식들: UILayout 이 있으면 자동 배치, 아니면 각자 UIRect
void LayoutChildren(const LayoutCtx& ctx, GameObject& o, const RectF& rect)
{
    const UILayout* lay = Enabled<UILayout>(o);
    if (!lay) {
        for (const auto& ch : o.Children()) {
            if (!ch->active) continue;
            const UIRect* r = Enabled<UIRect>(*ch);
            LayoutNode(ctx, *ch, r ? ApplyRect(*r, rect) : rect);
        }
        return;
    }
    const bool vertical = lay->direction == UILayoutDirection::Vertical;
    const float pad = lay->padding;
    const RectF inner{ rect.x0 + pad, rect.y0 + pad, rect.x1 - pad, rect.y1 - pad };
    // 주 축 전체 길이 (시작 정렬 계산용)
    float total = 0.0f;
    int count = 0;
    for (const auto& ch : o.Children()) {
        if (!ch->active) continue;
        const UIRect* r = Enabled<UIRect>(*ch);
        total += r ? (vertical ? r->size.y : r->size.x) : 0.0f;
        ++count;
    }
    if (count > 1) total += lay->spacing * static_cast<float>(count - 1);
    const float mainLen = vertical ? inner.y1 - inner.y0 : inner.x1 - inner.x0;
    const int mainAlign = vertical ? static_cast<int>(lay->alignV) : static_cast<int>(lay->alignH);
    float cursor = (vertical ? inner.y0 : inner.x0) + (mainAlign == 1 ? (mainLen - total) * 0.5f : mainAlign == 2 ? mainLen - total : 0.0f);
    for (const auto& ch : o.Children()) {
        if (!ch->active) continue;
        const UIRect* r = Enabled<UIRect>(*ch);
        const float w = r ? r->size.x : inner.x1 - inner.x0, h = r ? r->size.y : inner.y1 - inner.y0;
        RectF cr;
        if (vertical) {
            const float cw = lay->stretchCross ? inner.x1 - inner.x0 : w;
            const float x0 = lay->alignH == UIAlignH::Center ? (inner.x0 + inner.x1 - cw) * 0.5f : lay->alignH == UIAlignH::Right ? inner.x1 - cw : inner.x0;
            cr = { x0, cursor, x0 + cw, cursor + h };
            cursor += h + lay->spacing;
        } else {
            const float chh = lay->stretchCross ? inner.y1 - inner.y0 : h;
            const float y0 = lay->alignV == UIAlignV::Middle ? (inner.y0 + inner.y1 - chh) * 0.5f : lay->alignV == UIAlignV::Bottom ? inner.y1 - chh : inner.y0;
            cr = { cursor, y0, cursor + w, y0 + chh };
            cursor += w + lay->spacing;
        }
        LayoutNode(ctx, *ch, cr);
    }
}

void LayoutNode(const LayoutCtx& ctx, GameObject& o, const RectF& rect)
{
    UINode n;
    n.obj = &o;
    n.x0 = rect.x0 * ctx.scale;
    n.y0 = rect.y0 * ctx.scale;
    n.x1 = rect.x1 * ctx.scale;
    n.y1 = rect.y1 * ctx.scale;
    n.scale = ctx.scale;
    n.canvas = ctx.canvas;
    ctx.out->push_back(n);
    LayoutChildren(ctx, o, rect);
}

} // namespace

void UISystem::Layout(const World& world, float w, float h, std::vector<UINode>& out)
{
    out.clear();
    if (w <= 0 || h <= 0) return;
    // 캔버스 찾기 (활성 계층 안의 것만, 중첩 캔버스는 바깥 것 하나로)
    std::vector<std::pair<const UICanvas*, GameObject*>> canvases;
    world.ForEach([&](GameObject& o) {
        if (!o.active) return false;
        if (const UICanvas* c = Enabled<UICanvas>(o)) {
            canvases.push_back({ c, &o });
            return false;
        }
        return true;
    });
    std::stable_sort(canvases.begin(), canvases.end(), [](const auto& a, const auto& b) { return a.first->sortOrder < b.first->sortOrder; });
    int index = 0;
    for (const auto& [canvas, obj] : canvases) {
        const float s = canvas->ScaleFor(w, h);
        const LayoutCtx ctx{ &out, s, index++ };
        const RectF screen{ 0, 0, w / s, h / s };
        LayoutNode(ctx, *obj, screen);
    }
}

// ─── 상호작용 ───────────────────────────────────────────────────────────────

void UISystem::SetPointer(float x, float y, bool down, bool valid, float viewW, float viewH)
{
    m_px = x;
    m_py = y;
    m_down = down && valid;
    m_valid = valid;
    m_viewW = viewW;
    m_viewH = viewH;
}

void UISystem::Reset()
{
    m_pressedId = 0;
    m_prevDown = m_down = false;
    m_overUI = m_wantsCursor = false;
    m_recent.clear();
    m_nodes.clear();
    m_blockers.clear();
}

void UISystem::Update(World& world)
{
    m_wantsCursor = false;
    world.ForEach([&](GameObject& o) {
        if (!o.active) return false;
        if (const UICanvas* c = Enabled<UICanvas>(o)) {
            if (c->showCursor) m_wantsCursor = true;
            return false;
        }
        return true;
    });
    Layout(world, m_viewW, m_viewH, m_nodes);

    // 맨 위(나중에 그린 것)부터 마우스 아래 대상 찾기
    UIButton* hit = nullptr;
    m_overUI = false;
    if (m_valid)
        for (size_t i = m_nodes.size(); i-- > 0;) {
            const UINode& n = m_nodes[i];
            if (!n.Contains(m_px, m_py)) continue;
            UIButton* b = n.obj->GetComponent<UIButton>();
            if (b && b->enabled) {
                hit = b;
                m_overUI = true;
                break;
            }
            if (const UIImage* img = Enabled<UIImage>(*n.obj); img && img->raycastTarget) {
                m_overUI = true;
                break; // 이미지가 가로막음
            }
        }
    const bool pressedNow = m_down && !m_prevDown, releasedNow = !m_down && m_prevDown;
    m_prevDown = m_down;

    // 모든 버튼 상태 갱신 + 가로막기 영역 기록 (BlocksPointerAt 용, 포인터 없이 사각형만)
    m_blockers.clear();
    UIButton* clicked = nullptr;
    for (const UINode& n : m_nodes) {
        UIButton* b = n.obj->GetComponent<UIButton>();
        const UIImage* img = Enabled<UIImage>(*n.obj);
        if ((b && b->enabled) || (img && img->raycastTarget)) m_blockers.push_back({ n.x0, n.y0, n.x1, n.y1 });
        if (!b) continue;
        b->hovered = b == hit && b->interactable;
        if (pressedNow && b->hovered) m_pressedId = n.obj->Id();
        b->pressed = m_down && m_pressedId == n.obj->Id();
        if (releasedNow && m_pressedId == n.obj->Id() && b->hovered && b->enabled) clicked = b;
    }
    m_nodes.clear(); // 이후 Tick·FlushDestroyed 로 오브젝트가 지워질 수 있으니 포인터를 남기지 않는다
    if (releasedNow) m_pressedId = 0;
    if (clicked) Emit(world, *clicked);
}

bool UISystem::BlocksPointerAt(float x, float y) const
{
    for (const BlockRect& r : m_blockers)
        if (x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1) return true;
    return false;
}

int UISystem::Subscribe(const std::string& eventName, Handler handler)
{
    m_subs.push_back({ m_nextSub, eventName, std::move(handler) });
    return m_nextSub++;
}

void UISystem::Unsubscribe(int id)
{
    m_subs.erase(std::remove_if(m_subs.begin(), m_subs.end(), [&](const Sub& s) { return s.id == id; }), m_subs.end());
}

bool UISystem::Click(GameObject& buttonObject)
{
    UIButton* b = buttonObject.GetComponent<UIButton>();
    if (!b || !b->enabled || !b->interactable || !buttonObject.IsActiveInHierarchy() || !buttonObject.GetWorld()) return false;
    Emit(*buttonObject.GetWorld(), *b);
    return true;
}

void UISystem::Emit(World& world, UIButton& button)
{
    // 핸들러가 버튼·오브젝트를 지울 수 있다 (Tick 밖의 Click 이면 Destroy 가 즉시 실행됨).
    // 필요한 값은 먼저 복사하고, 핸들러를 부른 뒤에는 ID 로 다시 찾아 살아 있을 때만 쓴다
    GameObject& src = *button.Owner();
    const uint64_t srcId = src.Id();
    const std::string eventName = button.eventName;
    m_recent.push_back({ world.TimeSeconds(), eventName, srcId, src.name });
    if (m_recent.size() > 50) m_recent.erase(m_recent.begin());
    CE_LOGI(UI, "UI 이벤트 '%s' (%s)", eventName.c_str(), src.name.c_str());
    if (button.onClick) {
        const auto onClick = button.onClick; // 실행 중 버튼이 지워져도 함수 객체는 살아 있게 복사
        onClick(button);
    }
    // 핸들러가 구독을 바꿀 수 있으니 복사본으로
    const std::vector<Sub> subs = m_subs;
    for (const Sub& s : subs) {
        if (!s.name.empty() && s.name != eventName) continue;
        GameObject* live = world.Find(srcId);
        if (!live) break; // 이벤트를 낸 오브젝트가 사라짐
        s.fn(eventName, *live);
    }
    // 월드 이벤트 버스로도 (Details 의 '이벤트 받기' 컴포넌트가 버튼 클릭에 반응)
    if (GameObject* live = world.Find(srcId)) world.Events().Emit(eventName, live);
}

} // namespace ce
