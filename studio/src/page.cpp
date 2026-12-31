// The Studio tab, drawn with the editor's own rows, sliders and texts. The editor has four tabs and switches on their number;
// ours are its Export tab with other rows in it while g_ui.studio is on; g_ui.objects tells which of the two.
#include "studio.h"
#include <MinHook.h>
#include <intrin.h>
using namespace fork;

namespace {
using Str = std::string;
int (*g_tabBar)(float, bool, Str*, Str*);
void (*g_setTab)(int);
void* (*g_menu)(void*, Str*, float, float, float, int, bool, bool, bool);
int (*g_row)(void*, Str*, Str*, bool, const char*, uint32_t, bool, float, int);
void (*g_exportRows)(void*);
void (*g_fly)(float, void*, void*);
void (*g_text)(float, float, Str, uint32_t, float, int, float);

constexpr uint32_t kCycleBack = 0xD5AB8, kPageFrom = 0xD8B23, kPageTo = 0xD8E63;  // where the editor calls from
constexpr int kExport = 3;
uint32_t from(void* ret) { return uint32_t((uint8_t*)ret - mod); }
bool studio() { return g_ui.studio && at<int>(kTab) == kExport; }

// ---- tabs -------------------------------------------------------------------------------------------------
// places on the bar: camera, effects, clip, studio, objects, export
constexpr int kPlaces = 6;
int shownTab() { int t = at<int>(kTab); return t < kExport ? t : !g_ui.studio ? 5 : g_ui.objects ? 4 : 3; }
int realTab(int shown) { g_ui.studio = shown == 3 || shown == 4; g_ui.objects = shown == 4; return std::min(shown, kExport); }

int hkTabBar(float x, bool act, Str* title, Str* right) {
    static const char* const names[kPlaces] = {"CAMERA", "EFFECTS", "CLIP", "STUDIO", "OBJECTS", "EXPORT"};
    auto box = fn<void (*)(float, float, float, float, uint32_t)>(kBox);
    auto key = fn<void (*)(float, float, const char*, bool)>(kKeycap);
    auto width = fn<float (*)(Str*, float)>(kTextWidth);
    const float w = 536;
    const int now = shownTab();
    int hit = now;
    box(x, 18, w, 120, kPanel);
    const bool pad = fn<bool (*)()>(kPad)();
    key(x + 20, 32, pad ? "LB" : "Q", false);
    key(x + w - (pad ? 48 : 44), 32, pad ? "RB" : "E", false);
    const float room = w - 62 - 58;
    float size = 23, gap = 22, each[kPlaces], total = 0;
    for (int pass = 0; pass < 2; pass++) {  // as large as they all fit
        total = 0;
        for (int i = 0; i < kPlaces; i++) { Str n = names[i]; total += each[i] = width(&n, i == now ? size + 3 : size); }
        if (total + gap * (kPlaces - 1) <= room) break;
        float k = (room - (kPlaces - 1) * (gap = 12)) / total;
        if (k < 1) size = std::floor(size * k * 2) / 2 - 1;
    }
    gap = std::clamp((room - total) / (kPlaces - 1), 6.f, 28.f);
    float tx = x + 62;
    for (int i = 0; i < kPlaces; i++) {
        bool on = i == now, over = fn<bool (*)(float, float, float, float)>(kOver)(tx, 26, each[i], 40);
        g_text(tx, on ? 31.f : 33.f, names[i], on || over ? kAccent : kSoft, on ? size + 3 : size, 0, 0);
        if (on) box(tx, 62, each[i], 2, kAccent);
        if (over && act && fn<bool (*)(int, bool)>(kClicked)(0, false)) hit = i;
        tx += each[i] + gap;
    }
    g_text(x + 20, 80, studio() ? Str(g_ui.objects ? "Objects" : "Photo Studio") : *title, kWhite, 38, 0, 0);
    g_text(x + w - 20, 94, *right, kAccent, 21, 2, 230);
    fn<void (*)(float, float, float, float, uint32_t, uint32_t)>(kGradient)(x + 20, 126, 496, 2, kAccent, 0x00B48AFF);
    return hit == now ? at<int>(kTab) : realTab(hit);
}
void hkSetTab(int tab) {
    int now = at<int>(kTab);
    if (from(_ReturnAddress()) == kCycleBack) {  // Q and E: one step along the places
        int step = tab == ((now + 1) & 3) ? 1 : tab == ((now + 3) & 3) ? kPlaces - 1 : 0;
        if (step) tab = realTab((shownTab() + step) % kPlaces);
    } else if (tab != kExport) {
        g_ui.studio = false;
    }
    g_setTab(tab);
}

// ---- rows -------------------------------------------------------------------------------------------------
int act(void* m, const char* label, const Str& value, const char* tip, uint32_t col = 0, bool enabled = true) {
    Str l = label, v = value;
    return g_row(m, &l, &v, false, tip, col, enabled, -1, -1);
}
bool choice(void* m, const char* label, int& v, int n, const char* const* names, const char* tip) {
    return fn<bool (*)(void*, const char*, int*, int, const char* const*, const char*)>(kChoice)(m, label, &v, n, names, tip);
}
bool toggle(void* m, const char* label, bool& v, const char* tip) {
    static const char* const n[] = {"Off", "On"};
    int i = v;
    if (!choice(m, label, i, 2, n, tip)) return false;
    v = i != 0;
    return true;
}
bool slider(void* m, const char* label, float& v, float step, float lo, float hi, const char* fmt, const char* tip, float power = 1) {
    return fn<bool (*)(void*, const char*, float*, float, float, float, const char*, const char*, float)>(kSlider)(m, label, &v, step, lo, hi, fmt, tip, power);
}
bool who(void* m, const char* label, int& v, bool none, const char* noneName, const Clip* c, const char* tip) {  // one of the recorded
    int n = std::min(trackCount(c), 200), i = v + (none ? 1 : 0);
    std::vector<Str> s;
    if (none) s.push_back(noneName);
    for (int k = 0; k < n; k++) s.push_back(trackName(c, k));
    if (s.empty()) return false;
    std::vector<const char*> p;
    for (auto& x : s) p.push_back(x.c_str());
    if (!choice(m, label, i, (int)p.size(), p.data(), tip)) return false;
    v = i - (none ? 1 : 0);
    return true;
}

void lightRows(void* m, Setup& s) {
    const Clip* c = g_now.clip;
    const float t = g_now.t;
    const CamPose& cam = g_now.cam;
    int n = (int)s.lights.size();
    g_ui.sel = std::clamp(g_ui.sel, 0, std::max(0, n - 1));
    char b[64];
    snprintf(b, sizeof b, "%d of %d", n, kMaxLights);
    if (*lights::state()) act(m, "Lights are not available", "", lights::state(), 0, false);
    if (act(m, "Add Light", b, n < kMaxLights ? "Puts a light between the camera and what it looks at, pointed the same way." : "The game can show five lights at a time.", kAccent, n < kMaxLights) == 1) {
        V3 subject; Quat q;
        bool have = false;
        float best = .5f;
        V3 f = rotate(cam.q, {0, 1, 0});
        for (int i = 0; i < trackCount(c); i++) {  // the recorded one nearest the middle of the picture
            V3 p;
            if (!track(c, i, t, p, q)) continue;
            V3 d = p - cam.pos;
            float away = length(d), off = away > .5f && away < 40 ? 1 - dot(d, f) / away + away * .002f : 1;
            if (off < best) { best = off; subject = p; have = true; }
        }
        s.lights.push_back(newLight(cam, subject, have));
        g_ui.sel = n++;
        changed();
    }
    if (n) {
        std::vector<Str> name;
        for (int i = 0; i < n; i++) { snprintf(b, sizeof b, "%d  %s", i + 1, kPresets[s.lights[i].preset].name); name.push_back(b); }
        std::vector<const char*> p;
        for (auto& x : name) p.push_back(x.c_str());
        choice(m, "Light", g_ui.sel, n, p.data(), "The light the rows below are about. You can also click one in the picture.");
        Light& l = s.lights[g_ui.sel];
        bool did = false;
        if (act(m, "Move Light", "", "Fly the light like the camera: W A S D, Q E up and down, mouse to turn it, Z C to roll. Enter when done. In the picture you can also drag its arrows and its aim.", kAccent) == 1) {
            g_ui.moving = true;
            at<uint8_t>(kMoving) = 1;
        }
        if (act(m, "Light from Camera", "", "Puts the light where the camera is, pointing where it looks.") == 1) {
            moveTo(l, cam.pos, c, t, cam);
            pointAt(l, rotate(cam.q, {0, 1, 0}), c, t, cam);
            did = true;
        }
        did |= toggle(m, "Visible", l.on, "Turns this light on or off.");
        const char* pn[6];
        for (int i = 0; i < 6; i++) pn[i] = kPresets[i].name;
        if (int v = l.preset; choice(m, "Preset", v, 6, pn, "Photo Studio's kinds of light. Changing it sets shape, reach and colour again.")) { applyPreset(l, v); did = true; }
        did |= slider(m, "Intensity", l.level, 1, 0, 100, "%.0f", "How bright the light is.");
        did |= slider(m, "Falloff", l.reach, .25f, .25f, 50, "%.2f m", "How far the light reaches.", 2);
        bool col = slider(m, "Hue", l.hue, 5, 0, 360, "%.0f\xC2\xB0", "The colour. Shows once there is some saturation.");
        if (slider(m, "Saturation", l.sat, .05f, 0, 1, "%.2f", "How strong the colour is.")) col = true;
        if (slider(m, "Brightness", l.val, .05f, 0, 1, "%.2f", "How bright the colour is.")) col = true;
        if (col) l.colour = did = true;
        static const char* const types[] = {"Point", "Spot", "Area", "Rectangle"};
        if (choice(m, "Type", l.type, 4, types, "Point shines all around, spot in a cone, area and rectangle from a surface.")) {
            if (l.type == 1) l.inner = 30, l.outer = 60;  // as Photo Studio starts each
            if (l.type == 2) l.w = l.h = .1f;
            if (l.type == 3) l.w = l.h = 1, l.rectH = 90, l.rectV = 0;
            did = true;
        }
        if (l.type == 1) {
            if (slider(m, "Inner Angle", l.inner, 1, 0, 90, "%.0f\xC2\xB0", "The part of the cone at full brightness.")) l.outer = std::max(l.outer, l.inner), did = true;
            if (slider(m, "Outer Angle", l.outer, 1, 0, 90, "%.0f\xC2\xB0", "Where the cone ends.")) l.inner = std::min(l.inner, l.outer), did = true;
        }
        if (l.type == 3) {
            did |= slider(m, "Horizontal Angle", l.rectH, 1, 0, 90, "%.0f\xC2\xB0", "How far it opens to the sides.");
            did |= slider(m, "Vertical Angle", l.rectV, 1, 0, 90, "%.0f\xC2\xB0", "How far it opens up and down.");
        }
        did |= slider(m, l.type == 3 ? "Width" : "Area Size", l.w, .05f, .01f, 5, "%.2f m", "The size of the lamp. Larger gives softer shadows.", 2);
        if (l.type == 3) did |= slider(m, "Height", l.h, .05f, .01f, 5, "%.2f m", "The height of the lamp.", 2);
        else l.h = l.w;
        did |= slider(m, "Rotation", l.roll, 5, 0, 180, "%.0f\xC2\xB0", "Turns the light about the way it points.");
        static const char* const rides[] = {"World", "Attached", "Camera"};
        if (int v = (int)l.ride; choice(m, "Follows", v, 3, rides, "World: stays put. Attached: moves with a recorded person or vehicle. Camera: moves with the camera.")) {
            setRide(l, Ride(v), std::clamp(l.target, 0, std::max(0, trackCount(c) - 1)), c, t, cam);
            did = true;
        }
        if (l.ride == Ride::Attached)
            if (int v = l.target; who(m, "Attached To", v, false, "", c, "Who or what the light moves with.")) { setRide(l, Ride::Attached, v, c, t, cam); did = true; }
        did |= who(m, "Point At", l.aim, true, "Own direction", c, "Keeps the light pointed at a recorded person or vehicle while they move.");
        if (act(m, "Duplicate Light", "", "A second one just like it, a little to the side.", 0, n < kMaxLights) == 1) {
            Light d = l;
            moveTo(d, place(l, c, t, cam).pos + rotate(cam.q, {.4f, 0, 0}), c, t, cam);
            s.lights.push_back(d);
            g_ui.sel = n;
            did = true;
        } else if (act(m, "Delete Light", "", "Takes this light away.", 0xFF6A6AFF) == 1) {
            s.lights.erase(s.lights.begin() + g_ui.sel);
            did = true;
        }
        if (did) changed();
    }
    Fx& x = s.fx;
    bool dim = slider(m, "World Light", x.world, .05f, 0, 1, "%.2f", "Sky, sun, buildings and signs. At 0 only street lights, vehicles and your own lights are left.");
    dim |= slider(m, "Street Lights", x.streets, .05f, 0, 1, "%.2f", "The lamps along the streets.");
    dim |= slider(m, "Vehicle Lights", x.vehicles, .05f, 0, 1, "%.2f", "Headlights and the other lights of vehicles.");
    static const char* const flash[] = {"Auto", "On", "Off"};
    dim |= choice(m, "Police Lights", x.sirens, 3, flash, "Flashing lights of police, ambulances and fire engines. Clips don't record them: Auto turns them on for those that drive.");
    if (dim) changed();
    static const char* const gs[] = {"Off", "Chosen light", "All lights"};
    choice(m, "Guides", g_ui.guides, 3, gs, "Lines for each light's cone, direction and reach. Never in an export.");
    toggle(m, "Lamp", g_ui.lamp, "The game's own lamp model where the chosen light is. Never in an export.");
}

void cameraRows(void* m, Setup& s) {
    Fx& x = s.fx;
    bool did = toggle(m, "Depth of Field", x.dof, "Blurs what is in front of and behind the focus.");
    if (x.dof) {
        did |= who(m, "Focus On", x.focusOn, true, "Distance", g_now.clip, "Keeps a recorded person or vehicle in focus while they move.");
        if (x.focusOn < 0) {
            static char b[64];  // drawn after this returns
            float n, f;
            effects::sharpRange(x, g_now.cam.fov, x.focus, n, f);
            snprintf(b, sizeof b, f < 0 ? "Sharp from %.1f m on." : "Sharp from %.1f to %.1f m.", n, f);
            did |= slider(m, "Focus Distance", x.focus, .1f, .2f, 200, "%.1f m", b, 3);
        }
        float stop = effects::fNumber(x.aperture);
        if (slider(m, "Aperture", stop, .2f, 1.4f, 22, "f/%.1f", "A low number blurs more.", 2)) { x.aperture = std::log(stop / 1.4f) / std::log(22 / 1.4f); did = true; }
        toggle(m, "Focus Guide", g_ui.focusGuide, "Shows what is in and out of focus. Never in an export.");
    }
    did |= slider(m, "Camera Exposure", x.ev, .1f, -12, 4, "%+.1f EV", "The camera's exposure, in stops: each one doubles or halves the light.");
    if (std::abs(x.ev) < .04f) x.ev = 0;
    did |= slider(m, "Shutter", x.shutter, .05f, 0, 1, "%.2f", "Motion blur from the game's camera.");
    static const char* const grids[] = {"Off", "Thirds", "Quarters", "Centre", "Diagonals"};
    choice(m, "Grid", g_ui.grid, 5, grids, "Lines to compose by. Never in an export.");
    static const char* const frames[] = {"Off", "1:1", "4:5", "4:3", "3:2", "16:9", "1.85:1", "2.39:1", "9:16"};
    choice(m, "Frame Guide", g_ui.frame, 9, frames, "Shows the edges of another picture shape. Never in an export; for real bars use Cinema Bars under Effects.");
    if (did) changed();
}

void pictureRows(void* m, Setup& s) {
    Fx& x = s.fx;
    bool did = choice(m, "Filter", x.filter, 11, effects::kFilters, "Photo Studio's filters.");
    if (x.filter) did |= slider(m, "Filter Intensity", x.filterAmount, .05f, 0, 1, "%.2f", "How much of the filter.");
    struct R { const char* name; float Fx::*v; float lo; const char* tip; };
    static const R rows[] = {
        {"Exposure", &Fx::exposure, -1, "Darker or lighter. The camera's own, in stops, is on the Camera page."}, {"Contrast", &Fx::contrast, -1, "The step between dark and light."},
        {"Saturation", &Fx::saturation, -1, "All the way down is black and white."}, {"Gamma", &Fx::gamma, -1, "The middle tones."},
        {"Shadows", &Fx::shadows, -1, "The dark parts."}, {"Highlights", &Fx::highlights, -1, "The light parts."},
        {"Temperature", &Fx::temperature, -1, "Cooler or warmer."}, {"Tint", &Fx::tint, -1, "Greener or pinker."},
        {"Vignette", &Fx::vignette, 0, "Darker corners."}, {"Grain", &Fx::grain, 0, "Film grain."}, {"Bloom", &Fx::bloom, 0, "Glow around bright things."},
        {"Lens Flare", &Fx::flare, 0, "Flares from bright lights."}, {"Chromatic Aberration", &Fx::chroma, 0, "Colour fringes towards the edges."}};
    for (auto& r : rows) {
        bool ch = slider(m, r.name, x.*r.v, .05f, r.lo, 1, "%.2f", r.tip);
        if (std::abs(x.*r.v) < .004f) x.*r.v = 0;
        did |= ch;
    }
    did |= slider(m, "Sharpness", x.sharpness, .05f, 0, 1, "%.2f", "How crisp the picture is.");
    did |= toggle(m, "Mirror", x.mirror, "Flips the picture left to right.");
    if (act(m, "Reset Picture", "", "Back to the game's own picture.") == 1) {
        Fx f;
        f.dof = x.dof; f.focusOn = x.focusOn; f.focus = x.focus; f.aperture = x.aperture; f.shutter = x.shutter; f.ev = x.ev;
        f.world = x.world; f.streets = x.streets; f.vehicles = x.vehicles; f.sirens = x.sirens;
        x = f;
        did = true;
    }
    if (did) changed();
}

void page(void* m) {
    Lock l(g_lock);
    if (!g_now.setup) { act(m, "Loading...", "", "", 0, false); return; }
    static const char* const pages[] = {"Lights", "Camera", "Picture"};
    Setup& s = *g_now.setup;
    if (g_ui.objects) return objectRows({m}, s);
    choice(m, "Page", g_ui.page, 3, pages, "Photo Studio's three parts.");
    if (g_ui.page == 0) lightRows(m, s);
    else if (g_ui.page == 1) cameraRows(m, s);
    else pictureRows(m, s);
    if (g_setups.size() > 1 && act(m, "Use for All Clips", "", "Gives every clip of the project this clip's studio settings.") == 1) {
        for (auto& o : g_setups) if (&o != &s) { o.lights = s.lights; o.fx = s.fx; }
        changed();
    }
}

// ---- the Export tab's own content, set aside ----------------------------------------------------------------
int hkRow(void* m, Str* label, Str* value, bool adjust, const char* tip, uint32_t col, bool enabled, float s, int last) {
    uint32_t r = from(_ReturnAddress());
    if (r > kPageFrom && r < kPageTo && studio()) return 0;
    return g_row(m, label, value, adjust, tip, col, enabled, s, last);
}
void hkExportRows(void* m) { if (studio()) page(m); else g_exportRows(m); }
void* hkMenu(void* self, Str* id, float x, float y, float w, int rows, bool act, bool tiles, bool z) {
    uint32_t r = from(_ReturnAddress());
    projectShown();
    if (r > kPageFrom && r < kPageTo && studio()) {  // the row and scroll are kept by name
        static const char* const ids[] = {"studiolights", "studiocamera", "studiopicture"};
        Str own = g_ui.objects ? objectMenu() : ids[std::clamp(g_ui.page, 0, 2)];
        return g_menu(self, &own, x, y, w, rows, act, tiles, z);
    }
    return g_menu(self, id, x, y, w, rows, act, tiles, z);
}
// Called once a frame on every tab, before anything is drawn, with the clip at hand.
void hkFly(float dt, void* entry, void* clip) {
    Lock l(g_lock);
    g_now.entry = (Entry*)entry;
    g_now.clip = (const Clip*)clip;
    g_now.cam = at<CamPose>(kCam);
    g_now.t = at<float>(kPlayhead);
    g_now.setup = setupOf(g_now.entry);
#ifdef STUDIO_DEV
    devFrame(true);
#endif
    if (!studio()) g_ui.moving = false;
    if (g_ui.moving) (g_ui.objects ? flyObject : flyLight)(g_now, dt, g_fly);
    else g_fly(dt, entry, clip);
    if (studio() && !at<uint8_t>(kHideUi)) drawGuides(g_now);
}
void hkText(float x, float y, Str s, uint32_t col, float size, int align, float maxw) {
    if (g_ui.moving && s == "MOVING THE CAMERA") s = g_ui.objects ? "MOVING THE OBJECT" : "MOVING THE LIGHT";
    g_text(x, y, std::move(s), col, size, align, maxw);
}
template <class F> bool hook(uint32_t rva, F* f, F** orig) {
    return MH_CreateHook(mod + rva, (void*)f, (void**)orig) == MH_OK && MH_EnableHook(mod + rva) == MH_OK;
}
}  // namespace

