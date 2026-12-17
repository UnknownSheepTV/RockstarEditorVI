// The editor's state and its part of each game tick; start-up; test commands.
#include "studio.h"
#include "MinHook.h"
#include <fstream>
#include <sstream>
#include <thread>

static std::atomic<bool> g_dropOwner{false};
namespace ed {
void testUseLook();  // ui.cpp
State s;

// ---- clips in memory ----------------------------------------------------------------------------------------
struct Cached { std::shared_ptr<Clip> c; bool loading = false, failed = false; };
static std::map<std::string, Cached> g_cache;
std::shared_ptr<Clip> clip(const std::string& id, bool* failed) {
    Cached& e = g_cache[id];
    if (failed) *failed = e.failed;
    if (!e.c && !e.loading && !e.failed) {
        e.loading = true;
        std::thread([id] {
            auto c = loadClip(id);
            Lock l(g_lock);
            Cached& e = g_cache[id];
            e.loading = false;
            e.c = c;
            e.failed = !c;
            if (!c) logf("clip \"%s\" can't be read", id.c_str());
        }).detach();
    }
    return e.c;
}
void dropCache() {  // keeps what the project uses
    for (auto i = g_cache.begin(); i != g_cache.end();) {
        bool used = i->second.loading;
        for (auto& e : s.project.entries) used |= e.clip == i->first;
        i = used ? std::next(i) : g_cache.erase(i);
    }
}
void clipSaved(const std::shared_ptr<Clip>& c) {
    s.clipsStale = true;
    if (c) g_cache[c->id] = {c, false, false};
}

void toggle() { (s.open ? s.wantClose : s.wantOpen) = true; }

// ---- tick ---------------------------------------------------------------------------------------------------
static void sound(bool playing, const Entry* e, float t) {  // the clip's sound along with the picture
    static std::string clipId;
    static float speed, at;
    static bool on;
    static double since;
    if (!playing || !e) { if (on) audio::stop(); on = false; return; }
    float sp = e->speedAt(t) * s.scrub;
    double expect = at + (nowSec() - since) * speed;
    if (on && clipId == e->clip && speed == sp && std::abs(expect - t) < 0.15) return;
    audio::play(e->clip, t, sp, e->volume);
    clipId = e->clip;
    speed = sp;
    at = t;
    since = nowSec();
    on = true;
}

void tick(float dt) {
    if (s.wantOpen) {
        s.wantOpen = false;
        if (!s.open) {
            if (rec::active()) rec::stop(true);
            if (!game::localPed()) notify("Load into the game first");
            else if (!game::known) notify("This game build is not supported");
            else {
                scene::enter();
                s.open = true;
                s.screen = kMain;
                s.clipsStale = s.projectsStale = true;
                input::block = true;
                input::opened();
            }
        }
    }
    if (s.wantClose) {
        s.wantClose = false;
        if (s.open && !exporter::active()) {
            sound(false, nullptr, 0);
            scene::leave();
            s.open = s.playing = s.flying = false;
            input::block = false;
            g_cache.clear();
        }
    }
    scene::afterTick();
    if (!s.open) return;
    if (exporter::tick(dt)) { sound(false, nullptr, 0); return; }

    if (s.screen == kEdit && s.entry >= 0 && s.entry < (int)s.project.entries.size()) {
        Entry& e = s.project.entries[s.entry];
        auto c = clip(e.clip);
        if (!c) { scene::idle(); return; }
        if (s.playing) {
            s.t += dt * e.speedAt(s.t) * s.scrub;
            if (s.t >= e.out) { s.t = e.out; s.playing = false; }
        }
        s.t = std::clamp(s.t, 0.f, c->duration);
        s.cam = s.flying ? s.fly : evalCamera(e, *c, s.t, e.videoTime(s.t));
        if (!s.flying) s.fly = s.cam;
        scene::show(c, s.t, s.cam, s.playing ? e.speedAt(s.t) * s.scrub : 0.001f);
        sound(s.playing, &e, s.t);
        return;
    }
    if (s.screen == kPreview) {
        float len = s.project.length(), in;
        int i;
        if (s.playing) { s.t += dt; if (s.t >= len) { s.t = len; s.playing = false; } }
        if (s.project.find(std::clamp(s.t, 0.f, len), i, in)) {
            Entry& e = s.project.entries[i];
            if (auto c = clip(e.clip)) {
                float t = e.clipTime(in);
                s.entry = i;
                s.cam = evalCamera(e, *c, t, s.t);
                scene::show(c, t, s.cam, s.playing ? e.speedAt(t) : 0.001f);
                sound(s.playing, &e, t);
                return;
            }
        }
    }
    sound(false, nullptr, 0);
    scene::idle();
}

// ---- test commands (config.ini [dev] commands=1): lines of dev.txt, then the file is emptied -----------------------
extern int g_fakeKey;
}
namespace ed {
static void command(const std::string& line) {
    std::istringstream i(line);
    std::string c;
    i >> c;
    if (c.empty()) return;
    logf("dev: %s", line.c_str());
    if (c == "open") s.wantOpen = true;
    else if (c == "close") s.wantClose = true;
    else if (c == "owner") g_dropOwner = true;  // as if the owner thread had ended
    else if (c == "rec") rec::start();
    else if (c == "cars") scene::logCars();
    else if (c == "nopose") i >> scene::testNoPose;
    else if (c == "nat") {  // any native: id, then whole numbers or (with a point) floats
        std::string h, x;
        i >> h;
        game::Cells n;
        while (i >> x) x.find('.') != x.npos ? n.add(std::stof(x)) : n.add(std::stoi(x));
        alignas(16) uint64_t r[16] = {};
        game::callNative(strtoull(h.c_str(), nullptr, 16), n.c, n.n, r);
        logf("= %llX", r[0]);
    }
    else if (c == "wheels") { std::string n; i >> n; scene::dumpWheels(n); }
    else if (c == "nosettle") i >> scene::testNoSettle;
    else if (c == "restage") scene::restage();
    else if (c == "strays") scene::logStrays();
    else if (c == "uselook") { if (s.screen == kEdit) testUseLook(); }
    else if (c == "stop") rec::stop(true);
    else if (c == "key") { std::string k; i >> k; g_fakeKey = (int)strtol(k.c_str(), nullptr, 0); }
    else if (c == "screen") { int n; i >> n; s.screen = (Screen)n; }
    else if (c == "newest") {  // a project of the newest clip, in the clip editor
        auto l = listClips();
        if (l.empty()) return;
        s.project = {};
        s.project.name = "Test";
        Entry e;
        e.clip = l[0].id;
        e.name = l[0].name;
        e.out = l[0].duration;
        s.project.entries.push_back(e);
        s.entry = 0;
        s.t = 0;
        s.marker = -1;
        s.flying = false;
        s.screen = kEdit;
    } else if (c == "load") { std::string n; std::getline(i >> std::ws, n); if (loadProject(n, s.project)) { s.entry = 0; s.t = 0; s.screen = kEdit; } }
    else if (c == "seek") { i >> s.t; s.playing = false; }
    else if (c == "play") s.playing = true;
    else if (c == "pause") s.playing = false;
    else if (c == "vk") { std::string k; double d = 0.12; i >> k >> d; input::virtualKey((int)strtol(k.c_str(), nullptr, 0), d); }
    else if (c == "okey") { std::string k; double d = 0.2; i >> k >> d; input::otherKey((int)strtol(k.c_str(), nullptr, 0), d); }
    else if (c == "post") { std::string k; i >> k; input::postKey((int)strtol(k.c_str(), nullptr, 0)); }
    else if (c == "mouse") { int x, y; i >> x >> y; input::virtualMouse(x, y, false); }
    else if (c == "look") { int x, y; i >> x >> y; input::virtualMouse(x, y, true); }
    else if (c == "wheel") { int n; i >> n; input::virtualWheel(n); }
    else if (c == "orbit" && !s.project.entries.empty()) {  // markers on a half circle around the player: blend, count, radius
        Entry& e = s.project.entries[s.entry];
        auto cl = clip(e.clip);
        int blend = kSmooth, n = 4;
        float r = 4;
        i >> blend >> n >> r;
        if (!cl) return;
        int pl = -1;
        for (int k = 0; k < (int)cl->tracks.size(); k++) if (cl->tracks[k].player) pl = k;
        e.marks.clear();
        for (int k = 0; k < n; k++) {
            Marker m;
            m.t = e.in + (e.out - e.in) * k / std::max(1, n - 1) * 0.98f;
            m.free = true;
            m.blend = blend;
            V3 p;
            Quat y;
            if (!trackTarget(*cl, pl, m.t, p, y)) continue;
            float a = kPi * k / std::max(1, n - 1);
            m.pos = p + V3{std::cos(a) * r, std::sin(a) * r, 1.f};
            m.rot = eulerFromQuat(lookRotation(p + V3{0, 0, 0.4f} - m.pos));
            m.lookAt = pl;
            e.marks.push_back(m);
        }
    } else if (c == "export") {  // container codec fps samples height
        auto& x = exporter::cfg;
        i >> x.container >> x.codec >> x.fps >> x.samples >> x.height;
        s.screen = kExporting;
        exporter::start(s.project);
    } else if (c == "range" && !s.project.entries.empty()) i >> s.project.entries[0].in >> s.project.entries[0].out;
    else if (c == "info") {
        V3 p;
        Quat q;
        if (uintptr_t me = game::localPed()) game::transformOf(me, p, q);
        logf("info: player %.2f %.2f %.2f, camera %.2f %.2f %.2f, t %.2f, presents %llu, pose calls %u read %u written %u, %s", p.x, p.y, p.z, s.cam.pos.x, s.cam.pos.y, s.cam.pos.z, s.t,
             render::presents.load(), pose::calls.load(), pose::captured.load(), pose::replayed.load(), scene::status().c_str());
    }
}
static void devCommands() {
    static double next;
    if (!g_cfg.devCommands || nowSec() < next) return;
    next = nowSec() + 0.25;
    auto p = dataDir() / L"dev.txt";
    std::error_code ec;
    auto n = std::filesystem::file_size(p, ec);
    if (ec || n == 0) return;
    std::vector<std::string> lines;
    { std::ifstream f(p); std::string l; while (std::getline(f, l)) { if (!l.empty() && l.back() == '\r') l.pop_back(); lines.push_back(l); } }
    std::ofstream(p, std::ios::trunc);
    for (auto& l : lines) command(l);
}
void devTick() { devCommands(); }
}  // namespace ed
namespace ed { void devTick(); }

