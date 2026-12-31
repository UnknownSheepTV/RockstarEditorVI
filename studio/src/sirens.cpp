// The flashing lights of police cars, ambulances and fire engines. The editor neither records nor shows them, and every engine
// is off, with which they would stand still. Whether they flashed can't be told from a clip, so by default they
// are on for those that go somewhere in it. The sirens' sound stays off. Game thread.
#include "studio.h"
#include "game.h"
using namespace game;

namespace {
constexpr uint32_t kActors = 0x264510, kHandle = 0xC020;
constexpr uint64_t SIREN_ON = 0x2BD8340A7E0612F6, SET_SIREN = 0x1B9107B9A2DDFF65, MUTED = 0xA8F21F3C1960BF50, NO_DRIVER = 0x4691430DE010F97C,
                   ENGINE = 0x3465D18749B305EB, EXISTS = 0xD1F0E9882BD42914;
constexpr uint32_t kModes = 0x065462B0;  // the ways to flash, by name: none, then five
constexpr float kDrives = 5;             // metres
constexpr size_t kActorSize = 0x320;
Ent handleOf(uintptr_t e) {
    alignas(16) Ent h;
    __try { fork::fn<void* (*)(Ent*, uintptr_t, int)>(kHandle)(&h, e, 200); } __except (EXCEPTION_EXECUTE_HANDLER) { return {}; }
    return h;
}
uint8_t* lightsOf(uintptr_t e) { __try { return ((uint8_t * (*)(uint32_t))(base + 0x4E9DBE0))(*(uint32_t*)(e + 0x9C)); } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; } }
bool hasMode(const uint8_t* l, uint32_t mode) { __try { return ((bool (*)(uint32_t, uint64_t, uint32_t))(base + 0x3D1DDC0))(*(uint32_t*)(l + 0x6C), *(uint64_t*)(l + 0x70), mode); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }

bool drives(const fork::Clip* clip, int track) {  // it gets somewhere
    V3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f}, p;
    Quat q;
    for (int i = 0; i < 1200; i++) {  // the first ten minutes
        if (!fork::track(clip, track, i * .5f, p, q)) continue;
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        if (length(hi - lo) > kDrives) return true;
    }
    return false;
}
struct Car { uintptr_t ent = 0; Ent h; bool flashes = false, drives = false, on = false; };
std::map<int, Car> g_cars;  // by track
const void* g_clip;
void set(Car& c, bool on) {
    if (on) { call(ENGINE, c.h, true, true, false); call(NO_DRIVER, c.h, true); call(MUTED, c.h, true); }
    call(SET_SIREN, c.h, on);
    if (!on) call(ENGINE, c.h, false, true, false);
    c.on = on;
}
}  // namespace

