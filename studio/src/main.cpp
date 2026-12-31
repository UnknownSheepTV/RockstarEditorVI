// Rockstar Editor VI, Photo Studio add-on: a STUDIO tab for the clip editor with the game's Photo Studio in it.
// Goes in larp's mods folder next to RockstarEditor.dll, whose file is not changed.
#include "studio.h"
#include "game.h"
#include <MinHook.h>
#include <fstream>
#include <intrin.h>

uint8_t* fork::mod;
Ui g_ui;
Now g_now;

// ---- the recording ----------------------------------------------------------------------------------------
namespace fork {
struct Tracks { uint8_t *begin, *end; };
constexpr size_t kTrackSize = 0x278;
int trackCount(const Clip* c) {
    Tracks t{};
    if (!c || !game::safeRead((const uint8_t*)c + 0xF8, &t, sizeof t) || t.end < t.begin) return 0;
    return int((t.end - t.begin) / kTrackSize);
}
bool trackIsVehicle(const Clip* c, int i) {
    Tracks t{};
    uint8_t v = 0;
    if (i < 0 || i >= trackCount(c) || !game::safeRead((const uint8_t*)c + 0xF8, &t, sizeof t)) return false;
    return game::safeRead(t.begin + kTrackSize * i, &v, 1) && v;
}
static bool trackRaw(const Clip* c, int i, float t, V3* p, Quat* q) {
    __try { return fn<bool (*)(const Clip*, int, float, V3*, Quat*)>(kTrack)(c, i, t, p, q); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// The editor's own lookup gives the place and a turn about the up axis.
bool track(const Clip* c, int i, float t, V3& p, Quat& q) {
    if (i < 0 || i >= trackCount(c)) return false;
    alignas(16) Quat r;
    alignas(16) V3 at;
    if (!trackRaw(c, i, t, &at, &r) || !finite3(at)) return false;
    p = at; q = normalize(r);
    return true;
}
std::string trackName(const Clip* c, int i) {
    alignas(16) uint8_t s[0x20];  // returned by hidden pointer
    if (i < 0 || i >= trackCount(c)) return "None";
    fn<std::string* (*)(void*, const Clip*, int)>(kTrackName)(s, c, i);
    std::string r = *(std::string*)s;
    ((std::string*)s)->~basic_string();
    return r;
}
}  // namespace fork
using namespace fork;

// ---- the project's setups ---------------------------------------------------------------------------------
struct ProjectHead { std::string file, name; };
static std::filesystem::path sidecar(const ProjectHead& p) {
    return p.file.empty() ? std::filesystem::path() : projectsDir() / (wide(p.file) + L".studio");  // a dot in the name is part of it
}
// The editor's screens: 0 to 2 are the main menu, the clips and the projects, 3 to 7 belong to the open project. Each time
// one is opened from the menu its settings are read anew: another project's, or ones that were not saved, must not stay.
static std::atomic<bool> g_have;
static void watchScreens() { if (at<int>(kScreen) <= 2) g_have = false; }
void changed() { at<uint8_t>(kDirty) = 1; }

static void load() {
    g_setups.clear();
    auto p = sidecar(at<ProjectHead>(kProject));
    if (p.empty()) return;  // a new one has none yet
    std::error_code ec;
    if (auto own = p; !std::filesystem::exists(own.replace_extension(L".rproj"), ec)) return;  // left over from a deleted project of this name
    std::ifstream f(p, std::ios::binary);
    if (!f) return;
    std::string text((std::istreambuf_iterator<char>(f)), {});
    g_setups = readSetups(text);
    logf("project \"%s\": studio settings of %zu clips read", utf8(p.stem().wstring()).c_str(), g_setups.size());
}
static void save() {
    auto p = sidecar(at<ProjectHead>(kProject));
    if (p.empty()) return;
    bool any = false;
    for (auto& s : g_setups) any |= !s.empty();
    std::error_code ec;
    if (!any && !std::filesystem::exists(p, ec)) return;
    auto tmp = p;
    tmp += L".tmp";
    std::string text = writeSetups(g_setups);
    { std::ofstream f(tmp, std::ios::binary); f << text; if (!f) { logf("the studio settings can't be written"); return; } }
    std::filesystem::rename(tmp, p, ec);
    logf("project \"%s\": studio settings %s", utf8(p.stem().wstring()).c_str(), ec ? "could not be saved" : "saved");
}
#ifdef STUDIO_DEV
void devSave() { save(); }
#endif
static void sync() {  // under g_lock, from either thread, while the editor holds still
    watchScreens();
    if (at<int>(kScreen) <= 2) return;
    auto& e = at<Entries>(kEntries);
    std::vector<Key> now;
    for (int i = 0; i < e.size(); i++) now.push_back({e.begin[i].clip, e.begin[i].in, e.begin[i].out});
    if (!g_have) { load(); g_have = true; }
    bool same = now.size() == g_setups.size();
    for (size_t i = 0; same && i < now.size(); i++) same = now[i].clip == g_setups[i].clip && now[i].in == g_setups[i].in && now[i].out == g_setups[i].out;
    if (!same) g_setups = matchSetups(g_setups, now);
}
void projectShown() { if (at<int>(kScreen) == 3 && !g_have) { Lock l(g_lock); sync(); } else watchScreens(); }  // picture thread
static int entryIndex(const Entry* p) {
    for (uint32_t v : {kEntries, kExportEntries}) {  // the export works on a copy of the project
        auto& e = at<Entries>(v);
        if (p >= e.begin && p < e.end) return int(p - e.begin);
    }
    return -1;
}
Setup* setupOf(const Entry* p) {
    int i = p ? entryIndex(p) : -1;
    return i >= 0 && i < (int)g_setups.size() && g_setups[i].clip == p->clip ? &g_setups[i] : nullptr;
}

// ---- game thread ------------------------------------------------------------------------------------------
struct ClipPtr { const Clip* clip; void* ref; };
static void (*g_show)(ClipPtr*, float, CamPose*, float, Entry*);
static uint64_t (*g_tick)(float);
static bool (*g_save)(void*);
static double g_shown;
static bool g_live;

static void hkShow(ClipPtr* clip, float t, CamPose* cam, float dt, Entry* e) {
    uintptr_t back = (uintptr_t)_ReturnAddress() - (uintptr_t)mod;
    const bool exporting = back > 0xC1470 && back < 0xC1835;
    if (clip && clip->clip) weapons::apply(clip->clip);
    g_show(clip, t, cam, dt, e);
    if (clip && clip->clip) weapons::hold(clip->clip, t);
    if (!clip || !clip->clip || !cam) return;
    Setup s;
    bool lamp = false, guide = false, choosing = false;
    int sel;
    {
        Lock l(g_lock);
        if (!exporting) sync();
        if (Setup* p = setupOf(e)) s = *p;
        else return;
        bool editing = !exporting && at<int>(kScreen) == 4 && g_ui.studio && at<int>(kTab) == 3 && !at<uint8_t>(kHideUi);
        choosing = editing && g_ui.objects && g_ui.objPage == 0;
        editing &= !g_ui.objects;
        lamp = editing && g_ui.page == 0 && g_ui.lamp;
        guide = editing && g_ui.page == 1 && g_ui.focusGuide;
        sel = g_ui.sel;
    }
    white::apply();
    lights::apply(s, clip->clip, t, *cam, lamp ? sel : -1);
    groups::apply(s.fx.world, s.fx.streets, s.fx.vehicles, lights::holder());
    sirens::apply(s.fx.sirens, clip->clip);
    effects::apply(s.fx, clip->clip, t, *cam, at<int>(kScriptCam), guide);
    objects::apply(e, clip->clip, t, *cam, choosing);
    g_live = true;
    g_shown = nowSec();
}
static uint64_t hkTick(float dt) {
#ifdef STUDIO_DEV
    devFrame(false);
    weapons::devTick();
#endif
    boards::report();
    watchScreens();
    double before = g_shown;
    uint64_t r = g_tick(dt);
    if (g_live && g_shown == before && (!at<uint8_t>(kOpen) || nowSec() - g_shown > 1.5)) {  // the scene is no longer shown
        lights::clear();
        white::clear();
        groups::clear();
        sirens::clear();
        effects::clear(-1);
        objects::clear();
        weapons::clear();
        g_live = false;
    }
    return r;
}
static bool hkSave(void* project) {
    bool ok = g_save(project);
    if (ok && project == mod + kProject) {
        Lock l(g_lock);
        sync();
        save();
    }
    return ok;
}

// ---- starting ---------------------------------------------------------------------------------------------
static bool known(uint8_t* m) {
    auto n = (IMAGE_NT_HEADERS64*)(m + ((IMAGE_DOS_HEADER*)m)->e_lfanew);
    return n->FileHeader.TimeDateStamp == kStamp && n->OptionalHeader.SizeOfImage == kImage;
}
template <class F> bool hook(uint32_t rva, F* f, F** orig) {
    return MH_CreateHook(mod + rva, (void*)f, (void**)orig) == MH_OK && MH_EnableHook(mod + rva) == MH_OK;
}
// While exporting, the editor makes F11 look pressed twice a second: that closed a warning in an older launcher. In this one
// F11 takes a screenshot, and its message ended up in the video. The key it compares with becomes one that doesn't exist.
static bool quietF11() {
    uint8_t* p = mod + kF11;
    static const uint8_t was[] = {0x83, 0xFF, 0x7A, 0x75, 0x0C};  // cmp edi, VK_F11; jne
    if (memcmp(p, was, sizeof was)) return false;
    DWORD old;
    if (!VirtualProtect(p + 2, 1, PAGE_EXECUTE_READWRITE, &old)) return false;
    p[2] = 0xFF;
    VirtualProtect(p + 2, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    return true;
}
static DWORD WINAPI start(void*) {
    for (int i = 0; i < 600 && !mod; i++) { mod = (uint8_t*)GetModuleHandleW(L"RockstarEditor.dll"); if (!mod) Sleep(200); }
    if (!mod) { logf("RockstarEditor.dll isn't loaded: nothing to add to"); return 0; }
    if (!known(mod)) { logf("this RockstarEditor.dll is another version than the one this add-on was made for: it stays off"); return 0; }
    logf("the editor is at %p", mod);
    if (!game::waitForImage()) return 0;
    if (MH_Initialize() != MH_OK) { logf("MinHook can't start"); return 0; }
    objects::makeRoom();
    Sleep(1500);  // the editor puts its own hooks in at this point
    white::install();
    lights::install();
    effects::install();
    groups::install();
    boards::install();
    objects::install();
    logf(quietF11() ? "no screenshots while exporting" : "the editor's F11 press could not be taken out");
    bool ok = hook(kShow, &hkShow, &g_show) && hook(kTick, &hkTick, &g_tick) && hook(kSaveProject, &hkSave, &g_save) && installPage();
    logf(ok ? "the Studio and Objects tabs are in" : "the tabs could not be put in");
    return 0;
}
BOOL APIENTRY DllMain(HMODULE m, DWORD why, void*) {
    if (why == DLL_PROCESS_ATTACH) {
        g_self = m;
        DisableThreadLibraryCalls(m);
        CloseHandle(CreateThread(nullptr, 0, start, nullptr, 0, nullptr));
    }
    return TRUE;
}
