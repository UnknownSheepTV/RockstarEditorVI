// Making peds and vehicles the way the game's scripts do: an asynchronous create native gives a task object, and the
// entity is in it some frames later. (The engine's direct creators make entities that exist and move but are never drawn.)
// How the task, its type token and its handle work was found by ViceHook and ScriptHook VI (docs/SPAWNING.md); looking for
// the game's TLS slot instead of assuming one comes from Kerosene.
#include <intrin.h>
#include "game.h"
#include "sites.h"

namespace game {
namespace {
constexpr uint64_t PED_TASK = 0x50C400F33D4A0D55, VEH_TASK = 0xB160382E3F59FF92, CREATE_PED = 0x84FAC91ED5FE7B56, CREATE_VEH = 0xE964952958DEF7B3;
int g_slot = -1;
uint64_t g_lo, g_hi;

uint64_t r64(uint64_t p) { uint64_t v = 0; return p > 0xFFFF && safeRead((void*)p, &v, 8) ? v : 0; }
uint32_t r32(uint64_t p) { uint32_t v = 0; return p > 0xFFFF && safeRead((void*)p, &v, 4) ? v : 0; }
bool inImage(uint64_t p) {
    if (!g_hi) {
        g_lo = (uint64_t)base;
        g_hi = g_lo + r32(g_lo + r32(g_lo + 0x3C) + 0x18 + 0x38);
    }
    return p >= g_lo && p < g_hi;
}
uint64_t block(int slot) { return r64(__readgsqword(0x58) + 8ull * slot); }

uint64_t askProgram(uint64_t f, uint64_t ctx) {
    __try { return ((uint64_t(*)(uint64_t))f)(ctx); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
uint64_t programVia(int slot) {  // the script program running on this thread
    uint64_t b = block(slot), ctx = b ? r64(b + 0x1478) : 0, vt = ctx ? r64(ctx) : 0;
    if (!inImage(vt)) return 0;
    uint64_t f = r64(vt + 0x20);
    if (!inImage(f)) return 0;
    uint64_t prog = askProgram(f, ctx);
    uint32_t n = prog ? r32(prog + 0x144) : 0;
    return n && n <= 64 && r64(r64(prog + 0x148)) ? prog : 0;
}
uint64_t program() {
    if (g_slot >= 0) return programVia(g_slot);
    for (int i = 0; i < 128; i++)
        if (uint64_t p = programVia(i)) { g_slot = i; logf("script data is in TLS slot %d", i); return p; }
    return 0;
}
uint32_t tokenFor(uint64_t prog, uint64_t type) {
    static std::map<std::pair<uint64_t, uint64_t>, uint32_t> known;
    auto k = known.find({prog, type});
    if (k != known.end()) return k->second;
    uint64_t tab = r64(prog + 0x148);
    uint32_t count = r32(prog + 0x144);
    std::vector<uint8_t> buf(1024 * 136);
    for (uint32_t i = 0; i < count; i++) {
        uint64_t e = tab + 24ull * i, recs = r64(r64(e) + 0x30);
        uint32_t from = r32(e + 0x10), to = r32(e + 0x14);
        if (!recs || to <= from || to - from > 200000) continue;
        for (uint32_t a = from; a < to; a += 1024) {
            uint32_t n = std::min(1024u, to - a);
            if (!safeRead((void*)(recs + 136ull * (a - from)), buf.data(), 136ull * n)) break;
            for (uint32_t t = 0; t < n; t++) {
                uint64_t h;
                memcpy(&h, &buf[136ull * t + 0x10], 8);
                if (h == type) return known[{prog, type}] = a + t;
            }
        }
    }
    return 0;  // not kept: the program may not be fully loaded
}

struct Birth {
    int id;
    Pool pool;
    uint64_t holder[4] = {}, heap = 0;
    double at = 0;
    int state = 0;  // 0 waiting, 1 there, -1 failed
    bool started = false;
    bool dropped = false;
    Ent ent;
    uintptr_t ptr = 0;
};
std::vector<std::unique_ptr<Birth>> g_births;
int g_next = 1;

bool helper(uint32_t rva, void* holder, void* task) {
    __try { fn<void (*)(void*, void*)>(rva)(holder, task); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
uint64_t heapNow() { uint64_t b = g_slot >= 0 ? block(g_slot) : 0; return b ? r64(b + 0x1470) : 0; }
uint64_t taskOf(const Birth& b) {  // the collector moves it
    uint64_t slots = r64(b.heap + 0x1610);
    uint32_t stride = r32(b.heap + 0x161C);
    return slots && stride ? r64(slots + uint64_t(((uint32_t)b.holder[0] >> 4) & 0xFFFFFF) * stride) & 0x00FFFFFFFFFFFFFFull : 0;
}
uintptr_t pointerOf(Pool p, Ent e) {
    for (uintptr_t x : live(p)) if (handleOf(x) == e) return x;
    return 0;
}
}  // namespace

static bool startSpawn(Birth* b, uint64_t model, V3 at, float heading) {
    Pool pool = b->pool;
    uint64_t prog = program();
    uint32_t token = prog ? tokenFor(prog, pool == Pool::Ped ? PED_TASK : VEH_TASK) : 0;
    if (!token) {
        static bool said;
        if (!said) logf("cannot create entities here: %s", prog ? "this script has no create task" : "no script program found");
        said = true;
        return false;
    }
    uint64_t c[14] = {model}, ret[16] = {};
    if (pool == Pool::Ped) {
        memcpy(&c[1], &at, 12);
        memcpy(&c[3], &heading, 4);
        c[4] = 1; c[6] = 1; c[9] = (uint32_t)-15793149; c[10] = 1;
    } else {
        c[3] = 0xFFFFFFFF00000000ull;
        memcpy(&c[4], &at, 12);
        memcpy(&c[6], &heading, 4);
        c[7] = 0x10100;
        c[10] = 0xBF80000000000000ull;
    }
    c[13] = token;
    alignas(16) uint64_t cells[14];
    memcpy(cells, c, sizeof c);
    if (!callNative(pool == Pool::Ped ? CREATE_PED : CREATE_VEH, cells, 14, ret) || !r64(ret[0])) return false;
    b->heap = heapNow();
    if (!helper(S_TASK_PIN.rva, b->holder, (void*)ret[0]) || !(uint32_t)b->holder[0]) { logf("a create task could not be held"); return false; }
    return true;
}
int beginSpawn(Pool pool, uint64_t model, V3 at, float heading) {
    auto n = std::make_unique<Birth>();
    int id = n->id = g_next++;
    n->pool = pool;
    n->at = nowSec();
    g_births.push_back(std::move(n));
    own([=] {
        for (auto& b : g_births) if (b->id == id) {
            b->at = nowSec();
            b->started = true;
            if (b->dropped || !startSpawn(b.get(), model, at, heading)) b->state = -1;
            return;
        }
    });
    return id;
}
int pollSpawn(int id, uintptr_t* out) {
    for (size_t i = 0; i < g_births.size(); i++) {
        Birth& b = *g_births[i];
        if (b.id != id || b.dropped) continue;
        int s = b.state;
        if (s) { *out = b.ptr; g_births.erase(g_births.begin() + i); }
        return s;
    }
    return -1;
}
void dropSpawn(int id) { for (auto& b : g_births) if (b->id == id) b->dropped = true; }

void serviceSpawns() {
    if (g_births.empty()) return;
    uint64_t heap = heapNow();
    for (size_t i = 0; i < g_births.size();) {
        Birth& b = *g_births[i];
        if (b.started && !b.state && b.heap == heap) {
            uint64_t t = taskOf(b), q[7] = {};
            if (!b.ent && t && safeRead((void*)t, q, sizeof q) && ((q[2] >> 16) & 0xFF) == 5) {  // only a finished task may be let go
                helper(S_TASK_UNPIN.rva, b.holder, nullptr);
                if (q[4] || !q[5]) b.state = -1;
                else b.ent = {q[5], q[6]};
            }
            if (b.ent && (b.ptr = pointerOf(b.pool, b.ent))) b.state = 1;
        }
        if (!b.state && nowSec() - b.at > 30) { b.state = -1; logf("a create task did not finish (%s)", b.ent ? "entity not in its pool" : "left held"); }
        if (b.dropped && b.state) {
            if (b.ptr) deleteEntity(b.ptr, b.pool);
            g_births.erase(g_births.begin() + i);
        } else i++;
    }
}
}  // namespace game
