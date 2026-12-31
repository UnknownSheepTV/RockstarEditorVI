// Testing only (cmake -DSTUDIO_DEV=ON): commands from RockstarEditor\studio-dev.txt next to the DLL, one per line, run once.
#include "studio.h"
#include "catalogue.h"
#include <MinHook.h>
#include <deque>
#include <fstream>
#include <sstream>
namespace sirens { void devState(int act); }
namespace white { extern std::atomic<bool> devOff; }
namespace lights { void devSweep(); extern bool devSlow; extern float devFar; extern int devShown, devDark, devMade, devMended; }
using namespace fork;
float g_devMouse[2] = {-1, -1};
bool g_devDown, g_devClick;
std::map<std::string, float> g_devVars;
std::map<int, float> g_devPotency;
std::map<std::string, float> g_devFx;

static LONG CALLBACK onFault(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    static std::atomic<int> told;
    HMODULE self;
    GetModuleHandleExW(6, (LPCWSTR)&onFault, &self);
    auto name = [&](uintptr_t p) -> std::string {
        char b[64];
        if (p - (uintptr_t)mod < kImage) snprintf(b, 64, "editor+%llX", (unsigned long long)(p - (uintptr_t)mod));
        else if (p - (uintptr_t)self < 0xA0000) snprintf(b, 64, "studio+%llX", (unsigned long long)(p - (uintptr_t)self));
        else return "";
        return b;
    };
    std::string s = name(e->ContextRecord->Rip);
    auto sp = (uintptr_t*)e->ContextRecord->Rsp;
    MEMORY_BASIC_INFORMATION mi{};
    VirtualQuery(sp, &mi, sizeof mi);
    auto end = (uintptr_t*)((uint8_t*)mi.BaseAddress + mi.RegionSize);
    int n = 0;
    std::string st;
    for (auto p = sp; p < end && p < sp + 1500 && n < 40; p++) if (auto w = name(*p); !w.empty()) { st += " " + w; n++; }
    if ((s.empty() && n < 6) || told++ > 6) return EXCEPTION_CONTINUE_SEARCH;
    logf("FAULT at %s (%llX) %s %llX\n  rcx %llX rdx %llX r8 %llX rax %llX\n  stack%s", s.c_str(), e->ContextRecord->Rip, e->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading",
         (unsigned long long)e->ExceptionRecord->ExceptionInformation[1], e->ContextRecord->Rcx, e->ContextRecord->Rdx, e->ContextRecord->R8, e->ContextRecord->Rax, st.c_str());
    return EXCEPTION_CONTINUE_SEARCH;
}
static PVOID g_veh = AddVectoredExceptionHandler(0, onFault);
namespace groups { extern std::atomic<int> devSeen[kCount + 1]; }
extern "C" __declspec(dllexport) DWORD WINAPI StudioOff(void*) { RemoveVectoredExceptionHandler(g_veh); return MH_DisableHook(MH_ALL_HOOKS); }  // before the next test build

