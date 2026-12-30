// What a light is, drawn over the picture: where it stands, the way it points, its cone and its reach, with handles to
// drag. Drawn into the editor's own list under its panels, so it is never in an export.
#include "studio.h"
#include "catalogue.h"
#include "imgui.h"
#include <cstddef>
using namespace fork;
static_assert(offsetof(ImGuiIO, DisplaySize) == 8 && offsetof(ImGuiIO, MousePos) == 0xE0 && offsetof(ImGuiIO, MouseWheel) == 0xF0 && offsetof(ImGuiIO, KeyCtrl) == 0xFC);

namespace {
ImDrawList* dl;
float W, H, F, S;  // picture size, focal length in pixels, the editor's scale
V3 eye, X, Y, Z;   // the camera: right, forward, up

V3 view(V3 p) { V3 d = p - eye; return {dot(d, X), dot(d, Y), dot(d, Z)}; }
ImVec2 flat(V3 v) { return {W / 2 + v.x / v.y * F, H / 2 - v.z / v.y * F}; }
bool screen(V3 p, ImVec2& o) { V3 v = view(p); if (v.y < .05f) return false; o = flat(v); return true; }
void line(V3 a, V3 b, ImU32 c, float w) {
    V3 p = view(a), q = view(b);
    const float n = .05f;
    if (p.y < n && q.y < n) return;
    if (p.y < n) p = lerp(p, q, (n - p.y) / (q.y - p.y));
    if (q.y < n) q = lerp(q, p, (n - q.y) / (p.y - q.y));
    ImVec2 s = flat(p), e = flat(q);
    if (std::abs(s.x) + std::abs(s.y) + std::abs(e.x) + std::abs(e.y) > 2e5f) return;  // right beside the lens
    dl->AddLine(s, e, (c >> 24) * 5 / 8 << 24, (w + 2) * S);  // a dark edge, to be seen on light ground too
    dl->AddLine(s, e, c, w * S);
}
void ring(V3 c, V3 u, V3 v, float ru, float rv, ImU32 col, float w) {
    V3 last = c + u * ru;
    for (int i = 1; i <= 48; i++) {
        float a = i * 2 * kPi / 48;
        V3 p = c + u * (ru * std::cos(a)) + v * (rv * std::sin(a));
        line(last, p, col, w);
        last = p;
    }
}
ImU32 fade(ImU32 c, float a) { return (c & 0xFFFFFF) | ImU32(std::clamp(a, 0.f, 1.f) * 255) << 24; }
void arrow(V3 a, V3 d, float len, V3 side, V3 up, ImU32 c, float w) {
    V3 e = a + d * len;
    line(a, e, c, w);
    float h = std::min(.18f, len * .25f);
    for (V3 s : {side, side * -1.f, up, up * -1.f}) line(e, e - d * h + s * (h * .45f), c, w);
}

float aimLength(const Light& l) { return std::clamp(l.reach * .4f, .6f, 2.5f); }

void drawLight(const Light& l, const Placed& p, bool chosen) {
    V3 rgb = rgbOf(l);
    ImU32 lit = IM_COL32(80 + 175 * rgb.x, 80 + 175 * rgb.y, 80 + 175 * rgb.z, 255), col = l.on ? lit : IM_COL32(150, 150, 150, 255);
    const float a = (chosen ? 1.f : .5f) * (l.on ? 1.f : .5f), w = chosen ? 2.f : 1.3f, R = l.reach;
    V3 u = p.right, v = p.up, d = p.dir;
    if (l.type == 0) {  // all around: three circles at its reach
        ring(p.pos, {1, 0, 0}, {0, 1, 0}, R, R, fade(col, a * .7f), w);
        ring(p.pos, {1, 0, 0}, {0, 0, 1}, R, R, fade(col, a * .35f), w);
        ring(p.pos, {0, 1, 0}, {0, 0, 1}, R, R, fade(col, a * .35f), w);
    } else if (l.type == 1) {  // the cone: its edge at full strength, the bright inner part fainter
        auto cone = [&](float deg, float k, int spokes) {
            float r = std::min(deg, 89.f) * kPi / 180;
            for (float at : {.25f, .5f, 1.f}) ring(p.pos + d * (R * at * std::cos(r)), u, v, R * at * std::sin(r), R * at * std::sin(r), fade(col, a * k * (at == 1 ? 1 : .55f)), at == 1 ? w : w * .7f);
            for (int i = 0; i < spokes; i++) {
                float b = i * 2 * kPi / spokes;
                line(p.pos, p.pos + d * (R * std::cos(r)) + (u * std::cos(b) + v * std::sin(b)) * (R * std::sin(r)), fade(col, a * k), w);
            }
        };
        cone(l.outer, .9f, 8);
        if (chosen && l.inner > .5f && l.inner < l.outer - .5f) cone(l.inner, .4f, 4);
    } else {  // a surface: its shape, and how far it opens
        const bool rect = l.type == 3;
        float hw = std::max(l.w, .05f) / 2, hh = std::max(rect ? l.h : l.w, .05f) / 2;
        V3 c[4] = {p.pos + u * hw + v * hh, p.pos - u * hw + v * hh, p.pos - u * hw - v * hh, p.pos + u * hw - v * hh};
        if (rect) for (int i = 0; i < 4; i++) line(c[i], c[(i + 1) % 4], fade(col, a), w + .5f);
        else ring(p.pos, u, v, hw, hw, fade(col, a), w + .5f);
        float ah = (rect ? std::min(l.rectH, 80.f) : 60) * kPi / 180, av = (rect ? std::min(l.rectV, 80.f) : 60) * kPi / 180;
        float far_ = R * std::cos(std::max(ah, av)), sh = far_ * std::tan(ah), sv = far_ * std::tan(av);
        V3 m = p.pos + d * far_;
        V3 e[4] = {m + u * (hw + sh) + v * (hh + sv), m - u * (hw + sh) + v * (hh + sv), m - u * (hw + sh) - v * (hh + sv), m + u * (hw + sh) - v * (hh + sv)};
        for (int i = 0; i < 4; i++) {
            line(c[i], e[i], fade(col, a * .7f), w);
            line(e[i], e[(i + 1) % 4], fade(col, a * .7f), w);
        }
    }
    if (l.type) arrow(p.pos, d, aimLength(l), u, v, chosen ? kAccent : fade(col, a), w + .8f);
}

// ---- handles ----------------------------------------------------------------------------------------------
enum Grab { None, Centre, AxisX, AxisY, AxisZ, Aim, TurnX, TurnY, TurnZ };
struct { Grab what = None; float offset = 0; V3 rel; } g_drag;
const V3 kAxes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
const ImU32 kAxisCol[3] = {IM_COL32(255, 92, 92, 255), IM_COL32(110, 225, 110, 255), IM_COL32(95, 150, 255, 255)};
struct Mouse { ImVec2 at; bool down, click, looking, moved, free; };
Mouse mouseNow(ImGuiIO& io) {
    Mouse m{io.MousePos, fn<bool (*)(int)>(kMouseDown)(0), fn<bool (*)(int, bool)>(kClicked)(0, false), fn<bool (*)(int)>(kMouseDown)(1), io.MouseDelta.x || io.MouseDelta.y};
#ifdef STUDIO_DEV
    if (g_devMouse[0] >= 0) { m.at = {g_devMouse[0], g_devMouse[1]}; m.down = g_devDown; m.click = g_devClick; m.moved = true; }
#endif
    m.free = !m.looking && !g_ui.moving && !at<uint8_t>(kPopup) && !at<void*>(kSliderHeld) && !(m.at.x < 560 * S && m.at.y < 780 * S) && m.at.y < 780 * S && m.at.y > 0;
    return m;
}
float away(ImVec2 a, ImVec2 b) { return std::hypot(a.x - b.x, a.y - b.y); }
float awayFromLine(ImVec2 p, ImVec2 a, ImVec2 b) {
    float dx = b.x - a.x, dy = b.y - a.y, k = std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / std::max(dx * dx + dy * dy, 1e-3f), 0.f, 1.f);
    return away(p, {a.x + dx * k, a.y + dy * k});
}
V3 rayOf(ImVec2 m) { return normalize(Y + X * ((m.x - W / 2) / F) - Z * ((m.y - H / 2) / F)); }
bool onPlane(V3 ray, V3 at, V3& out) {  // the plane through a point, facing the camera
    float k = dot(ray, Y);
    if (k < 1e-3f) return false;
    out = eye + ray * (dot(at - eye, Y) / k);
    return true;
}
bool alongAxis(V3 ray, V3 at, V3 axis, float& s) {  // the point of an axis nearest the mouse's ray
    V3 w = at - eye;
    float b = dot(axis, ray), k = 1 - b * b;
    if (k < 1e-3f) return false;
    s = (b * dot(ray, w) - dot(axis, w)) / k;
    return true;
}
void text(float x, float y, std::string s, uint32_t c, float size) { fn<void (*)(float, float, std::string, uint32_t, float, int, float)>(kText)(x, y, std::move(s), c, size, 1, 0); }