// ---- the tick: the game's scripts call PLAYER_PED_ID every frame, nearly always; the other two stand in when none does ----------------------------------------------
static game::Handler g_orig[3];
constexpr uint64_t kTickers[3] = {N::PLAYER_PED_ID, N::GET_GAME_TIMER, N::GET_FRAME_TIME};
static int g_firstBy[3];  // tests: which of them began the frames
static std::atomic<bool> g_in{false};

static void runTick() {
    static double last;
    double now = nowSec();
    float dt = last ? (float)std::min(now - last, 0.25) : 0.016f;
    last = now;
    Lock l(g_lock);
    if (g_cfg.devCommands) {  // how often this runs
        static double at;
        static int n;
        static uint32_t f0;
        static uint64_t p0;
        n++;
        if (now - at > 5) {
            uint32_t f = game::call<uint32_t>(N::GET_FRAME_COUNT);
            logf("rate: %u game frames, %d ticks, %llu presents in %.1f s; %s", f - f0, n, render::presents - p0, now - at, scene::spent(n).c_str());
            logf("rate by: %d %d %d", g_firstBy[0], g_firstBy[1], g_firstBy[2]);
            for (int& i : g_firstBy) i = 0;
            at = now; n = 0; f0 = f; p0 = render::presents;
        }
    }
    ed::devTick();
    rec::tick();
    ed::tick(dt);
}
static void tickGuarded() {
    static int faults;
    if (faults > 20) return;
    __try { runTick(); } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (++faults <= 20) logf("a tick faulted (0x%08X)%s", GetExceptionCode(), faults == 20 ? ": the mod stops" : "");
    }
}
static void ownerLocked() { Lock l(g_lock); game::ownerPass(); }
static void ownerGuarded() {
    static int faults;
    if (faults > 20) return;
    __try { ownerLocked(); } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (++faults <= 20) logf("an owner pass faulted (0x%08X)", GetExceptionCode());
    }
}
// The mod's frame runs at the first call of each game frame, from any thread. The owner (see game.h) is the oldest thread
// that keeps calling: scripts of places and events come and go, that one stays.
static void onCall(int by) {
    constexpr int WINDOW = 60;
    struct Seen { uint32_t last = ~0u; int n = 0; };
    static std::map<uint32_t, Seen> seen;
    static uint32_t frame = ~0u, owner;
    static int frames;
    uint32_t f = game::call<uint32_t>(N::GET_FRAME_COUNT), th = game::call<uint32_t>(N::THIS_THREAD);
    bool first = f != frame;
    if (first) {
        g_firstBy[by]++;
        frame = f;
        if (++frames > WINDOW) {
            if (g_dropOwner.exchange(false)) seen.erase(owner);
            if (!seen.count(owner)) {
                uint32_t next = 0;
                for (auto& t : seen) if (t.second.n >= WINDOW * 2 / 5) { next = t.first; break; }
                if (next) {
                    logf("script thread %u owns the mod's things (%d of %d frames)%s", next, seen[next].n, WINDOW, owner ? ", the one before has ended" : "");
                    bool had = owner != 0;
                    owner = next;
                    if (had) { Lock l(g_lock); scene::newOwner(); }
                }
            }
            seen.clear();
            frames = 1;
        }
    }
    Seen& t = seen[th];
    bool again = t.last == f;
    if (!again) { t.last = f; t.n++; }
    if (first && owner) tickGuarded();
    if (th == owner && !again) ownerGuarded();
}
template <int I> static void hkTicker(game::NativeContext* c) {
    bool idle = false;
    if (c->argc >= 0 && g_in.compare_exchange_strong(idle, true)) { onCall(I); g_in = false; }
    g_orig[I](c);
}

