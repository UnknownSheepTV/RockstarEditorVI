#include "game.h"
#include "sites.h"
#include <psapi.h>
#include <unordered_map>

namespace game {
uint8_t* base;
bool known;
static std::unordered_map<uint64_t, void*> g_natives;

bool safeRead(const void* p, void* out, size_t n) {
    if ((uintptr_t)p < 0x10000) return false;
    __try { memcpy(out, p, n); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

constexpr DWORD kStamp = 0x6AF783D4;  // game_scarlett_master.exe 1.0.2.1
static bool isTitle(uint8_t* b) {
    __try {
        auto d = (IMAGE_DOS_HEADER*)b;
        if (d->e_magic != IMAGE_DOS_SIGNATURE || d->e_lfanew < 0x40 || d->e_lfanew > 0x1000) return false;
        auto n = (IMAGE_NT_HEADERS64*)(b + d->e_lfanew);
        return n->Signature == IMAGE_NT_SIGNATURE && n->FileHeader.TimeDateStamp == kStamp && n->OptionalHeader.SizeOfImage > 64u << 20;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static uint8_t* findImage() {
    static HMODULE mods[2048];
    DWORD need = 0;
    if (EnumProcessModulesEx(GetCurrentProcess(), mods, sizeof mods, &need, LIST_MODULES_64BIT))
        for (DWORD i = 0; i < std::min<DWORD>(need / sizeof(HMODULE), 2048); i++)
            if (isTitle((uint8_t*)mods[i])) return (uint8_t*)mods[i];
    // The layer may map the title without listing it as a module: look at mapped memory too.
    MEMORY_BASIC_INFORMATION m;
    for (uint8_t* p = (uint8_t*)0x10000; VirtualQuery(p, &m, sizeof m); p = (uint8_t*)m.BaseAddress + m.RegionSize)
        if (m.State == MEM_COMMIT && m.BaseAddress == m.AllocationBase && !(m.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
            isTitle((uint8_t*)m.BaseAddress))
            return (uint8_t*)m.BaseAddress;
    return nullptr;
}

// A native handler answers argc < 0 with its own id from a cold block: cmp dword [rcx+10h],0 / js -> mov r64, id.
// (The method is ViceHook's, MIT.)
static void scanNatives() {
    auto n = (IMAGE_NT_HEADERS64*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto& pd = n->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    auto f = (RUNTIME_FUNCTION*)(base + pd.VirtualAddress);
    size_t count = pd.Size / sizeof(RUNTIME_FUNCTION);
    auto sec = IMAGE_FIRST_SECTION(n);
    uint32_t t0 = sec->VirtualAddress, t1 = t0 + sec->Misc.VirtualSize;
    std::unordered_map<uint64_t, int> seen;
    for (size_t i = 0; i < count; i++) {
        uint32_t b = f[i].BeginAddress, e = f[i].EndAddress;
        if (b < t0 || e > t1 || e - b < 0x10) continue;
        const uint8_t* c = base + b;
        uint32_t len = std::min<uint32_t>(e - b, 0x50);
        for (uint32_t o = 0; o + 4 <= len; o++) {
            if (c[o] != 0x83 || c[o + 1] != 0x79 || c[o + 2] != 0x10 || c[o + 3]) continue;
            const uint8_t* t = nullptr;
            for (uint32_t k = o + 4; k < o + 16 && k + 6 <= e - b; k++) {
                if (c[k] == 0x78) { t = c + k + 2 + (int8_t)c[k + 1]; break; }
                if (c[k] == 0x0F && c[k + 1] == 0x88) { t = c + k + 6 + *(const int32_t*)(c + k + 2); break; }
            }
            if (!t || t < base + t0 || t + 24 > base + t1) break;
            for (int k = 0; k < 14; k++)
                if ((t[k] == 0x48 || t[k] == 0x49) && t[k + 1] >= 0xB8 && t[k + 1] <= 0xBF) {
                    uint64_t id = *(const uint64_t*)(t + k + 2);
                    if (++seen[id] == 1) g_natives[id] = (void*)c;
                    else g_natives.erase(id);  // ambiguous: never bind
                    break;
                }
            break;
        }
    }
}
static bool scanGuarded() {
    __try { scanNatives(); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }  // still being mapped
}

bool siteOk(const Site& s) {
    uint8_t b[24];
    if (safeRead(base + s.rva, b, s.n) && memcmp(b, s.b, s.n) == 0) return true;
    logf("function %s at +0x%X is not what this mod expects", s.name, s.rva);
    return false;
}

bool waitForImage() {
    for (int i = 0; i < 9000; i++) {
        if (uint8_t* b = findImage()) {
            base = b;
            g_natives.clear();
            if (scanGuarded() && g_natives.size() > 1000) {
                known = true;
                for (const Site* s : {&S_ENTITY_TO_SCRIPT_HANDLE, &S_GET_ARCHETYPE_FROM_HASH, &S_HAS_MODEL_LOADED, &S_MODEL_REQUEST,
                                      &S_MODEL_REQUEST_LOADED, &S_MODEL_REQUEST_RELEASE, &S_TASK_PIN, &S_TASK_UNPIN,
                                      &S_EVAL_POSE, &S_PED_SKELETON, &S_CLOTH_JOB})
                    known &= siteOk(*s);
                logf("game image at %p, %zu natives bound, engine functions %s", base, g_natives.size(),
                     known ? "verified" : "NOT those of build 1.0.2.1");
                return true;
            }
            base = nullptr;
        }
        Sleep(200);
    }
    logf("the game image (build 1.0.2.1) was not found within 30 minutes: the mod stays off");
    return false;
}

void* nativeHandler(uint64_t h) { auto i = g_natives.find(h); return i == g_natives.end() ? nullptr : i->second; }
void replaceNative(uint64_t h, void* p) { g_natives[h] = p; }

static DWORD guarded(void* h, NativeContext* c) {
    __try { ((Handler)h)(c); return 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return GetExceptionCode(); }
}
bool callNative(uint64_t hash, const uint64_t* cells, int n, uint64_t* ret) {  // tick thread only
    static std::map<uint64_t, int> bad;
    auto b = bad.find(hash);
    if (b != bad.end() && b->second >= 5) return false;
    void* h = nativeHandler(hash);
    if (!h) {
        bad[hash] = 5;
        logf("native 0x%016llX is not in this build", hash);
        return false;
    }
    NativeContext c{const_cast<uint64_t*>(cells), ret, n, 4};
    if (DWORD e = guarded(h, &c)) {
        memset(ret, 0, 16 * 8);
        bad[hash]++;
        logf("native 0x%016llX faulted (0x%08X)", hash, e);
        return false;
    }
    return true;
}

// ---- pools and entities -----------------------------------------------------------------------------------
PoolView pool(Pool p) {
    static const uint32_t at[] = {0xABB6918, 0xABBE8C8, 0xABBE2E8};
    PoolView v;
    uintptr_t o = rd<uintptr_t>((uintptr_t)base + at[(int)p]);
    uint8_t h[0x38];
    if (!safeRead((void*)o, h, sizeof h)) return v;
    memcpy(&v.storage, h, 8);
    memcpy(&v.stride, h + 8, 4);
    memcpy(&v.cap, h + 12, 4);
    memcpy(&v.flags, h + 0x28, 8);
    memcpy(&v.mask, h + 0x30, 4);
    if (!v.storage || !v.flags || !v.stride || v.cap > 65536) return {};
    return v;
}
std::vector<uintptr_t> live(Pool p) {
    std::vector<uintptr_t> r;
    PoolView v = pool(p);
    for (uint32_t i = 0; i < v.cap; i++)
        if ((v.mask & ~rd<uint32_t>(v.flags + 4 * i)) == 0) r.push_back(v.storage + (uintptr_t)v.stride * i);
    return r;
}
bool slotOf(Pool p, uintptr_t ptr, uint32_t* out) {
    PoolView v = pool(p);
    if (!v.storage || ptr < v.storage || (ptr - v.storage) % v.stride) return false;
    uint32_t i = uint32_t((ptr - v.storage) / v.stride);
    if (i >= v.cap) return false;
    uint32_t f = rd<uint32_t>(v.flags + 4 * i);
    if (v.mask & ~f) return false;
    if (out) *out = i | (f & 0x07FE0000);
    return true;
}
static void handleInto(uintptr_t e, Ent* h) {
    __try { fn<void (*)(uintptr_t, Ent*, int)>(S_ENTITY_TO_SCRIPT_HANDLE.rva)(e, h, 2); } __except (EXCEPTION_EXECUTE_HANDLER) { h->a = h->b = 0; }
}
Ent handleOf(uintptr_t e) {
    alignas(16) Ent h;
    if (e) handleInto(e, &h);
    return h;
}
uintptr_t localPed() { return rd<uintptr_t>((uintptr_t)base + 0xAB56E38); }
uint64_t modelOf(uintptr_t e) {
    uintptr_t a = rd<uintptr_t>(e + 0x20);
    uint64_t h = 0;
    safeRead((void*)(a + 0x60), &h, 8);
    return h;
}
void transformOf(uintptr_t e, V3& pos, Quat& q) {
    V3 r = rd<V3>(e + 0x40), f = rd<V3>(e + 0x50), u = rd<V3>(e + 0x60);
    pos = rd<V3>(e + 0x70);
    pos.x += 32.f * rd<int16_t>(e + 0x7C);
    pos.y += 32.f * rd<int16_t>(e + 0x7E);
    q = quatFromBasis(normalize(r), normalize(f), normalize(u));
}
struct alignas(32) Mat34 { float r[4], f[4], u[4], p[4]; };
static bool setMatrix(uintptr_t e, const V3* b, V3 rem, int16_t cx, int16_t cy, bool warp) {
    Mat34 m;
    __try {
        memcpy(&m, (void*)(e + 0x40), 64);  // keeps the scale in the fourth lane
        memcpy(m.r, b, 12); memcpy(m.f, b + 1, 12); memcpy(m.u, b + 2, 12);
        memcpy(m.p, &rem, 12);
        memcpy((char*)m.p + 12, &cx, 2); memcpy((char*)m.p + 14, &cy, 2);
        rd<void (*)(uintptr_t, const void*, uint8_t, uint8_t, uint8_t)>(rd<uintptr_t>(e) + 0x170)(e, &m, 1, 1, warp ? 1 : 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool setTransform(uintptr_t e, V3 pos, Quat q, bool warp) {
    if (!finite3(pos)) return false;
    V3 b[3];
    basisFromQuat(q, b[0], b[1], b[2]);
    float cx = std::trunc(pos.x / 32.f), cy = std::trunc(pos.y / 32.f);  // as the game splits it
    return setMatrix(e, b, {pos.x - 32.f * cx, pos.y - 32.f * cy, pos.z}, (int16_t)cx, (int16_t)cy, warp);
}
uintptr_t skeletonOf(uintptr_t e) {
    __try { return fn<uintptr_t (*)(uintptr_t)>(S_PED_SKELETON.rva)(e); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// ---- models -----------------------------------------------------------------------------------------------
static uintptr_t archetype(uint64_t hash, uint32_t* id) {
    __try { return fn<uintptr_t (*)(uint64_t, uint32_t*, uint8_t)>(S_GET_ARCHETYPE_FROM_HASH.rva)(hash, id, 0); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
Model findModel(uint64_t hash) {
    Model m;
    m.id = 0x3FFFFF;
    m.ok = archetype(hash, &m.id) && (m.id & 0x3FFFFF) != 0x3FFFFF;
    return m;
}
uint16_t requestModel(uint32_t id) {
    uint16_t w = 0;
    uint32_t zero = 0;
    alignas(16) uint8_t z16[16] = {};
    __try {
        fn<void (*)(uint16_t*, const uint32_t*, void*, const uint32_t*, uint8_t, uint8_t, uint8_t, const void*)>(S_MODEL_REQUEST.rva)(
            &w, &id, base + 0xAAEB6EC, &zero, 6, 1, 0, z16);
    } __except (EXCEPTION_EXECUTE_HANDLER) { w = 0; }
    return w;
}
bool modelReady(uint32_t id, uint16_t req) {
    __try {
        if (fn<uint8_t (*)(uint32_t)>(S_HAS_MODEL_LOADED.rva)(id)) return true;
        return (req & 0x3FFF) && fn<uint8_t (*)(const uint16_t*)>(S_MODEL_REQUEST_LOADED.rva)(&req);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void releaseModel(uint16_t req) {
    if (!(req & 0x3FFF)) return;
    __try { fn<void (*)(uint16_t*)>(S_MODEL_REQUEST_RELEASE.rva)(&req); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// ---- deleting (making is in spawn.cpp)
void deleteEntity(uintptr_t e, Pool p) {
    uint32_t slot;
    if (!slotOf(p, e, &slot) || e == localPed()) return;
    Ent h = handleOf(e);
    if (!h) return;
    call(N::SET_ENTITY_VISIBLE, h, false);
    own([=] {
        uint32_t s;
        if (!slotOf(p, e, &s) || s != slot) return;
        call(N::AS_MISSION_ENTITY, h, true, true);
        alignas(16) Ent ref = h;
        call(p == Pool::Ped ? N::DELETE_PED : N::DELETE_VEHICLE, (void*)&ref);
    });
}

static std::vector<std::function<void()>> g_owned;
void own(std::function<void()> f) { g_owned.push_back(std::move(f)); }
void ownerPass() {
    serviceSpawns();
    auto todo = std::move(g_owned);
    g_owned.clear();
    for (auto& f : todo) f();
}

void noPopulationNow() {  // the game sets these again itself each frame
    for (uint64_t h : {N::DENSITY_PED, N::DENSITY_SCENARIO, N::DENSITY_AMBIENT, N::DENSITY_VEH, N::DENSITY_RANDOM_VEH, N::DENSITY_PARKED}) call(h, 0.f);
}
}  // namespace game
