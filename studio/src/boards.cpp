// Keeps the game from crashing on its picture boards (screens that go through a set of pictures).
// A board looks its pictures up once and keeps their addresses, without holding on to the pictures. When the game lets go of them
// while the board is still drawn, the next change of picture reads freed memory. Here the addresses are compared with the
// game's own lookup before each use; a list that is out of date is emptied, and the game fills it anew.
#include "studio.h"
#include "game.h"
#include <MinHook.h>

namespace boards {
using game::base;
struct Board {
    uint32_t room, count;     // the pictures looked up
    uint8_t** pictures;
    uint32_t nameRoom, names;
    uint64_t* name;
};
static_assert(offsetof(Board, pictures) == 8 && offsetof(Board, names) == 0x14 && offsetof(Board, name) == 0x18);
constexpr uint32_t kStep = 0x00CFBF70;
struct Bytes { uint32_t rva; uint8_t b[16]; };
constexpr Bytes kKnown[] = {
    {kStep, {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x28, 0x83, 0x79, 0x14, 0, 0x0F, 0x84, 0x4F}},
    {0x00CFC0F0, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x28}},  // fills the list
    {0x00CFC260, {0x44, 0x8B, 0x49, 0x04, 0x49, 0x89, 0xD0, 0x45, 0x85, 0xC9, 0x74, 0x73, 0x80, 0x79, 0x29, 0x01}},  // the next picture
    {0x04E34680, {0xB8, 0x11, 0x05, 0, 0, 0x48, 0x8D, 0x15, 0x24, 0xAD, 0xD8, 0x05, 0xC4, 0xE2, 0x78, 0xF7}},        // record of a handle
    {0x050385B0, {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCF, 0xE8, 0xA1, 0, 0, 0, 0xB3}},           // is it all loaded
    {0x04E3EE00, {0x48, 0x8B, 0x05, 0xC1, 0xD4, 0xA8, 0x04, 0x48, 0x85, 0xC0, 0x0F, 0x94, 0xC2, 0x81, 0xE1, 0xFF}},  // has the set pictures
    {0x002E7220, {0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xD6, 0xE8, 0xC3, 0x08, 0xD5, 0xFF, 0x8B, 0x08, 0x48}},  // a picture by name
};
template <class F> static F fn(uint32_t rva) { return (F)(base + rva); }
using Step = bool (*)(Board*, uint8_t*, void*, void*, void*, void*);
static Step g_step;
static SRWLOCK g_one = SRWLOCK_INIT;
static std::atomic<int> g_stale, g_caught;

// True when every picture in the list is what the game's lookup gives now (the same steps as in its own filling of the list).
static bool upToDate(const Board* b, const uint8_t* ent) {
    uint8_t* rec = fn<uint8_t* (*)(uint32_t)>(0x04E34680)(*(const uint32_t*)(ent + 0x9C));
    uint8_t* shape = rec ? *(uint8_t**)(rec + 0x10) : nullptr;
    if (!shape || !fn<bool (*)(void*)>(0x050385B0)(shape)) return false;
    const uint32_t set = *(uint32_t*)(shape + 0x48);
    if (!(set & 0x1FFFFFFF) || !fn<bool (*)(uint32_t)>(0x04E3EE00)(set)) return false;
    uint32_t n = 0;
    for (uint32_t i = 0; i < b->names; i++) {
        uint8_t* p = fn<uint8_t* (*)(uint32_t, uint64_t)>(0x002E7220)(set, b->name[i]);
        if (!p) continue;
        if (n >= b->count || b->pictures[n] != p || !*(uint8_t**)(p + 0x28)) return false;
        n++;
    }
    return n == b->count;
}
static bool guarded(Board* b, uint8_t* ent, void* c, void* d, void* e, void* f) {
    __try {
        if (b->names && b->count && !upToDate(b, ent)) {
            b->count = 0;
            g_stale++;
        }
        return g_step(b, ent, c, d, e, f);
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        g_caught++;  // the board itself is going away: it isn't written to, and stands still for this frame
        return false;
    }
}
static bool hkStep(Board* b, uint8_t* ent, void* c, void* d, void* e, void* f) {
    AcquireSRWLockExclusive(&g_one);
    bool r = guarded(b, ent, c, d, e, f);
    ReleaseSRWLockExclusive(&g_one);
    return r;
}
bool install() {
    for (auto& k : kKnown) {
        uint8_t now[16];
        if (!game::safeRead(base + k.rva, now, 16) || memcmp(now, k.b, 16)) { logf("boards: the function at +0x%X is not the one known, no guard", k.rva); return false; }
    }
    bool ok = MH_CreateHook(base + kStep, (void*)&hkStep, (void**)&g_step) == MH_OK && MH_EnableHook(base + kStep) == MH_OK;
    logf(ok ? "boards: guarded" : "boards: could not be guarded");
    return ok;
}
void report() {  // game thread; the drawing thread only counts
    static int stale, caught;
    static double next;
    if (nowSec() < next || (g_stale == stale && g_caught == caught)) return;
    next = nowSec() + 10;
    stale = g_stale; caught = g_caught;
    logf("boards: %d times a list of pictures was out of date and made anew, %d faults caught", stale, caught);
}
}  // namespace boards
