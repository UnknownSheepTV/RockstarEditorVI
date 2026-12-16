// A vehicle's look. Every look in GTA VI is a part from one catalogue: paint layers, tints, rims, body panels, liveries.
// Where the list is and how parts go on and off was found by ViceHook (MIT, (c) 2026 Ethan Aldrich; docs/research/
// vehicle-parts.md), whose decoding of the add-a-part native this follows. Kits and presets: Kerosene. Light groups and
// number plates: VISE.
#include "car.h"
#include "game.h"
#include "sites.h"
#include <unordered_map>

namespace car {
using namespace game;
namespace {
constexpr uint64_t kAdd = 0xF8D9720AB9633C40, kRemove = 0xBAF45734DD937C4E, kPresets = 0xC16C62D9131B10A7, kApplyPreset = 0x6641A3E95C5A9BCF,
    kGetLight = 0x67AB7A0838693A63, kSetLight = 0x322DBCF7D628E999, kFreeLight = 0xE4DD7ADCA161102B;
// head, full beam, parking, brake, left, right, cabin, taxi sign, two more of the headlights
constexpr uint32_t kGroups[] = {0xC6A2C4F2, 0xE3A0BAC9, 0x3EDD8F5C, 0x6D5BC0DC, 0xE91D4563, 0xF9C8D7FC, 0xBD3F844B, 0x5D24F2B3, 0x82C20DEF, 0x964DEABD};
constexpr uint32_t kMost = 1024;

using LockFn = void (*)(void*);
using CompFn = uint8_t* (*)(uint32_t);
using ApplyFn = void (*)(uint8_t*, uint8_t*, uint32_t, uint8_t);
using RemoveFn = void (*)(uint8_t*, uint32_t, uint32_t);
struct Code {
    uint8_t *lock, *lockFn, *unlockFn, *comp, *catalogue, *recordBase, *apply, *remove;
    uint32_t id, count, list, on, off;
} g;

uint8_t* rel(uint8_t* p, int len) { return p + len + *(int32_t*)(p + len - 4); }
uint8_t* find(uint8_t* from, size_t n, const char* b, size_t len) {
    for (size_t i = 0; from && i + len <= n; i++) if (!memcmp(from + i, b, len)) return from + i;
    return nullptr;
}
#define FIND(from, n, s) find(from, n, s, sizeof(s) - 1)

bool decode() {  // the addresses, out of the add-a-part and remove-a-part natives
    __try {
        uint8_t *h = (uint8_t*)nativeHandler(kAdd), *rh = (uint8_t*)nativeHandler(kRemove);
        if (!h || !rh || h[0] == 0xE9 || h[0] == 0xFF || rh[0] == 0xE9 || rh[0] == 0xFF) return false;
        uint8_t* p = FIND(h, 0x30, "\x48\x8D\x3D");
        if (!p || p[10] != 0xE8) return false;
        g.lock = rel(p, 7); g.lockFn = rel(p + 10, 5);
        p = FIND(h, 0x50, "\xC5\xF8\x29\x01\xE8");
        uint8_t* tail = FIND(h, 0x60, "\x5F\x5E\xE9");
        if (!p || !tail) return false;
        uint8_t* add = rel(p + 4, 5);
        g.unlockFn = rel(tail + 2, 5);
        p = FIND(add, 0x40, "\x8B\x88");
        if (!p || p[6] != 0xE8) return false;
        g.id = *(uint32_t*)(p + 2);
        g.comp = rel(p + 6, 5);
        p = FIND(add, 0x50, "\x89\xF2\x48\x83\xC4");
        if (!p || p[6] != 0x5E || p[7] != 0xE9) return false;
        uint8_t* part = rel(p + 7, 5);
        if (memcmp(part + 2, "\x48\x8B\x05", 3)) return false;
        g.catalogue = rel(part + 2, 7);
        p = FIND(part, 0x50, "\x4C\x8B\x15");
        if (!p || !FIND(part, 0x40, "\x44\x8B\x40\x14") || !FIND(part, 0x40, "\x4C\x8B\x48\x18") || !FIND(part, 0x60, "\x39\x56\x20") || !FIND(part, 0xD0, "\x80\x78\x19\x01")) return false;
        g.recordBase = rel(p, 7);
        p = FIND(part, 0xD0, "\x41\xB1\x01\x5F\x5E\xE9");
        if (!p) return false;
        g.apply = rel(p + 5, 5);
        p = FIND(g.apply, 0x40, "\x8B\x89");
        uint8_t *q = FIND(g.apply, 0x40, "\x48\x8B\x96"), *r = FIND(g.apply, 0x50, "\x48\x8B\x86"), *s = r ? FIND(r + 7, 0x50, "\x48\x8B\x86") : nullptr;
        if (!p || !q || !r || !s) return false;
        g.count = *(uint32_t*)(p + 2); g.list = *(uint32_t*)(q + 3); g.off = *(uint32_t*)(r + 3); g.on = *(uint32_t*)(s + 3);
        if (g.list != g.count + 4 || g.off != g.on + 8) return false;
        p = FIND(rh, 0x50, "\xC5\xF8\x29\x01\xE8");
        if (!p) return false;
        uint8_t* rm = rel(p + 4, 5);
        p = FIND(rm, 0x50, "\x89\xF2\x45\x31\xC0\x48\x83\xC4");
        if (!p || p[9] != 0x5E || p[10] != 0xE9) return false;
        g.remove = rel(p + 10, 5);
        return !memcmp(g.remove, "\x41\x57\x41\x56", 4);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

uint8_t* component(uintptr_t veh) { return ((CompFn)g.comp)(rd<uint32_t>(veh + g.id)); }
uint32_t idOf(const uint8_t* r) { return *(const uint32_t*)(r + 0x20); }
uint32_t waiting(uint8_t* c, uint32_t at, uint8_t**& recs) {
    uint8_t* o = *(uint8_t**)(c + at);
    uint32_t n = o ? *(uint32_t*)(o + 0xC) : 0;
    recs = o ? (uint8_t**)(o + 0x10) : nullptr;
    return n <= kMost ? n : 0;
}
int list(uint8_t* c, uint32_t* out) {  // what is on, or about to be
    uint32_t n = *(uint32_t*)(c + g.count);
    if (n > kMost) return -1;
    uint8_t **l = *(uint8_t***)(c + g.list), **on, **off;
    uint32_t nOn = waiting(c, g.on, on), nOff = waiting(c, g.off, off);
    int k = 0;
    auto put = [&](uint32_t id) { for (int i = 0; i < k; i++) if (out[i] == id) return; if (k < (int)kMost) out[k++] = id; };
    for (uint32_t i = 0; i < n; i++) {
        if (!l[i]) continue;
        bool leaving = false;
        for (uint32_t j = 0; j < nOff; j++) leaving |= off[j] && idOf(off[j]) == idOf(l[i]);
        if (!leaving) put(idOf(l[i]));
    }
    for (uint32_t i = 0; i < nOn; i++) if (on[i]) put(idOf(on[i]));
    return k;
}

std::unordered_map<uint32_t, uint32_t> g_index;  // id -> offset of its record
uint8_t* record(uint32_t id) {
    static uint8_t* of;
    uint8_t *cat = *(uint8_t**)g.catalogue, *b = *(uint8_t**)g.recordBase;
    if (!cat || !b) return nullptr;
    if (of != cat) {
        g_index.clear();
        uint32_t n = *(uint32_t*)(cat + 0x14);
        const uint32_t* o = *(const uint32_t**)(cat + 0x18);
        for (uint32_t i = 0; i < n && n < 1000000; i++) if (o[i]) g_index.emplace(idOf(b + o[i]), o[i]);
        of = cat;
    }
    auto i = g_index.find(id);
    if (i == g_index.end()) return nullptr;
    uint8_t* r = b + i->second;
    return idOf(r) == id ? r : nullptr;
}

// The game puts on and takes off only records marked "alone" (+0x19). The layers of a paint are not: they are marked for
// the one call, under the natives' lock.
struct Marks {
    std::vector<std::pair<uint8_t*, uint8_t>> was;
    void set(uint8_t* r) {
        MEMORY_BASIC_INFORMATION mi;
        if (!r || r[0x19] == 1 || !VirtualQuery(r, &mi, sizeof mi) || !(mi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE))) return;
        was.push_back({r, r[0x19]});
        r[0x19] = 1;
    }
    ~Marks() { for (auto& w : was) w.first[0x19] = w.second; }
};
struct Locked {
    Locked() { ((LockFn)g.lockFn)(g.lock); }
    ~Locked() { ((LockFn)g.unlockFn)(g.lock); }
};

int step(uintptr_t veh, const Look& l) {
    Locked k;
    uint8_t* c = component(veh);
    uint32_t now[kMost];
    int n = c ? list(c, now) : -1;
    if (n < 0) return -1;
    std::vector<uint32_t> have(now, now + n), want = l.parts, more, less;
    std::sort(have.begin(), have.end());
    std::sort(want.begin(), want.end());
    std::set_difference(want.begin(), want.end(), have.begin(), have.end(), std::back_inserter(more));
    std::set_difference(have.begin(), have.end(), want.begin(), want.end(), std::back_inserter(less));
    int left = int(more.size() + less.size()), budget = 12;  // the game's list of parts on their way is short
    uint8_t** w;
    if (waiting(c, g.on, w) + waiting(c, g.off, w) > 8) return left;
    for (uint32_t id : more) {
        uint8_t* r = record(id);
        if (!r || budget-- <= 0) continue;
        bool expand = r[0x19] == 1;
        Marks m;
        uint32_t cnt = *(uint32_t*)(c + g.count);
        uint8_t** recs = *(uint8_t***)(c + g.list);
        for (uint32_t i = 0; i < cnt && cnt <= kMost; i++) m.set(recs[i]);
        ((ApplyFn)g.apply)(c, r, 0, expand);
    }
    if (more.empty())  // adding takes off what was in the slot: only what is still too much after that
        for (uint32_t id : less) {
            uint8_t* r = record(id);
            if (!r || budget-- <= 0) continue;
            Marks m;
            m.set(r);
            ((RemoveFn)g.remove)(c, id, 0);
        }
    return left;
}
void readAll(uintptr_t veh, Look& o) {
    Locked k;
    uint8_t* c = component(veh);
    uint32_t now[kMost];
    int n = c ? list(c, now) : -1;
    if (n <= 0) return;
    o.parts.assign(now, now + n);
    std::sort(o.parts.begin(), o.parts.end());
    o.kit = *(uint32_t*)(c + 0x2E0);
}
uint32_t presetOf(uintptr_t veh) {  // the first the game lists for its kit
    if (!nativeHandler(kPresets)) return 0;
    alignas(16) uint64_t b[8] = {};
    call(kPresets, handleOf(veh), (void*)b);
    uint64_t n = 0;
    uint32_t v = 0;
    if (b[0] > 0xFFFF && safeRead((void*)(b[0] + 0x10), &n, 8) && n && n < 1024) safeRead((void*)(b[0] + 0x28), &v, 4);
    return v;
}
uint8_t* plateOf(uintptr_t veh, void*& owner) {
    if (!siteOk(S_PLATE_OWNER) || !siteOk(S_PLATE_DATA) || !siteOk(S_PLATE_GET) || !siteOk(S_PLATE_SET) || !siteOk(S_PLATE_APPLY)) return nullptr;
    uint8_t* c = fn<CompFn>(S_PLATE_OWNER.rva)(rd<uint32_t>(veh + 0x9C));
    owner = c ? *(void**)(c + 8) : nullptr;
    return owner ? fn<uint8_t* (*)(void*)>(S_PLATE_DATA.rva)(owner) : nullptr;
}
void readPlate(uintptr_t veh, Look& o) {
    void* owner;
    uint8_t* d = plateOf(veh, owner);
    const char* t = d ? fn<const char* (*)(uint8_t*)>(S_PLATE_GET.rva)(d) : nullptr;
    if (t) for (int i = 0; i < 8 && t[i]; i++) o.plate[i] = t[i];
}
void writePlate(uintptr_t veh, const Look& l) {
    void* owner;
    uint8_t* d = plateOf(veh, owner);
    if (!d) return;
    char t[9] = {};
    memcpy(t, l.plate, 8);
    fn<int (*)(uint8_t*, const char*, int, int)>(S_PLATE_SET.rva)(d, t, 0, 8);
    fn<void (*)(void*, uint8_t*)>(S_PLATE_APPLY.rva)(owner, d);
    if (uint8_t* c = component(veh)) {  // where the game takes the text from when it builds the plate again
        for (int i = 0; i < 8; i++) c[0x508 + i] = t[i] ? t[i] : ' ';
        c[0x510] |= 1;
    }
}
int readDetail(uintptr_t veh) { uint8_t* c = component(veh); return c ? *(int*)(c + 0x4AC) : -1; }

std::atomic<int> g_faults{0};
template <class F> void run(F& f) { f(); }
template <class F> bool guarded(const char* what, F f) {
    if (g_faults > 8) return false;
    __try { run(f); return true; } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_faults++;
        logf("car: %s faulted (0x%08X)", what, GetExceptionCode());
        return false;
    }
}
}  // namespace

bool ready() {
    static int s = 0;
    if (!s) { s = known && decode() ? 1 : -1; logf(s > 0 ? "car parts: list at +0x%X" : "car parts: not the expected code, looks are not kept", g.list); }
    return s > 0;
}
bool read(uintptr_t veh, Look& out) {
    if (!ready()) return false;
    Look l;
    if (!guarded("reading the parts", [&] { readAll(veh, l); }) || l.parts.empty()) return false;
    guarded("reading the preset", [&] { l.preset = presetOf(veh); });
    guarded("reading the plate", [&] { readPlate(veh, l); });
    out = std::move(l);
    return true;
}
int dress(uintptr_t veh, const Look& l) {
    if (!ready() || l.parts.empty()) return -1;
    uint32_t kit = 0;
    if (!guarded("reading the kit", [&] { uint8_t* c = component(veh); kit = c ? *(uint32_t*)(c + 0x2E0) : 0; })) return -1;
    if (kit && l.kit && l.preset && kit != l.kit) {
        static std::map<uintptr_t, int> tries;
        if (tries[veh]++ < 2) { call(kApplyPreset, handleOf(veh), l.preset); return 999; }
        tries.erase(veh);
    }
    int left = -1;
    if (!guarded("putting parts on", [&] { left = step(veh, l); })) return -1;
    return left;
}
void setPlate(uintptr_t veh, const Look& l) {
    if (!ready() || !l.plate[0]) return;
    Look now;
    if (guarded("reading the plate", [&] { readPlate(veh, now); }) && memcmp(now.plate, l.plate, 8)) guarded("writing the plate", [&] { writePlate(veh, l); });
}

uint32_t lights(uintptr_t veh) {
    uint32_t r = 0;
    if (!nativeHandler(kGetLight)) return 0;
    Ent h = handleOf(veh);
    for (int i = 0; i < (int)std::size(kGroups); i++) if (call<bool>(kGetLight, h, kGroups[i])) r |= 1u << i;
    return r;
}
void setLights(uintptr_t veh, uint32_t on, uint32_t before) {
    if (!nativeHandler(kSetLight)) return;
    Ent h = handleOf(veh);
    for (int i = 0; i < (int)std::size(kGroups); i++) if ((on ^ before) >> i & 1) call(kSetLight, h, kGroups[i], (on >> i & 1) != 0, 0, 0);
}
void freeLights(uintptr_t veh) {
    if (!nativeHandler(kFreeLight)) return;
    Ent h = handleOf(veh);
    for (uint32_t k : kGroups) call(kFreeLight, h, k, false, 0, 0);
}
int detail(uintptr_t veh) { int r = -1; if (ready()) guarded("reading the detail", [&] { r = readDetail(veh); }); return r; }
}  // namespace car
