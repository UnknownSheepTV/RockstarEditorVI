// Photo Studio's lights are the game's own "managed lights". Asking for them starts photo mode on the next frame, which
// pauses the game and the editor with it; the lights themselves need none of that. So that one step is replaced, for our
// request only, by the part of it that is about lights. How that works, and how the object the lights hang on is kept
// alive, comes from ViceEditor by crxhvrd (MIT, see THIRD_PARTY.md).
#include "studio.h"
#include "game.h"
#include <MinHook.h>
#include <intrin.h>
using namespace game;

// ---- where a light is -------------------------------------------------------------------------------------
bool frameOf(Ride ride, int target, const fork::Clip* clip, float t, const fork::CamPose& cam, V3& at, Quat& q) {
    at = {}; q = {};
    if (ride == Ride::Camera) { at = cam.pos; q = cam.q; return true; }
    return ride == Ride::World || fork::track(clip, target, t, at, q);
}
static bool aimPoint(int i, const fork::Clip* clip, float t, V3& p) {
    Quat q;
    if (i < 0 || !fork::track(clip, i, t, p, q)) return false;
    if (!fork::trackIsVehicle(clip, i)) p.z += .35f;  // chest height
    return true;
}
Placed place(const Light& l, const fork::Clip* clip, float t, const fork::CamPose& cam) {
    Placed r;
    V3 at, target;
    Quat q;
    r.there = frameOf(l.ride, l.target, clip, t, cam, at, q);
    r.pos = at + rotate(q, l.pos);
    r.dir = rotate(q, dirOf(l.pitch, l.yaw));
    if (aimPoint(l.aim, clip, t, target) && length(target - r.pos) > .01f) r.dir = normalize(target - r.pos);
    V3 right = std::abs(r.dir.x) + std::abs(r.dir.y) > 1e-3f ? normalize(V3{r.dir.y, -r.dir.x, 0}) : V3{1, 0, 0};
    V3 up = cross(right, r.dir);
    float a = (l.roll - 90) * kPi / 180;
    r.right = right * std::cos(a) + up * std::sin(a);
    r.up = up * std::cos(a) - right * std::sin(a);
    return r;
}
void moveTo(Light& l, V3 world, const fork::Clip* clip, float t, const fork::CamPose& cam) {
    V3 at; Quat q;
    if (frameOf(l.ride, l.target, clip, t, cam, at, q)) l.pos = rotate(conj(q), world - at);
}
void pointAt(Light& l, V3 dir, const fork::Clip* clip, float t, const fork::CamPose& cam) {
    V3 at; Quat q;
    l.aim = -1;
    if (frameOf(l.ride, l.target, clip, t, cam, at, q)) anglesOf(rotate(conj(q), dir), l.pitch, l.yaw);
}
void setRide(Light& l, Ride r, int target, const fork::Clip* clip, float t, const fork::CamPose& cam) {
    Placed was = place(l, clip, t, cam);
    int aim = l.aim;
    l.ride = r; l.target = target;
    moveTo(l, was.pos, clip, t, cam);
    pointAt(l, was.dir, clip, t, cam);
    l.aim = aim;
}
// Photo Studio's Add Light puts it straight ahead, where its own cone hides it: here it goes a little up and to the side
// of the way to the subject, pointed at it. With nothing there: a little ahead of the camera, the way it looks.
Light newLight(const fork::CamPose& cam, V3 subject, bool have) {
    Light l;
    applyPreset(l, 0);
    V3 f = rotate(cam.q, {0, 1, 0}), to = subject - cam.pos;
    float d = length(to);
    if (have && d > .5f && dot(to, f) / d > .5f) {
        float near_ = std::min(d * .5f, 4.f);
        l.pos = subject - to * (near_ / d) + rotate(cam.q, {near_ * .6f, 0, 0});
        l.pos.z += std::max(.5f, near_ * .5f);
        f = subject - l.pos;
    } else {
        l.pos = cam.pos + f * 2 + rotate(cam.q, {.6f, 0, .3f});
    }
    anglesOf(f, l.pitch, l.yaw);
    return l;
}

