// Runs the game's board code from the file on disk, mapped but not started, on a made-up board whose pictures get freed.
#include "studio.h"
#include "game.h"
#include <MinHook.h>
uint8_t* game::base;
bool game::safeRead(const void* p, void* out, size_t n) { SIZE_T g; return ReadProcessMemory(GetCurrentProcess(), p, out, n, &g) && g == n; }

static uint8_t *g_rec, *g_pic[3];
static int g_pics = 3;
static bool g_loaded = true;
static uint8_t* record(uint32_t) { return g_rec; }
static bool loaded(void*) { return g_loaded; }
static bool hasSet(uint32_t) { return true; }
static uint8_t* byName(uint32_t, uint64_t n) { return n - 1 < (uint64_t)g_pics ? g_pic[n - 1] : nullptr; }
static void put(uint32_t rva, void* f) {  // a jump, after the first bytes were checked
    uint8_t j[14] = {0xFF, 0x25}; memcpy(j + 6, &f, 8);
    DWORD o; VirtualProtect(game::base + rva, 14, PAGE_EXECUTE_READWRITE, &o); memcpy(game::base + rva, j, 14);
}
static float sine(float x) { return sinf(x); }
static float cosine(float x) { return cosf(x); }
static uint8_t* heap;
static uint8_t* picture(int id) {
    uint8_t* p = (uint8_t*)calloc(1, 0x100); uint8_t* t = (uint8_t*)calloc(1, 0x40);
    *(uint64_t*)(t + 0x18) = (uint64_t)heap + id * 32; *(uint8_t**)(p + 0x28) = t; return p;
}
struct Made { alignas(16) uint8_t b[0x60]; uint8_t* list[8]; uint64_t names[3] = {1, 2, 3}; uint8_t set[0x40]; uint8_t ent[0x100]; };
static void make(Made& m) {
    memset(m.b, 0, sizeof m.b); memset(m.set, 0, sizeof m.set); memset(m.ent, 0, sizeof m.ent); memset(m.list, 0, sizeof m.list);
    *(uint32_t*)m.b = 8; *(void**)(m.b + 8) = m.list; *(uint32_t*)(m.b + 0x14) = 3; *(void**)(m.b + 0x18) = m.names;
    *(float*)(m.b + 0x20) = *(float*)(m.b + 0x24) = 1; *(uint32_t*)(m.b + 0x34) = 1; *(void**)(m.b + 0x38) = m.set; m.b[0x50] = 1;
}
using Step = bool (*)(void*, void*, void*, void*, void*, void*);
struct Out { uint32_t a = 0, b = 0, pic = 999; uint64_t c = 0; bool fault = false; };
static Out step(Made& m, uint8_t state = 0) {  // state 0/2, timer run out: the next picture is chosen
    Out o; m.b[0x40] = state; *(float*)(m.b + 0x4C) = 0;
    __try { ((Step)(game::base + 0xCFBF70))(m.b, m.ent, &o.a, &o.b, &o.c, &o.pic); } __except (EXCEPTION_EXECUTE_HANDLER) { o.fault = true; }
    return o;
}
static int bad;
static void check(const char* what, bool ok) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; }
int wmain(int c, wchar_t** v) {
    game::base = c > 1 ? (uint8_t*)LoadLibraryExW(v[1], nullptr, DONT_RESOLVE_DLL_REFERENCES) : nullptr;
    if (!game::base) { printf("can't map the game file (%lu)\n", GetLastError()); return 2; }
    heap = (uint8_t*)0x10000000; DWORD o;
    VirtualProtect(game::base + 0xA943AA8, 8, PAGE_READWRITE, &o); *(uint8_t**)(game::base + 0xA943AA8) = heap;
    uint8_t shape[0x100] = {}, rec[0x20] = {}; *(uint32_t*)(shape + 0x48) = 5; *(uint8_t**)(rec + 0x10) = shape; g_rec = rec;
    uint8_t garbage[0x100]; memset(garbage, 0xBE, sizeof garbage);
    static Made m;
    int states[3], pictures = 0;
    MH_Initialize();
    uint8_t first[4][16]; const uint32_t f[4] = {0x4E34680, 0x50385B0, 0x4E3EE00, 0x2E7220};
    for (int i = 0; i < 4; i++) memcpy(first[i], game::base + f[i], 16);
    auto fakes = [] { put(0x4E34680, (void*)&record); put(0x50385B0, (void*)&loaded); put(0x4E3EE00, (void*)&hasSet); put(0x2E7220, (void*)&byName); };
    auto fresh = [&](int from) { for (int i = 0; i < 3; i++) g_pic[i] = picture(from + i); };
    auto free3 = [&] { for (auto* p : g_pic) memset(p, 0xBE, 0x100); };

    put(0x5F407B0, (void*)&sine); put(0x5F40770, (void*)&cosine);  // imports, not there without the game started
    fakes(); fresh(10); make(m);
    Out a = step(m); int bare = -1;
    for (int s = 0; s < 4; s++) { Out x = step(m, (uint8_t)s); if (!x.fault && x.pic >= 10 && x.pic <= 12) { bare = s; states[pictures++ % 3] = s; } }
    printf("the game's code gives a picture in state %d (first %u)\n", bare, a.pic);
    check("the game's own code runs here", !a.fault && bare >= 0);
    free3(); fresh(20);
    check("without the guard, freed pictures crash it as reported", step(m, (uint8_t)bare).fault);

    for (int i = 0; i < 4; i++) memcpy(game::base + f[i], first[i], 16);
    bool in = boards::install(); fakes();
    check("the guard goes in", in);
    fresh(30); make(m); Out p[4]; bool good = true;
    step(m);
    uint32_t at = *(uint32_t*)(m.b + 0x48);
    for (auto& x : p) { x = step(m, (uint8_t)bare); good &= !x.fault && x.pic >= 30 && x.pic <= 32; }
    check("valid pictures: shown one after another, list untouched", good && p[0].pic != p[1].pic && p[0].pic == p[3].pic && *(uint32_t*)(m.b + 0x48) == (at + 4) % 3);
    free3(); fresh(40); Out x = step(m, (uint8_t)bare);
    check("freed and loaded again: the new ones are shown", !x.fault && x.pic >= 40 && x.pic <= 42);
    free3(); g_loaded = false; x = step(m, (uint8_t)bare);
    check("freed and not loaded: nothing is read", !x.fault && *(uint32_t*)(m.b + 4) == 0);
    g_loaded = true; fresh(50); step(m); x = step(m, (uint8_t)bare);
    check("back again: shown again", !x.fault && x.pic >= 50 && x.pic <= 52);
    g_pics = 2; x = step(m, (uint8_t)bare);
    check("fewer pictures than before", !x.fault && *(uint32_t*)(m.b + 4) == 2);
    g_pics = 3; g_rec = nullptr; x = step(m, (uint8_t)bare);
    check("the object is gone", !x.fault && *(uint32_t*)(m.b + 4) == 0);
    g_rec = rec; make(m); step(m); memset(m.b, 0xBE, sizeof m.b); x = step(m, (uint8_t)bare);
    check("the board itself is freed: caught", !x.fault);
    make(m); step(m); LARGE_INTEGER q0, q1, q; QueryPerformanceFrequency(&q); QueryPerformanceCounter(&q0);
    for (int i = 0; i < 1000000; i++) { m.b[0x40] = 1; *(float*)(m.b + 0x4C) = 1; Out z; ((Step)(game::base + 0xCFBF70))(m.b, m.ent, &z.a, &z.b, &z.c, &z.pic); }
    QueryPerformanceCounter(&q1); printf("%.0f ns a board a frame\n", 1e9 * (q1.QuadPart - q0.QuadPart) / q.QuadPart / 1e6);
    printf(bad ? "%d FAILED\n" : "all checks passed\n", bad);
    fflush(stdout); TerminateProcess(GetCurrentProcess(), bad != 0);
}