namespace sirens {
void apply(int how, const fork::Clip* clip) {
    if (clip != g_clip) { clear(); g_clip = clip; }
    struct { uint8_t *begin, *end; } v = fork::at<decltype(v)>(kActors);
    for (uint8_t* a = v.begin; a && a < v.end; a += kActorSize) {
        const int track = *(int*)a;
        const uintptr_t e = *(uintptr_t*)(a + 8);
        if (!e || !fork::trackIsVehicle(clip, track)) continue;
        auto [i, fresh] = g_cars.try_emplace(track);
        Car& c = i->second;
        if (c.ent != e) {  // new, or made anew
            const uint8_t* l = lightsOf(e);
            c = {e, handleOf(e)};
            if (!l) { g_cars.erase(i); continue; }  // not ready yet
            c.flashes = hasMode(l, ((uint32_t*)(base + kModes))[1]) && hasMode(l, ((uint32_t*)(base + kModes))[2]);
            c.drives = c.flashes && drives(clip, track);
            if (c.flashes) logf("sirens: %s has them, %s", fork::trackName(clip, track).c_str(), c.drives ? "drives" : "stands");
        }
        if (!c.flashes) continue;
        const bool want = how == 1 || (how == 0 && c.drives);
        if (want ? !call<bool>(SIREN_ON, c.h) : c.on) set(c, want);
    }
}
void clear() {
    for (auto& [t, c] : g_cars) if (c.on && call<bool>(EXISTS, c.h)) set(c, false);
    g_cars.clear();
    g_clip = nullptr;
}
#ifdef STUDIO_DEV
void devState(int act) {
    struct S { uint8_t *b, *e; };
    auto& v = fork::at<S>(kActors);
    for (uint8_t* a = v.b; a && a < v.e; a += kActorSize) {
        const int t = *(int*)a;
        const uintptr_t e = *(uintptr_t*)(a + 8);
        if (!e || !g_now.clip || !fork::trackIsVehicle(g_now.clip, t)) continue;
        uint8_t kind = 0; safeRead((void*)(e + 0x30), &kind, 1);
        Ent h = handleOf(e);
        const bool was = call<bool>(SIREN_ON, h);
        if (act == 1) { call(NO_DRIVER, h, true); call(MUTED, h, true); call(SET_SIREN, h, true); }
        if (act == 2) call(SET_SIREN, h, false);
        uintptr_t m = 0; uint64_t model = 0;
        safeRead((void*)(e + 0x20), &m, 8); safeRead((void*)(m + 0x60), &model, 8);
        V3 at; Quat q; fork::track(g_now.clip, t, g_now.t, at, q);
        uint8_t* l = lightsOf(e);
        auto power = [&] { return l ? ((bool (*)(uintptr_t, uint8_t))(base + 0x6BD80))(*(uintptr_t*)(l + 8), l[0x61]) : false; };
        const bool pow0 = power();
        if (l && act == 3) call(0x3465D18749B305EBull, h, true, true, false);
        if (l && act == 4) l[0x61] |= 2;
        if (l && act == 5) l[0x61] &= ~2;
        if (l && act == 6) call(0x3465D18749B305EBull, h, false, true, false);
        std::string modes;
        for (int i = 1; l && i < 6; i++) modes += hasMode(l, ((uint32_t*)(base + 0x65462B0))[i]) ? char('0' + i) : '-';
        if (l && act >= 10) ((void (*)(uint8_t*, uint8_t, uint8_t, uint8_t))(base + 0x19B8030))(l, 4, (uint8_t)(act - 10), 1);
        if (l && act == 9) {
            if (modes[0] == '1' && modes[1] == '2') {
                uint8_t* n = ((uint8_t * (*)(uint32_t))(base + 0x509F480))(*(uint32_t*)(e + 0x9C));
                std::string o;
                const uint32_t c = n ? *(uint32_t*)(n + 0x14) : 0;
                for (uint32_t i = 0; i < c && i < 200; i++) {
                    const uint8_t* q = *(uint8_t**)(n + 0x18) + 0x28 * i;
                    char b[40];
                    snprintf(b, 40, " %X:%02X/%.2g", *(uint32_t*)(q + 0x14), q[0x27], *(float*)(q + 0x20));
                    o += b;
                }
                logf("LAMPS track %d lit %llX count %u %s", t, *(uint64_t*)(l + 0x20), c, o.c_str());
            }
            continue;
        }
        const V3 d = rotate(conj(g_now.cam.q), at - g_now.cam.pos);
        logf("  power %d->%d modes %s flags %08X running %d, on screen %.2f %.2f %s", pow0, power(), modes.c_str(), l ? *(uint32_t*)(l + 0x60) : 0, l ? *(int*)(l + 0x10) : -1, d.x / d.y, d.z / d.y, d.y > 0 ? "" : "behind");
        logf("SIREN track %d %s model %016llX kind %d was %d now %d at %.1f %.1f, %.0f m from the camera", t, fork::trackName(g_now.clip, t).c_str(), model, kind, was, (int)call<bool>(SIREN_ON, h), at.x, at.y, length(at - g_now.cam.pos));
    }
}
#endif
}  // namespace sirens