namespace lights {
// ---- the game's functions (1.0.2.1), each checked against its first bytes
struct Bytes { uint32_t rva; uint8_t b[16]; };
constexpr Bytes kBegin{0x02361930, {0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE, 0xC7, 0x01, 0x02, 0, 0, 0, 0xE8, 0x2D}};
constexpr Bytes kPresetsFn{0x02361A20, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x48}};
constexpr Bytes kIsPhoto{0x04EEC1E0, {0x83, 0xF9, 0x02, 0x0F, 0x94, 0xC0, 0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC}};
constexpr Bytes kLampAsks{0x017BE125, {0xE8, 0xB6, 0xE0, 0x72, 0x03, 0x88, 0x44, 0x24, 0x6B, 0xE8, 0x3D, 0x56, 0xE7, 0xFE, 0x84, 0xC0}};
constexpr Bytes kAttach{0x02361D60, {0x55, 0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x48, 0x48, 0x8D, 0x6C, 0x24}};
constexpr Bytes kDelete{0x035C4BA0, {0x81, 0xF9, 0xFF, 0xFF, 0x01, 0, 0x74, 0x46, 0x48, 0x8B, 0x15, 0x39, 0x97, 0x5F, 0x07, 0x89}};
constexpr Bytes kRecord{0x05162130, {0xB8, 0x11, 0x05, 0, 0, 0x48, 0x8D, 0x15, 0x74, 0xD2, 0xA5, 0x05, 0xC4, 0xE2, 0x78, 0xF7}};
constexpr Bytes kRebuild{0x035C9E90, {0x56, 0x48, 0x83, 0xEC, 0x20, 0x31, 0xD2, 0x48, 0x89, 0xCE, 0xE8, 0x01, 0x7B, 0x94, 0xFD, 0x8B}};
constexpr Bytes kUpdate{0x02361430, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x78}};
constexpr uint32_t kManager = 0x0A02D000, kLitAsks = 0x02362133, kObjects = 0x0ABBE2E8;
constexpr unsigned kNoHolder = 0x1FFFF;

using ManagerFn = void (*)(int32_t*);
using IsPhotoFn = bool (*)(int);
static ManagerFn g_begin, g_presets;
static IsPhotoFn g_isPhoto;
static std::atomic<bool> g_asked, g_live, g_lampOn;
static uintptr_t g_lampBack, g_litBack;
static bool g_ok;
static const char* g_state = "";
const char* state() { return g_state; }

static bool same(const Bytes& f) {
    uint8_t b[16];
    if (safeRead(base + f.rva, b, 16) && !memcmp(b, f.b, 16)) return true;
    logf("lights: the function at +0x%X is not the one known", f.rva);
    return false;
}
static void hkBegin(int32_t* m) {
    if (!g_asked.exchange(false)) return g_begin(m);  // the real Photo Studio
    *m = 0;
    g_presets(m);
    g_live = true;
}
// "Is this photo mode?" is asked from all over the game. Only two askers hear yes: the one lighting people, and the one drawing the lamp.
static bool hkIsPhoto(int state) {
    if (state == 2) return true;
    if (!g_live.load(std::memory_order_relaxed)) return false;
    uintptr_t r = (uintptr_t)_ReturnAddress();
    return r == g_litBack || (r == g_lampBack && g_lampOn.load(std::memory_order_relaxed));
}
bool install() {
    for (auto* f : {&kBegin, &kPresetsFn, &kIsPhoto, &kLampAsks, &kAttach, &kDelete, &kRecord, &kRebuild, &kUpdate})
        if (!same(*f)) { g_state = "This game version isn't the one the lights are made for"; return false; }
    g_presets = (ManagerFn)(base + kPresetsFn.rva);
    g_lampBack = (uintptr_t)base + kLampAsks.rva + 5;
    g_litBack = (uintptr_t)base + kLitAsks;
    g_ok = MH_CreateHook(base + kBegin.rva, &hkBegin, (void**)&g_begin) == MH_OK && MH_EnableHook(base + kBegin.rva) == MH_OK &&
           MH_CreateHook(base + kIsPhoto.rva, &hkIsPhoto, (void**)&g_isPhoto) == MH_OK && MH_EnableHook(base + kIsPhoto.rva) == MH_OK;
    if (!g_ok) g_state = "The game's lights can't be reached";
    logf("lights: %s", g_ok ? "ready, photo mode is kept out" : g_state);
    return g_ok;
}