void drawAxes(V3 at_, float size, Grab lit) {
    ImVec2 c, e;
    if (!screen(at_, c)) return;
    for (int i = 0; i < 3; i++)
        if (screen(at_ + kAxes[i] * size, e) && away(c, e) > 4 * S) {
            ImU32 col = lit == AxisX + i ? kWhite : kAxisCol[i];
            float dx = (e.x - c.x) / away(c, e), dy = (e.y - c.y) / away(c, e), h = 11 * S;
            dl->AddLine(c, e, IM_COL32(0, 0, 0, 150), 6 * S);
            dl->AddLine(c, e, col, 3 * S);
            dl->AddTriangleFilled({e.x + dx * h, e.y + dy * h}, {e.x - dy * h * .55f, e.y + dx * h * .55f}, {e.x + dy * h * .55f, e.y - dx * h * .55f}, col);
        }
}

void lightGuides(const Now& n, ImGuiIO& io) {
    auto& ls = n.setup->lights;
    if (ls.empty()) { g_drag.what = None; return; }
    g_ui.sel = std::clamp(g_ui.sel, 0, (int)ls.size() - 1);
    std::vector<Placed> at_;
    for (auto& l : ls) at_.push_back(place(l, n.clip, n.t, n.cam));
    if (g_ui.guides)
        for (int i = 0; i < (int)ls.size(); i++)
            if (at_[i].there && i != g_ui.sel && g_ui.guides == 2) drawLight(ls[i], at_[i], false);
    Light& l = ls[g_ui.sel];
    Placed& p = at_[g_ui.sel];
    if (g_ui.guides && p.there) drawLight(l, p, true);

    const auto [m, down, click, looking, moved, free] = mouseNow(io);
    Grab hot = None;
    int hotLight = -1;
    ImVec2 c, e;
    float size = std::max(.15f, view(p.pos).y * 75 * S / F);  // the arrows stay as long on the screen
    const bool seen = p.there && screen(p.pos, c);
    ImVec2 tip;
    const bool aims = l.type != 0 && p.there && screen(p.pos + p.dir * aimLength(l), tip);
    if (free && !g_drag.what) {
        if (seen && away(m, c) < 13 * S) hot = Centre;
        else if (aims && away(m, tip) < 14 * S) hot = Aim;
        else if (seen)
            for (int i = 0; i < 3; i++)
                if (screen(p.pos + kAxes[i] * size, e) && awayFromLine(m, c, e) < 7 * S) hot = Grab(AxisX + i);
        if (!hot)
            for (int i = 0; i < (int)ls.size(); i++)
                if (ImVec2 o; i != g_ui.sel && at_[i].there && screen(at_[i].pos, o) && away(m, o) < 15 * S) hotLight = i;
    }
    V3 ray = rayOf(m), hit;
    if (click && hotLight >= 0) g_ui.sel = hotLight;
    if (click && hot) {
        g_drag.what = hot; g_drag.offset = 0; g_drag.rel = {};
        if (hot == Centre && onPlane(ray, p.pos, hit)) g_drag.rel = p.pos - hit;
        if (hot >= AxisX && hot <= AxisZ) alongAxis(ray, p.pos, kAxes[hot - AxisX], g_drag.offset);
    }
    if (g_drag.what && (!down || looking || !p.there)) g_drag.what = None;
    if (g_drag.what && moved) {
        float s;
        if (g_drag.what == Centre && onPlane(ray, p.pos, hit)) { moveTo(l, hit + g_drag.rel, n.clip, n.t, n.cam); changed(); }
        if (g_drag.what >= AxisX && g_drag.what <= AxisZ && alongAxis(ray, p.pos, kAxes[g_drag.what - AxisX], s) && std::abs(s - g_drag.offset) < 50) {
            moveTo(l, p.pos + kAxes[g_drag.what - AxisX] * (s - g_drag.offset), n.clip, n.t, n.cam);
            changed();
        }
        if (g_drag.what == Aim) {  // the end of the arrow rides on a ball around the light
            float r = aimLength(l);
            V3 w = p.pos - eye;
            float b = dot(ray, w), q = b * b - dot(w, w) + r * r;
            V3 to;
            if (q > 0) {
                float k = std::sqrt(q);
                bool back = dot(p.dir, Y) > 0;
                to = eye + ray * (back || b - k < .05f ? b + k : b - k) - p.pos;
            } else {
                to = eye + ray * b - p.pos;
            }
            if (length(to) > 1e-3f) { pointAt(l, to, n.clip, n.t, n.cam); changed(); }
        }
        p = place(l, n.clip, n.t, n.cam);
    }

    Grab lit = g_drag.what ? g_drag.what : hot;
    if (seen && !g_ui.moving) drawAxes(p.pos, size, lit);
    if (l.type != 0 && p.there && screen(p.pos + p.dir * aimLength(l), tip) && !g_ui.moving) {
        dl->AddCircleFilled(tip, (lit == Aim ? 10 : 8) * S, IM_COL32(0, 0, 0, 170));
        dl->AddCircle(tip, (lit == Aim ? 9 : 7) * S, lit == Aim ? kWhite : kAccent, 0, 2.5f * S);
    }
    for (int i = 0; i < (int)ls.size(); i++) {
        ImVec2 o;
        if (!at_[i].there || (!g_ui.guides && i != g_ui.sel) || !screen(at_[i].pos, o)) continue;
        V3 rgb = rgbOf(ls[i]);
        const bool sel = i == g_ui.sel;
        const float r = (sel || i == hotLight ? 11 : 9) * S;
        dl->AddCircleFilled(o, r + 2.5f * S, sel ? (lit == Centre ? kWhite : kAccent) : IM_COL32(0, 0, 0, 170));
        dl->AddCircleFilled(o, r, ls[i].on ? IM_COL32(255 * rgb.x, 255 * rgb.y, 255 * rgb.z, 255) : IM_COL32(110, 110, 110, 255));
        text(o.x / S, o.y / S + 16, std::to_string(i + 1) + "  " + kPresets[ls[i].preset].name, sel ? kAccent : kSoft, 18);
    }
}
// ---- objects ----------------------------------------------------------------------------------------------
void boxLines(V3 at_, Quat q, V3 lo, V3 hi, float scale, ImU32 col, float w) {
    V3 c[8];
    for (int i = 0; i < 8; i++) c[i] = at_ + rotate(q, V3{i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z} * scale);
    for (int i = 0; i < 8; i++) for (int b : {1, 2, 4}) if (!(i & b)) line(c[i], c[i | b], col, w);
}
bool ringAngle(V3 ray, V3 at_, V3 axis, float& a) {  // where the mouse is around an axis
    float k = dot(ray, axis);
    if (std::abs(k) < .03f) return false;
    float s = dot(at_ - eye, axis) / k;
    if (s <= 0) return false;
    V3 d = eye + ray * s - at_, u = axis.z ? V3{1, 0, 0} : axis.x ? V3{0, 1, 0} : V3{0, 0, 1}, v = cross(axis, u);
    a = std::atan2(dot(d, v), dot(d, u));
    return true;
}
void objectGuides(const Now& n, ImGuiIO& io) {
    auto& ps = n.setup->props;
    if (g_ui.objPage == 0) {  // what is being chosen, and the game's own behind it
        g_drag.what = None;
        if (auto v = objects::inView(); v.model) boxLines(v.at, v.q, v.lo, v.hi, 1, IM_COL32(255, 255, 255, 120), 1);
        if (auto c = objects::chosen(); c.there) boxLines(c.frameAt, c.frame, c.lo, c.hi, 1, fade(kAccent, .8f), 1.3f);
        ImVec2 c{W / 2, H / 2};
        dl->AddCircle(c, 5 * S, IM_COL32(0, 0, 0, 170), 0, 4 * S);
        dl->AddCircle(c, 5 * S, kWhite, 0, 2 * S);
        return;
    }
    if (ps.empty()) { g_drag.what = None; return; }
    g_ui.prop = std::clamp(g_ui.prop, 0, (int)ps.size() - 1);
    struct Shown { bool there; V3 at, mid; Quat q; objects::Seen s; };
    std::vector<Shown> v;
    for (auto& p : ps) {
        Shown w{};
        V3 fat; Quat fq;
        w.s = objects::seen(p.id);
        w.there = propFrame(p, n, fq, fat);
        poseOf(p, fat, fq, w.at, w.q);
        w.mid = w.at + rotate(w.q, (w.s.lo + w.s.hi) * (.5f * p.scale));
        v.push_back(w);
    }
    const auto [m, down, click, looking, moved, free] = mouseNow(io);
    const V3 ray = rayOf(m);
    Prop& p = ps[g_ui.prop];
    Shown& o = v[g_ui.prop];
    const float size = std::max(.1f, view(o.at).y * 75 * S / F), R = size * .8f;
    ImVec2 c, e;
    const bool seen = o.there && screen(o.at, c);
    Grab hot = None;
    int hotOther = -1;
    if (free && !g_drag.what) {
        if (seen && away(m, c) < 13 * S) hot = Centre;
        else if (seen) {
            for (int i = 0; i < 3; i++) if (screen(o.at + kAxes[i] * size, e) && awayFromLine(m, c, e) < 7 * S) hot = Grab(AxisX + i);
            float best = 7 * S;
            for (int i = 0; i < 3 && !hot; i++)
                for (int k = 0; k < 64; k++) {
                    float a = k * 2 * kPi / 64;
                    if (screen(o.at + kAxes[(i + 1) % 3] * (R * std::cos(a)) + kAxes[(i + 2) % 3] * (R * std::sin(a)), e) && away(m, e) < best) best = away(m, e), hotOther = i;
                }
            if (hotOther >= 0) hot = Grab(TurnX + hotOther), hotOther = -1;
        }
        if (!hot)
            for (int i = 0; i < (int)ps.size(); i++)
                if (ImVec2 q; i != g_ui.prop && v[i].there && screen(v[i].mid, q) && away(m, q) < 15 * S) hotOther = i;
    }
    V3 hit;
    if (click && hotOther >= 0) g_ui.prop = hotOther;
    if (click && hot) {
        g_drag.what = hot; g_drag.offset = 0; g_drag.rel = {};
        if (hot == Centre && onPlane(ray, o.at, hit)) g_drag.rel = o.at - hit;
        if (hot >= AxisX && hot <= AxisZ) alongAxis(ray, o.at, kAxes[hot - AxisX], g_drag.offset);
        if (hot >= TurnX) ringAngle(ray, o.at, kAxes[hot - TurnX], g_drag.offset);
    }
    if (g_drag.what && (!down || looking || !o.there)) g_drag.what = None;
    if (g_drag.what && moved) {
        V3 to = o.at;
        Quat q = o.q;
        float s;
        if (g_drag.what == Centre && onPlane(ray, o.at, hit)) to = hit + g_drag.rel;
        if (g_drag.what >= AxisX && g_drag.what <= AxisZ && alongAxis(ray, o.at, kAxes[g_drag.what - AxisX], s) && std::abs(s - g_drag.offset) < 50) to = o.at + kAxes[g_drag.what - AxisX] * (s - g_drag.offset);
        if (g_drag.what >= TurnX && ringAngle(ray, o.at, kAxes[g_drag.what - TurnX], s)) {
            float a = std::remainder(s - g_drag.offset, 2 * kPi) / 2;
            V3 ax = kAxes[g_drag.what - TurnX] * std::sin(a);
            q = normalize(mul({ax.x, ax.y, ax.z, std::cos(a)}, q));
            g_drag.offset = s;
        }
        V3 fat; Quat fq;
        if (propFrame(p, n, fq, fat)) { setPose(p, to, q, fat, fq); changed(); }
        o.at = to; o.q = q;
    }
    const Grab lit = g_drag.what ? g_drag.what : hot;
    if (o.there) boxLines(o.at, o.q, o.s.lo, o.s.hi, p.scale, fade(kAccent, .9f), 1.5f);
    if (seen && !g_ui.moving) {
        for (int i = 0; i < 3; i++) ring(o.at, kAxes[(i + 1) % 3], kAxes[(i + 2) % 3], R, R, lit == TurnX + i ? kWhite : fade(kAxisCol[i], .75f), lit == TurnX + i ? 3.f : 2.f);
        drawAxes(o.at, size, lit);
        dl->AddCircleFilled(c, 9 * S, IM_COL32(0, 0, 0, 170));
        dl->AddCircleFilled(c, 6.5f * S, lit == Centre ? kWhite : kAccent);
    }
    for (int i = 0; i < (int)ps.size(); i++) {
        ImVec2 q;
        if (!v[i].there || !screen(v[i].mid, q) || view(v[i].mid).y > 150) continue;
        const bool sel = i == g_ui.prop;
        if (!sel) {
            dl->AddCircleFilled(q, 8 * S, IM_COL32(0, 0, 0, 170));
            dl->AddCircleFilled(q, (i == hotOther ? 7 : 5) * S, i == hotOther ? kWhite : kSoft);
        }
        if (sel || i == hotOther) text(q.x / S, q.y / S + 16, std::to_string(i + 1) + "  " + propTitle(ps[i].name), sel ? kAccent : kSoft, 18);
    }
}
void compose() {
    const ImU32 c = IM_COL32(255, 255, 255, 110);
    auto ln = [&](float x0, float y0, float x1, float y1) { dl->AddLine({x0 * W, y0 * H}, {x1 * W, y1 * H}, c, 1.5f * S); };
    int parts = g_ui.grid == 1 ? 3 : g_ui.grid == 2 ? 4 : g_ui.grid == 3 ? 2 : 0;
    for (int i = 1; i < parts; i++) { float k = float(i) / parts; ln(k, 0, k, 1); ln(0, k, 1, k); }
    if (g_ui.grid == 4) { ln(0, 0, 1, 1); ln(0, 1, 1, 0); }
    static const float shape[9] = {0, 1, 4 / 5.f, 4 / 3.f, 3 / 2.f, 16 / 9.f, 1.85f, 2.39f, 9 / 16.f};
    if (float r = shape[std::clamp(g_ui.frame, 0, 8)]; r > 0) {
        float w = std::min(W, H * r), h = std::min(H, W / r), x = (W - w) / 2, y = (H - h) / 2;
        const ImU32 d = IM_COL32(0, 0, 0, 150);
        if (x > .5f) { dl->AddRectFilled({0, 0}, {x, H}, d); dl->AddRectFilled({W - x, 0}, {W, H}, d); }
        if (y > .5f) { dl->AddRectFilled({0, 0}, {W, y}, d); dl->AddRectFilled({0, H - y}, {W, H}, d); }
        dl->AddRect({x, y}, {W - x, H - y}, kAccent, 0, 0, 1.5f * S);
    }
}
}  // namespace