void devFrame(bool ui) {  // from the picture thread (ui) and the game thread
    static std::deque<std::string> todo;
    static double next, wait;
    Lock l(g_lock);
    if (ui) g_devClick = false;
    if (nowSec() > next) {
        next = nowSec() + .1;
        auto p = dataDir() / L"studio-dev.txt";
        std::ifstream f(p);
        if (f) {
            for (std::string s; std::getline(f, s);) if (!s.empty()) todo.push_back(s);
            f.close();
            DeleteFileW(p.c_str());
        }
    }
    while (!todo.empty() && nowSec() >= wait) {
        std::istringstream s(todo.front());
        std::string c;
        s >> c;
        const bool game = c == "open" || c == "key" || c == "wait" || c == "overlay" || c == "drop" || c == "count" || c == "slow" || c == "far" || c == "gap" || c == "gun" || c == "siren";  // these work without the edit screen
        if (game == ui) return;
        logf("dev: %s", todo.front().c_str());
        todo.pop_front();
        if (c == "open") fn<void (*)(bool)>(0xCAB50)(false);
        else if (c == "overlay") at<uint8_t>(0x2662A9) = 0;
        else if (c == "far") s >> lights::devFar;
        else if (c == "guns") { int act = 0; s >> act; weapons::devState(act); }
        else if (c == "again") weapons::devAgain();
        else if (c == "siren") { int act = 0; s >> act; sirens::devState(act); }
        else if (c == "gun") { uint32_t w; while (s >> std::hex >> w) weapons::devMake(w); }
        else if (c == "slow") s >> lights::devSlow;
        else if (c == "white") { bool on; s >> on; white::devOff = !on; }
        else if (c == "gap") {
            logf("GAP %s: %d frames, %d without the light, made again %d, mended %d", lights::devSlow ? "old" : "new", lights::devShown, lights::devDark, lights::devMade, lights::devMended);
            lights::devShown = lights::devDark = lights::devMade = lights::devMended = 0;
        }
        else if (c == "drop") { std::lock_guard l(g_lock); for (auto& x : g_setups) x.lights.clear(); lights::devSweep(); }
        else if (c == "key") { int k; s >> std::hex >> k; at<int>(0x278EA0) = k; wait = nowSec() + .15; return; }
        else if (c == "wait") { double d; s >> d; wait = nowSec() + d; return; }
        else if (c == "studio") { at<int>(kTab) = 3; g_ui.studio = true; g_ui.objects = false; s >> g_ui.page; }
        else if (c == "objects") { at<int>(kTab) = 3; g_ui.studio = g_ui.objects = true; s >> g_ui.objPage >> g_ui.prop; }
        else if (c == "tab") { g_ui.studio = false; s >> at<int>(kTab); }
        else if (c == "time") { at<uint8_t>(0x24B7EC) = 0; s >> at<float>(kPlayhead); }
        else if (c == "play") { int v; s >> v; at<uint8_t>(0x24B7EC) = (uint8_t)v; }
        else if (c == "cam") {
            auto& p = at<CamPose>(kFlyCam);
            V3 e;
            s >> p.pos.x >> p.pos.y >> p.pos.z >> e.x >> e.z >> p.fov;
            p.q = quatFromEuler({e.x * kPi / 180, 0, e.z * kPi / 180});
            at<uint8_t>(kFlying) = 1;
        } else if (c == "ui") s >> g_ui.sel >> g_ui.guides >> g_ui.lamp >> g_ui.grid >> g_ui.frame >> g_ui.focusGuide;
        else if (c == "mouse") { int d; s >> g_devMouse[0] >> g_devMouse[1] >> d; g_devClick = d && !g_devDown; g_devDown = d != 0; wait = nowSec() + .1; return; }
        else if (c == "check") objects::devCheck();
        else if (c == "count") logf("COUNT %s", objects::devCount().c_str());
        else if (c == "props" && g_now.setup) {  // props <first of the list> <how many>: in a grid ahead of the camera
            int a = 0, n = 0;
            s >> a >> n;
            auto& v = g_now.setup->props;
            v.clear();
            const V3 f = rotate(g_now.cam.q, {0, 1, 0}), r = rotate(g_now.cam.q, {1, 0, 0});
            for (int i = 0; i < n && i < kMaxProps && a + i < kPropCount; i++) {
                Prop p;
                p.id = newPropId(); p.name = kProps[a + i]; p.model = modelHash(p.name);
                p.pos = g_now.cam.pos + f * (6.f + 2 * (i / 10)) + r * (i % 10 - 4.5f) + V3{0, 0, -1.2f};
                v.push_back(p);
            }
        }
        else if (c == "answer") { extern std::string g_devAnswer; std::getline(s >> std::ws, g_devAnswer); }
        else if (c == "save") { void devSave(); devSave(); }  // the settings file only, not the project
        else if (c == "moving") { int v; s >> v; g_ui.moving = v; at<uint8_t>(kMoving) = (uint8_t)v; }
        else if (c == "var") { std::string n; float v; if (s >> n >> v) g_devVars[n] = v; else g_devVars.clear(); }
        else if (c == "fx") { std::string n; float v; if (s >> n >> v) g_devFx[n] = v; }
        else if (c == "potency") { int n; float v; if (s >> n >> v) g_devPotency[n] = v; else g_devPotency.clear(); }
        else if (c == "setup" && g_now.setup) {  // the lines of a settings file, split by |
            std::string t;
            std::getline(s, t);
            for (char& x : t) if (x == '|') x = '\n';
            auto r = readSetups("rockstar-editor-vi-studio 1\nclip 0 1 x\n" + t);
            if (!r.empty()) { g_now.setup->lights = r[0].lights; g_now.setup->fx = r[0].fx; g_now.setup->props = r[0].props; }
        } else if (c == "info") {
            logf("groups: world %d, streets %d, vehicles %d, own %d", groups::devSeen[0].exchange(0), groups::devSeen[1].exchange(0), groups::devSeen[2].exchange(0), groups::devSeen[3].exchange(0));
            auto& p = at<CamPose>(kCam);
            V3 e = eulerFromQuat(p.q) * (180 / kPi);
            for (int i = 0; g_now.setup && i < (int)g_now.setup->props.size(); i++) {
                auto o = objects::seen(g_now.setup->props[i].id);
                logf("  object %d there %d state \"%s\" box %.2f %.2f %.2f to %.2f %.2f %.2f", i, o.there, o.state, o.lo.x, o.lo.y, o.lo.z, o.hi.x, o.hi.y, o.hi.z);
            }
            logf("  screen %d tab %d studio %d open %d entry %d of %d t %.3f fly %d moving %d cam %.2f %.2f %.2f pitch %.1f yaw %.1f fov %.1f script cam %d lights \"%s\"", at<int>(kScreen), at<int>(kTab),
                 g_ui.studio, at<uint8_t>(kOpen), at<int>(kEntry), at<Entries>(kEntries).size(), at<float>(kPlayhead), at<uint8_t>(kFlying), at<uint8_t>(kMoving), p.pos.x, p.pos.y, p.pos.z, e.x, e.z, p.fov, at<int>(kScriptCam), lights::state());
            for (int i = 0; g_now.clip && i < trackCount(g_now.clip); i++) {
                V3 a; Quat q;
                bool ok = track(g_now.clip, i, g_now.t, a, q);
                if (i < 6 || (ok && length(a - p.pos) < 15)) logf("  track %d %s there %d at %.2f %.2f %.2f yaw %.0f", i, trackName(g_now.clip, i).c_str(), ok, a.x, a.y, a.z, eulerFromQuat(q).z * 180 / kPi);
            }
            if (g_now.setup) logf("%s", writeSetups({*g_now.setup}).c_str());
        }
    }
}