int Rows::act(const char* l, const Str& v, const char* tip, uint32_t col, bool enabled) { return ::act(m, l, v, tip, col, enabled); }
bool Rows::choice(const char* l, int& v, int n, const char* const* names, const char* tip) { return ::choice(m, l, v, n, names, tip); }
bool Rows::toggle(const char* l, bool& v, const char* tip) { return ::toggle(m, l, v, tip); }
bool Rows::slider(const char* l, float& v, float step, float lo, float hi, const char* fmt, const char* tip, float power) { return ::slider(m, l, v, step, lo, hi, fmt, tip, power); }
bool Rows::who(const char* l, int& v, const Clip* c, const char* tip) { return ::who(m, l, v, false, "", c, tip); }
#ifdef STUDIO_DEV
Str g_devAnswer;  // stands in the box when it opens
#endif
void ask(const Str& title, const Str& given, std::function<void(const Str&)> done) {
    Str text = given;
#ifdef STUDIO_DEV
    if (!g_devAnswer.empty()) text.swap(g_devAnswer);
#endif
    fn<void (*)(const Str&, const Str&, std::function<void(const Str&)>)>(kAsk)(title, text, std::move(done));
}

bool installPage() {  // the tab bar last: it is what makes the tab reachable
    return hook(kText, &hkText, &g_text) && hook(kRow, &hkRow, &g_row) && hook(kMenu, &hkMenu, &g_menu) && hook(kExportRows, &hkExportRows, &g_exportRows) &&
           hook(kFly, &hkFly, &g_fly) && hook(kSetTab, &hkSetTab, &g_setTab) && hook(kTabBar, &hkTabBar, &g_tabBar);
}