void drawGuides(const Now& n) {
    dl = at<ImDrawList*>(kDrawList);
    auto io = fn<ImGuiIO* (*)()>(kIo)();
    if (!dl || !io || !n.setup || !n.clip) return;
    W = io->DisplaySize.x; H = io->DisplaySize.y; S = std::max(.25f, scale());
    F = H / 2 / std::tan(std::clamp(n.cam.fov, 1.f, 170.f) * kPi / 360);
    eye = n.cam.pos;
    basisFromQuat(n.cam.q, X, Y, Z);
    compose();
    if (g_ui.objects) objectGuides(n, *io);
    else if (g_ui.page == 0) lightGuides(n, *io);
    else g_drag.what = None;
}

// The editor's own camera flying, with something else in the camera's place: it moves the way the picture faces, and what
// the mouse would turn the camera by turns that instead.
struct Flown { V3 by; float turn, tilt, roll, zoom; };  // metres, degrees, times
static Flown fly(const Now& n, float dt, V3 from, void (*fly)(float, void*, void*)) {
    auto& cam = at<CamPose>(kFlyCam);
    auto& flying = at<uint8_t>(kFlying);
    auto& was = at<uint8_t>(kWasFlying);
    const CamPose keep = cam;
    const uint8_t keepFlying = flying;
    CamPose start = n.cam;
    V3 e = eulerFromQuat(start.q);
    start.q = quatFromEuler({e.x, 0, e.z});
    start.pos = from;
    cam = start;
    flying = 1;
    was = 0;  // or the editor would write this into the chosen camera marker
    fly(dt, n.entry, (void*)n.clip);
    const CamPose end = cam;
    cam = keep;
    flying = keepFlying;
    was = 0;
    if (!at<uint8_t>(kMoving)) g_ui.moving = false;
    Flown r{end.pos - start.pos, 0, 0, 0, end.fov / start.fov};
    if (length(r.by) < 1e-5f || length(r.by) > 50) r.by = {};
    V3 a = eulerFromQuat(start.q), b = eulerFromQuat(end.q);
    r.turn = std::remainder(b.z - a.z, 2 * kPi) * 180 / kPi;
    r.tilt = (b.x - a.x) * 180 / kPi;
    if (std::abs(r.turn) + std::abs(r.tilt) <= 1e-3f) r.turn = r.tilt = 0;
    static float last;
    float roll = b.y * 180 / kPi;
    if (g_ui.moving && std::abs(roll - last) > 1e-3f && std::abs(roll - last) < 20) r.roll = roll - last;
    last = roll;
    if (std::abs(r.zoom - 1) <= 1e-4f) r.zoom = 1;
    return r;
}
static bool nothingToFly(bool there) {
    if (there) return false;
    g_ui.moving = false;
    at<uint8_t>(kMoving) = 0;
    return true;
}
void flyLight(const Now& n, float dt, void (*f)(float, void*, void*)) {
    if (nothingToFly(n.setup && g_ui.sel < (int)n.setup->lights.size())) return;
    Light& l = n.setup->lights[g_ui.sel];
    Placed p = place(l, n.clip, n.t, n.cam);
    const Flown d = fly(n, dt, p.pos, f);
    if (length(d.by)) moveTo(l, p.pos + d.by, n.clip, n.t, n.cam);
    if (d.turn || d.tilt) {
        float pitch = 0, yaw = 0;
        anglesOf(p.dir, pitch, yaw);
        pointAt(l, dirOf(std::clamp(pitch + d.tilt, -89.f, 89.f), yaw + d.turn), n.clip, n.t, n.cam);
    }
    if (d.roll) l.roll = std::clamp(l.roll + d.roll, 0.f, 180.f);
    if (d.zoom != 1) {  // the wheel: a narrower or wider cone, or its reach
        if (l.type == 1) { l.outer = std::clamp(l.outer * d.zoom, 1.f, 90.f); l.inner = std::min(l.inner, l.outer); }
        else l.reach = std::clamp(l.reach * d.zoom, .25f, 50.f);
    }
    if (length(d.by) || d.turn || d.tilt || d.roll || d.zoom != 1) changed();
}
void flyObject(const Now& n, float dt, void (*f)(float, void*, void*)) {
    V3 fat, pos;
    Quat fq, q;
    if (nothingToFly(n.setup && g_ui.prop < (int)n.setup->props.size() && propFrame(n.setup->props[g_ui.prop], n, fq, fat))) return;
    Prop& p = n.setup->props[g_ui.prop];
    poseOf(p, fat, fq, pos, q);
    const Flown d = fly(n, dt, pos, f);
    if (!length(d.by) && !d.turn && !d.roll && d.zoom == 1) return;
    const float t = d.turn * kPi / 360, r = d.roll * kPi / 360;
    q = normalize(mul(mul({0, 0, std::sin(t), std::cos(t)}, q), {0, std::sin(r), 0, std::cos(r)}));  // upright it stays: the mouse only turns it
    setPose(p, pos + d.by, q, fat, fq);
    if (d.zoom != 1) p.scale = std::clamp(p.scale / d.zoom, .05f, 20.f);
    changed();
}
