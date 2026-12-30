#include "game.h"
#include <psapi.h>
#include <unordered_map>

namespace game {
uint8_t* base;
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

bool waitForImage() {
    for (int i = 0; i < 9000; i++) {
        if (uint8_t* b = findImage()) {
            base = b;
            g_natives.clear();
            if (scanGuarded() && g_natives.size() > 1000) {
                logf("game image at %p, %zu natives bound", base, g_natives.size());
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

}  // namespace game