// ---- the object they hang on ------------------------------------------------------------------------------
static uint8_t* holderAt(unsigned handle) {  // callers guard
    auto pool = *(const uint8_t**)(base + kObjects);
    unsigned slot = handle & kNoHolder;
    if (!pool || slot == kNoHolder || slot >= *(const unsigned*)(pool + 12)) return nullptr;
    unsigned entry = (*(const unsigned**)(pool + 0x28))[slot], used = *(const unsigned*)(pool + 0x30);
    if ((entry & used) != used || (entry & 0x7FE0000u) != (handle & 0xFFFE0000u)) return nullptr;
    auto first = *(uint8_t**)pool;
    return first ? first + uint64_t(slot) * *(const unsigned*)(pool + 8) : nullptr;
}
const void* holder() {
    __try {
        auto m = *(uint8_t**)(base + kManager);
        return m ? holderAt(*(unsigned*)(m + 0x48)) : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
static bool holderPos(V3& p) {
    __try {
        auto m = *(uint8_t**)(base + kManager);
        auto o = m ? holderAt(*(unsigned*)(m + 0x48)) : nullptr;
        if (!o) return false;
        auto f = (const float*)(o + 0x70);
        auto cell = (const int16_t*)(o + 0x7C);
        p.x = f[0] + cell[0] * 32.f; p.y = f[1] + cell[1] * 32.f; p.z = f[2];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// The object owns what the manager knows of each light: when it goes, that is freed and the game soon gives the memory to a
// light of its own, while the manager still points there. Writing to it then takes the cone from that other light and
// crashes the game. So whenever the object is gone, the manager lets go of all of it and describes its lights anew.
static bool renew() {
    __try {
        auto m = *(uint8_t**)(base + kManager);
        unsigned n = m ? *(unsigned*)(m + 0x24) : 0;
        auto l = m ? *(uint8_t**)(m + 0x28) : nullptr;
        if (!n || n > 16 || !l || holderAt(*(unsigned*)(m + 0x48))) return false;
        if (*(unsigned*)(m + 0x48) == kNoHolder) return false;  // done already
        *(unsigned*)(m + 0x48) = kNoHolder;
        for (unsigned i = 0; i < n; i++) {
            *(uint64_t*)(l + i * 0x90 + 0x88) = 0;
            l[i * 0x90 + 0x80] = l[i * 0x90 + 0x81] = 1;
        }
        ((ManagerFn)(base + kUpdate.rva))((int32_t*)m);  // makes new ones where there are none
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool attachAgain() {
    __try {
        auto m = *(uint8_t**)(base + kManager);
        unsigned n = m ? *(unsigned*)(m + 0x24) : 0;
        auto l = m ? *(uint8_t**)(m + 0x28) : nullptr;
        if (!n || n > 16 || !l) return false;
        for (unsigned i = 0; i < n; i++)
            if (!*(uint64_t*)(l + i * 0x90 + 0x88)) return false;  // not described yet
        unsigned& h = *(unsigned*)(m + 0x48);
        if (holderAt(h)) {
            ((void (*)(unsigned))(base + kDelete.rva))(h);
            h = kNoHolder - 1;  // no object has it: gone
            if (!renew()) return false;
        }
        h = kNoHolder;
        ((ManagerFn)(base + kAttach.rva))((int32_t*)m);
        for (unsigned i = 0; i < n; i++) l[i * 0x90 + 0x80] = l[i * 0x90 + 0x81] = 1;  // told from the object's place: work them out again
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static int builtState() {  // 1 every light is built and in the world, 0 not, -1 can't tell
    __try {
        auto m = *(uint8_t**)(base + kManager);
        auto o = m ? holderAt(*(unsigned*)(m + 0x48)) : nullptr;
        if (!o) return -1;
        auto rec = ((uint8_t * (*)(unsigned))(base + kRecord.rva))(*(unsigned*)(o + 0x9C));
        if (!rec) return -1;
        unsigned n = *(unsigned*)(rec + 0x2C), placed = 0;
        auto l = *(uint8_t***)(rec + 0x30);
        for (unsigned i = 0; l && i < n && i < 16; i++) placed += (*(unsigned*)(l[i] + 0xA4) & 0xFFFE) != 0x7FFE;
        return n && placed == n;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
static bool rebuild() {
    __try {
        auto m = *(uint8_t**)(base + kManager);
        auto o = m ? holderAt(*(unsigned*)(m + 0x48)) : nullptr;
        auto rec = o ? ((uint8_t * (*)(unsigned))(base + kRecord.rva))(*(unsigned*)(o + 0x9C)) : nullptr;
        if (!rec) return false;
        rec[0x59] |= 2;
        ((void (*)(uint8_t*))(base + kRebuild.rva))(o);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// Working out what each light gives is a step of the game's own loop, and the editor holds that loop still: what is left
// undone since the last frame is done here, on the thread the game does it on.
static bool update() {
    __try {
        auto m = *(uint8_t**)(base + kManager);
        unsigned n = m ? *(unsigned*)(m + 0x24) : 0;
        auto l = m ? *(uint8_t**)(m + 0x28) : nullptr;
        bool due = false;
        for (unsigned i = 0; l && i < n && i < 16; i++) due |= l[i * 0x90 + 0x80] || l[i * 0x90 + 0x81];
        if (due) ((ManagerFn)(base + kUpdate.rva))((int32_t*)m);
        return due;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
#ifdef STUDIO_DEV
bool devSlow;                       // the waits there were before, to compare with
int devShown, devDark, devMade, devMended;
float devFar = 100;
#else
constexpr bool devSlow = false;
constexpr float devFar = 100;
#endif
static bool keepHolder(V3 near_) {  // the game never moves it, nor makes it again once it is gone
    static double next;
    V3 p;
    bool there = holderPos(p);
    if ((there && length(p - near_) < devFar) || nowSec() < next) return false;
    bool done = attachAgain();
    // At once whenever the picture jumps, or the light is missing from it. Only when it didn't help is there a wait.
    if (devSlow || !done || !holderPos(p) || length(p - near_) >= devFar) next = nowSec() + .5;
#ifdef STUDIO_DEV
    devMade++;
#endif
    static int told;
    if (told++ < 20) logf("lights: what they hang on was %s; %s", there ? "far away" : "gone", done ? "made again here" : "not made again yet");
    return done;
}
// The object is there but the game built no light for it: it does so only for what it has marked as near, and it is late
// with that, or never does it, after the picture jumped. Done here in the same frame, so none is shown without the light.
static bool mend(bool wanted) {
    static double since, next;
    double now = nowSec();
    if (!wanted || builtState() != 0) { since = 0; return false; }
    if (!since) since = now;
    if ((devSlow && now - since < .7) || now < next) return false;
    bool done = rebuild(), built = builtState() == 1;
    next = devSlow ? now + 2 : built ? 0 : now + .1;
#ifdef STUDIO_DEV
    devMended++;
#endif
    static int told;
    if (told++ < 20) logf("lights: none were built; %s", built ? "built now" : done ? "asked the game to build them" : "the game couldn't");
    return done;
}

// ---- natives ----------------------------------------------------------------------------------------------
enum : uint64_t {
    ENABLE_PED = 0xC69645F312B47851, DISABLE_PED = 0xE9017602FFA7F6F6, ACTIVATE = 0x8A1A5522F534D835, ADD = 0x11368BCD95E31E73,
    REMOVE = 0xF29380B47E3A6801, PRESET_COUNT = 0x93E605BB2CA1AE3F, PRESET_MAX = 0xF4B208C4B724634B, PRESET = 0x0321DB0FF7E8A7FE,
    POS = 0x6DE1B7DFF88BCCBE, DIR = 0xC0BACCE30B51C3D2, TANGENT = 0x36689205015F57C6, COLOUR = 0x35C71FAC24C9D519,
    INTENSITY = 0x30C8ED8D2018A988, FALLOFF = 0x7EB0DE33FDE2E64E,
    VISIBLE = 0xE998671F8936516F, PRESET_CURVE = 0x97A19F4DC914609B, AREA_SCALED = 0xE3CE3A8A20411C7B, AREA_H = 0x96E1A749575028DD,
    AREA_W = 0xF01696A418381024, EASING = 0x1D77FD96640D7676, TYPE = 0x878AF648126F5AA0, INNER = 0x58ED5B3D7759DB80, OUTER = 0x7F915646B0FA53CA,
    RECT_LEFT = 0x68AB1A770D784686, RECT_RIGHT = 0xBC6DD5B70B37AD93, RECT_BOTTOM = 0x83F2E001054E1B01, RECT_TOP = 0xDCB62106D19F9F6E,
    EDITING = 0x6FA839AEDCE7E1F0, PICKED = 0x52D6F505B13A14A4, PLAYER_PED = 0x6471F11FF69D8A77,
};
struct Made { int id; int preset = -1; bool colour = false; int on = -1; float sent[24]; };
static std::vector<Made> g_made;
static bool g_up, g_inUse;
static double g_since;
static Ent g_ped;
static int g_lampId = -1;

static bool news(Made& m, int at, float v) {  // every setter has the game lay the lights out again: only what is new is sent
    if (std::abs(m.sent[at] - v) <= 1e-4f) return false;
    m.sent[at] = v;
    return true;
}
static bool news(Made& m, int at, V3 v) { bool a = news(m, at, v.x), b = news(m, at + 1, v.y), c = news(m, at + 2, v.z); return a || b || c; }
static void forget(Made& m) { m.on = -1; for (float& f : m.sent) f = 1e30f; }

static bool usable() {  // brought up over a few frames; reading a preset before they are there crashes the game
    if (g_inUse) return true;
    if (!g_ok) return false;
    if (!g_up) {
        logf("lights: asking the game for them");
        g_up = true; g_since = 0;
        g_live = false; g_asked = true;
        call(ACTIVATE);
        return false;
    }
    if (!g_live || call<int>(PRESET_COUNT) <= 0) return false;
    if (!g_since) { g_since = nowSec(); return false; }
    if (nowSec() - g_since < .5) return false;
    g_ped = call<Ent>(PLAYER_PED);
    call(ENABLE_PED, g_ped);
    logf("lights: in use, %d presets", call<int>(PRESET_COUNT));
    return g_inUse = true;
}
static void showLamp(int id) {
    if (id == g_lampId) return;
    if ((id >= 0) != (g_lampId >= 0)) { call(EDITING, id >= 0); g_lampOn = id >= 0; }
    call(PICKED, id);
    g_lampId = id;
}
void clear() {
    if (!g_up) return;
    showLamp(-1);
    for (auto& m : g_made) call(REMOVE, m.id);
    renew();
    if (!g_made.empty()) update();  // a removed light is only marked: it shines on until this
    g_made.clear();
    if (g_inUse) call(DISABLE_PED, g_ped);
    g_live = false;  // a request still waiting stays ours, so it can't start photo mode later
    g_up = g_inUse = false;
    logf("lights: done with");
}
void apply(const Setup& s, const fork::Clip* clip, float t, const fork::CamPose& cam, int lamp) {
    if (s.lights.empty() && !g_up) return;
    if (!usable()) return;
    renew();  // before anything is added to or worked out for what is there
    const int presets = call<int>(PRESET_COUNT);
    const size_t want = std::min<size_t>(s.lights.size(), kMaxLights);
    while (g_made.size() > want) {
        if (g_made.back().id == g_lampId) showLamp(-1);
        call(REMOVE, g_made.back().id);
        g_made.pop_back();
        if (g_made.empty()) update();  // a removed light is only marked: it shines on until this
    }
    while (g_made.size() < want) {
        Made m;
        forget(m);
        m.id = call<int>(ADD);
        g_made.push_back(m);
        logf("lights: light %d added", m.id);
    }
    if (g_made.empty()) return;
#ifdef STUDIO_DEV
    devShown++;
    if (g_made[0].on == 1 && builtState() != 1) devDark++;  // what the last frame was shown with
#endif
    if (keepHolder(cam.pos)) for (auto& m : g_made) forget(m);
    bool any = false;
    for (size_t i = 0; i < want; i++) {
        const Light& l = s.lights[i];
        Made& m = g_made[i];
        const int preset = std::min(l.preset, presets - 1);
        if (m.preset != preset || (m.colour && !l.colour)) {  // the preset brings its own back
            call(PRESET, m.id, preset);
            forget(m);
            m.preset = preset; m.colour = false;
        }
        Placed p = place(l, clip, t, cam);
        const bool on = l.on && p.there;
        if (m.on != (int)on) { call(VISIBLE, m.id, on); m.on = on; }
        if (!on) continue;
        any = true;
        if (news(m, 0, p.pos)) call(POS, m.id, p.pos);
        if (news(m, 3, p.dir)) call(DIR, m.id, p.dir);
        if (news(m, 6, p.right)) call(TANGENT, m.id, p.right);
        const float rad = kPi / 180;
        if (news(m, 9, float(l.type))) call(TYPE, m.id, l.type);
        if (l.type == 1) {
            if (news(m, 10, std::min(l.inner, l.outer))) call(INNER, m.id, std::min(l.inner, l.outer) * rad);
            if (news(m, 11, l.outer)) call(OUTER, m.id, l.outer * rad);
        }
        if (news(m, 12, l.w)) call(AREA_W, m.id, l.w);
        if (news(m, 13, l.h)) call(AREA_H, m.id, l.h);
        if (l.type == 3) {
            if (news(m, 14, l.rectH)) { call(RECT_LEFT, m.id, l.rectH * rad); call(RECT_RIGHT, m.id, l.rectH * rad); }
            if (news(m, 15, l.rectV)) { call(RECT_BOTTOM, m.id, l.rectV * rad); call(RECT_TOP, m.id, l.rectV * rad); }
        }
        if (l.colour) {
            if (V3 c = rgbOf(l); news(m, 16, c)) call(COLOUR, m.id, c);
            m.colour = true;
        }
        if (news(m, 19, l.reach)) call(FALLOFF, m.id, std::min(l.reach, 50.f));
        // Photo Studio's brightness: eased from .001 to the preset's most, times the area for some presets
        float v = call<float>(EASING, call<int>(PRESET_CURVE, preset), std::clamp(l.level / 100, 0.f, 1.f), .001f, call<float>(PRESET_MAX, preset));
        if (call<bool>(AREA_SCALED, preset)) v *= l.w * l.h;
        if (news(m, 20, v)) call(INTENSITY, m.id, v);
    }
    update();
    mend(any);
    showLamp(lamp >= 0 && size_t(lamp) < g_made.size() ? g_made[lamp].id : -1);
}
#ifdef STUDIO_DEV
void devSweep() {  // also what earlier test builds left behind
    clear();
    auto m = *(uint8_t**)(base + kManager);
    unsigned n = m ? *(unsigned*)(m + 0x24) : 0;
    for (unsigned i = 0; i < n && i < 16; i++) call(REMOVE, int(i));
    update();
}
#endif
}  // namespace lights
