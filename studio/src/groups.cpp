// World Light, Street Lights and Vehicle Lights. How bright a light shines is worked out in four places: for each light near
// the camera, for those built into many copies of a thing, for the glass and tubes that glow with a light, and as one number
// for all that are far away. What each gives is scaled here by what the light belongs to. Studio lights are never touched,
// so they can light a scene that is otherwise black. Sky, sun and other glowing surfaces are in effects.cpp.
#include "studio.h"
#include "game.h"
#include <MinHook.h>
#include <intrin.h>
using namespace game;

namespace groups {
struct Place { uint32_t rva; uint8_t b[16]; };
constexpr Place kBrightness{0x00225B60, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xEC, 0xA8}};
constexpr Place kDescribe{0x0013B5A0, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xEC, 0xC8}};  // given a light's brightness, fills in what is drawn with
constexpr Place kGlow{0x0509EB20, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xEC, 0x98}};      // of what shines along with a light
constexpr Place kFar{0x035CCBE0, {0xC7, 0x05, 0xEA, 0x53, 0x3B, 0x05, 0x00, 0x00, 0x80, 0x3F, 0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC}};       // once a frame, right after the two numbers are set
constexpr uint32_t kCopiesAsk = 0x002A4D9C, kFarMap = 0x08981F9C, kFarVehicles = 0x08981FAC;
using BrightnessFn = uint64_t (*)(const uint8_t* light, float* out, uint64_t, uint64_t);
using DescribeFn = uint64_t (*)(const uint8_t* thing, const uint8_t* owner, void* out, float* brightness, void*, void*);
using GlowFn = uint64_t (*)(const uint8_t* thing, const void* light, uint8_t* out, uint64_t colour, float);
static BrightnessFn g_brightness;
static DescribeFn g_describe;
static GlowFn g_glow;
static void (*g_far)();
static std::atomic<float> g_scale[kCount] = {1, 1, 1};
static std::atomic<bool> g_on;
static std::atomic<const uint8_t*> g_own;  // what the Studio lights hang on
static std::atomic<const uint8_t*> g_kept[kMaxProps];  // the lamps the user put there
static std::atomic<int> g_keptCount;
#ifdef STUDIO_DEV
std::atomic<int> devSeen[kCount + 1];
#endif

// A street light: an object standing on the ground, tall and narrow one way at least. Where the light itself is known, it
// is near the top.
static bool isStreet(const uint8_t* owner, const uint8_t* light) {
    if (owner[0x30] != 4) return false;
    auto model = *(const uint8_t* const*)(owner + 0x20);
    if (!model) return false;
    auto lo = (const float*)(model + 0x30), hi = (const float*)(model + 0x40);
    if (hi[2] < 4 || lo[2] < -1.5f || std::min(hi[0] - lo[0], hi[1] - lo[1]) > 2.5f) return false;
    if (!light) return true;
    float up = *(const float*)(light + 0x78) - *(const float*)(owner + 0x78);
    return up >= 3.5f && up >= hi[2] * .6f && up <= hi[2] + 1;
}
static bool isKept(const uint8_t* owner) {
    if (owner == g_own.load(std::memory_order_relaxed)) return true;
    for (int i = 0, n = g_keptCount.load(std::memory_order_relaxed); i < n; i++) if (g_kept[i].load(std::memory_order_relaxed) == owner) return true;
    return false;
}
static void scale(const uint8_t* owner, const uint8_t* light, float* brightness) {
    __try {
        int g = World;
        if (owner) g = isKept(owner) ? kCount : owner[0x30] == 2 ? Vehicles : isStreet(owner, light) ? Streets : World;
#ifdef STUDIO_DEV
        devSeen[g]++;
#endif
        if (g < kCount) *brightness *= g_scale[g].load(std::memory_order_relaxed);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static bool on() { return g_on.load(std::memory_order_relaxed); }
// All but the last are called on several of the game's threads.
static uint64_t hkBrightness(const uint8_t* light, float* out, uint64_t a, uint64_t b) {
    uint64_t r = g_brightness(light, out, a, b);
    if (on()) scale(*(const uint8_t* const*)(light + 0xE8), light, out);
    return r;
}
static uint64_t hkDescribe(const uint8_t* thing, const uint8_t* owner, void* out, float* brightness, void* a, void* b) {
    if (on() && (uintptr_t)_ReturnAddress() == (uintptr_t)base + kCopiesAsk) scale(owner, nullptr, brightness);  // the others are scaled already
    return g_describe(thing, owner, out, brightness, a, b);
}
static uint64_t hkGlow(const uint8_t* thing, const void* light, uint8_t* out, uint64_t colour, float k) {
    uint64_t r = g_glow(thing, light, out, colour, k);
    if (on()) scale(*(const uint8_t* const*)(thing + 0x100), nullptr, (float*)(out + 0xC));
    return r;
}
static void hkFar() {
    g_far();
    if (!on()) return;
    *(float*)(base + kFarMap) *= g_scale[World];
    *(float*)(base + kFarVehicles) *= g_scale[Vehicles];
}
bool install() {
    auto hook = [](const Place& p, void* to, void** was) {
        uint8_t b[16];
        if (!safeRead(base + p.rva, b, 16) || memcmp(b, p.b, 16)) { logf("groups: the function at +0x%X is not the one known", p.rva); return false; }
        MH_STATUS st = MH_CreateHook(base + p.rva, to, was);
        if (st == MH_OK) st = MH_EnableHook(base + p.rva);
        if (st != MH_OK) logf("groups: +0x%X: %s", p.rva, MH_StatusToString(st));
        return st == MH_OK;
    };
    bool ok = hook(kBrightness, (void*)&hkBrightness, (void**)&g_brightness);
    ok &= hook(kDescribe, (void*)&hkDescribe, (void**)&g_describe);
    ok &= hook(kGlow, (void*)&hkGlow, (void**)&g_glow);
    ok &= hook(kFar, (void*)&hkFar, (void**)&g_far);
    if (ok) logf("groups: the world's lights can be dimmed");
    return ok;
}
void apply(float world, float streets, float vehicles, const void* own) {
    g_own = (const uint8_t*)own;
    g_scale[World] = world; g_scale[Streets] = streets; g_scale[Vehicles] = vehicles;
    g_on = world != 1 || streets != 1 || vehicles != 1;
}
void keep(const uint8_t* const* owners, int n) {
    for (int i = 0; i < n; i++) g_kept[i] = owners[i];
    g_keptCount = n;
}
void clear() { apply(1, 1, 1, nullptr); }
}  // namespace groups