static DWORD WINAPI startThread(void*) {
    logf("Rockstar Editor VI 1.0, waiting for the game");
    input::install();
    if (!game::waitForImage()) return 0;
    void* t = game::nativeHandler(N::PLAYER_PED_ID);
    if (!t || !game::nativeHandler(N::GET_FRAME_COUNT) || !game::nativeHandler(N::THIS_THREAD)) { logf("the tick natives are missing: the mod stays off"); return 0; }
    if (game::known) pose::install();
    void* const hooks[3] = {(void*)&hkTicker<0>, (void*)&hkTicker<1>, (void*)&hkTicker<2>};
    for (int i = 0; i < 3; i++) {
        void* h = game::nativeHandler(kTickers[i]);
        if (!h) continue;
        MH_STATUS s = MH_CreateHook(h, hooks[i], (void**)&g_orig[i]);
        if (s == MH_OK) { game::replaceNative(kTickers[i], (void*)g_orig[i]); s = MH_EnableHook(h); }
        logf("tick hook %d: %s", i + 1, MH_StatusToString(s));
    }
    notify("Rockstar Editor VI ready");
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD why, void*) {
    if (why == DLL_PROCESS_ATTACH) {
        g_self = h;
        DisableThreadLibraryCalls(h);
        loadConfig();
        exporter::load();
        if (MH_Initialize() != MH_OK) { logf("MinHook did not start"); return TRUE; }
        render::installHooks();
        CreateThread(nullptr, 0, startThread, nullptr, 0, nullptr);
    }
    return TRUE;
}
