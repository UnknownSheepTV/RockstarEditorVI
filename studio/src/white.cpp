// Every light is multiplied by two small pictures, its patterns. In place of one it does not have it gets the game's plain
// white pixel, and in some sessions that pixel never reaches the graphics card: made while the game was still starting, it
// stays empty. Then all lights that lack either are black for as long as the game runs: Photo Studio's, many lamps, and all
// of a vehicle's, which only have the first. Here the game makes the same pixel once more, now that it is up, for those.
#include "studio.h"
#include "game.h"
#include <MinHook.h>
using namespace game;

namespace white {
constexpr uint32_t kCreate = 0x05204E60, kPack = 0x002E72C0, kDefault = 0x09F361D0, kSlots = 0x0A943AA8;
constexpr uint8_t kCreateIs[16]{0xE9, 0x4B, 0x70, 0x14, 0xFB, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC};
constexpr uint8_t kPackIs[16]{0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x58};

#pragma pack(push, 1)
struct Kind { uint16_t w = 1, h = 1, depth = 1; uint8_t dims = 1, format = 28 /* 8 bits each of red, green, blue, alpha */, swizzle = 0xFF, flags = 0, mips = 1, rest[3]{}; };
#pragma pack(pop)
static_assert(sizeof(Kind) == 14);
struct Pixels { const void* data; uint64_t size; uint8_t rest[32]{}; };
using CreateFn = uint8_t* (*)(uint64_t name, const Kind*, int, int, const Pixels*, int, bool, const void*, uint64_t, uint64_t);
using PackFn = void (*)(const uint8_t* light, uint8_t* out);
static PackFn g_pack;
static std::atomic<uint32_t> g_from{~0u}, g_to{~0u};
static std::atomic<bool> g_on;
static uint8_t* g_pixel;
static bool g_ok;
#ifdef STUDIO_DEV
std::atomic<bool> devOff;  // to compare with
#endif

static uint32_t slotOf(const uint8_t* texture) {  // where the graphics card finds it, ~0 when it can't be told
    __try {
        auto slots = *(const uint8_t**)(base + kSlots);
        auto res = texture ? *(const uint8_t**)(texture + 0x28) : nullptr;
        auto at = res ? *(const uint8_t**)(res + 0x18) : nullptr;
        if (!slots || at < slots || (at - slots) % 32 || (at - slots) / 32 > 0xFFFFF) return ~0u;
        return uint32_t((at - slots) / 32);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return ~0u; }
}
static uint8_t* create() {
    static const uint32_t pixel = ~0u;
    static const Kind kind;
    static const Pixels pixels{&pixel, 4};
    alignas(16) static const uint8_t none[16]{};
    __try {
        return ((CreateFn)(base + kCreate))(0x7C1D5B0E93A6F248, &kind, 0, 2, &pixels, 8, false, none, 0, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
static void hkPack(const uint8_t* light, uint8_t* out) {
    g_pack(light, out);
    if (!g_on.load(std::memory_order_relaxed)) return;
    auto slot = (uint32_t*)(out + 0x74);
    const uint32_t from = g_from.load(std::memory_order_relaxed);
    for (int i = 0; i < 2; i++) if (slot[i] == from) slot[i] = g_to.load(std::memory_order_relaxed);
}
bool install() {
    uint8_t a[16], b[16];
    if (!safeRead(base + kCreate, a, 16) || memcmp(a, kCreateIs, 16) || !safeRead(base + kPack, b, 16) || memcmp(b, kPackIs, 16)) {
        logf("white: not the game version known, left alone");
        return false;
    }
    g_ok = MH_CreateHook(base + kPack, &hkPack, (void**)&g_pack) == MH_OK && MH_EnableHook(base + kPack) == MH_OK;
    if (!g_ok) logf("white: the game's lights can't be reached");
    return g_ok;
}
void apply() {  // each frame a clip is shown, on the game's thread
    static int waits;
    if (!g_ok) return;
    if (!g_pixel) {
        g_pixel = create();
        const uint32_t to = slotOf(g_pixel), from = slotOf(*(uint8_t**)(base + kDefault));
        g_ok = g_pixel && to != ~0u && from != ~0u && to != from;
        logf(g_ok ? "white: a pixel of our own, %u in place of %u" : "white: couldn't be made (%u, %u)", to, from);
        if (!g_ok) return;
        g_from = from; g_to = to;
        waits = 3;  // frames, for it to get there
    }
    if (waits && --waits) return;
#ifdef STUDIO_DEV
    g_on = !devOff;
#else
    g_on = true;
#endif
}
void clear() { g_on = false; }
}  // namespace white
