// Recording a session: every game frame the place of nearby peds and vehicles and the game's camera, and at the pose
// rate their bodies, plus the game's sound.
#include "studio.h"
#include <thread>
#include <unordered_map>

namespace rec {
using namespace game;
struct Live { int track; uintptr_t ptr; uint32_t slot; Pool pool; int pose; float moved, posed, away; };  // when it last moved, its body was asked for; from the camera
static std::shared_ptr<Clip> g_clip;
static std::vector<Live> g_live;
static std::vector<audio::Cut> g_cuts;
static double g_start, g_lastTick, g_lastScan, g_lastPose, g_lastLights;
static float g_t;
static bool g_wantStart;
static int g_wantStop;  // 1 save, 2 throw away
static pose::Frame g_frame;
static std::atomic<int> g_saving{0};

bool active() { return g_clip != nullptr || g_wantStart; }
float elapsed() { return g_clip ? g_t : 0; }
size_t memory() { return g_clip ? g_clip->bytes() : 0; }
bool saving() { return g_saving > 0; }
void start() { if (!active()) g_wantStart = true; }
void stop(bool save) { if (g_clip) g_wantStop = save ? 1 : 2; g_wantStart = false; }

static void begin() {
    g_clip = std::make_shared<Clip>();
    Clip& c = *g_clip;
    GetLocalTime(&c.made);
    char b[64];
    snprintf(b, sizeof b, "Clip %04d-%02d-%02d %02d.%02d.%02d", c.made.wYear, c.made.wMonth, c.made.wDay, c.made.wHour, c.made.wMinute, c.made.wSecond);
    c.id = c.name = b;
    c.session = sessionId();
    c.h = call<int>(N::CLOCK_H);
    c.m = call<int>(N::CLOCK_M);
    c.s = call<int>(N::CLOCK_S);
    scene::readWeather(c.w1, c.w2, c.wp);
    g_live.clear();
    g_cuts.clear();
    g_t = 0;
    g_start = g_lastTick = nowSec();
    g_lastScan = g_lastPose = g_lastLights = 0;
    if (g_cfg.recordAudio) audio::startCapture();
    render::requestThumbnail();
    logf("recording started");
}

static void drop(size_t i) { pose::release(g_live[i].pose); g_live.erase(g_live.begin() + i); }

static void finish(bool save) {
    while (!g_live.empty()) drop(g_live.size() - 1);
    auto c = g_clip;
    g_clip = nullptr;
    auto sound = std::make_shared<audio::Pcm>(audio::stopCapture());
    if (!save || g_t < 0.5f) { logf("recording thrown away"); notify(save ? "Recording too short: not saved" : "Recording cancelled"); return; }
    c->duration = g_t;
    c->tracks.erase(std::remove_if(c->tracks.begin(), c->tracks.end(), [](const Track& t) { return t.x.size() < 2; }), c->tracks.end());
    c->peds = c->vehicles = 0;
    for (auto& t : c->tracks) (t.type ? c->vehicles : c->peds)++;
    c->thumb = render::takeThumbnail();
    size_t poses = 0;
    for (auto& t : c->tracks) poses += t.pose.times.size();
    logf("recording stopped: %.1f s, %zu tracks, %zu poses, %.1f MB in memory; pose routine calls %u, read %u", g_t, c->tracks.size(), poses,
         c->bytes() / 1048576.0, pose::calls.load(), pose::captured.load());
    notify("Saving clip...");
    g_saving++;
    std::thread([c, sound, cuts = g_cuts] {
        audio::removeCuts(*sound, cuts);
        if (!sound->samples.empty()) c->audio = audio::saveWav(clipsDir() / (wide(c->id) + L".wav"), *sound);
        steadyTimes(*c);
        extendTracks(*c);
        bool ok = saveClip(*c);
        Lock l(g_lock);
        g_saving--;
        ed::clipSaved(ok ? c : nullptr);
        notify(ok ? "Clip saved: " + c->name : "The clip could not be saved");
    }).detach();
}

static void scan(V3 around) {
    struct Cand { float d; uintptr_t p; Pool pool; uint32_t slot; };
    std::vector<Cand> peds, vehs;
    uintptr_t me = localPed();
    for (Pool pl : {Pool::Ped, Pool::Vehicle})
        for (uintptr_t e : live(pl)) {
            V3 p;
            Quat q;
            transformOf(e, p, q);
            float d = length(p - around);
            if (e == me) d = 0;
            uint32_t s;
            if (d > g_cfg.radius || !slotOf(pl, e, &s)) continue;
            (pl == Pool::Ped ? peds : vehs).push_back({d, e, pl, s});
        }
    auto nearest = [](const Cand& a, const Cand& b) { return a.d < b.d; };
    std::sort(peds.begin(), peds.end(), nearest);
    std::sort(vehs.begin(), vehs.end(), nearest);
    int room = g_cfg.maxPeds, vroom = g_cfg.maxVehicles;
    for (auto& l : g_live) (l.pool == Pool::Ped ? room : vroom)--;
    for (auto* list : {&peds, &vehs})
        for (auto& c : *list) {
            bool have = false;
            for (auto& l : g_live) have |= l.ptr == c.p && l.slot == c.slot;
            int& r = c.pool == Pool::Ped ? room : vroom;
            if (have) continue;
            if (r <= 0) {  // full: in place of the one farthest away
                int f = -1;
                for (int i = 0; i < (int)g_live.size(); i++)
                    if (g_live[i].pool == c.pool && g_live[i].ptr != me && (f < 0 || g_live[i].away > g_live[f].away)) f = i;
                if (f < 0 || g_live[f].away < c.d * 1.15f + 5) continue;
                drop(f);
                r++;
            }
            r--;
            int ti = -1;  // one that left and came back goes on in its own track
            for (int i = 0; i < (int)g_clip->tracks.size(); i++)
                if (g_clip->tracks[i].ptr == c.p && g_clip->tracks[i].slot == c.slot) ti = i;
            if (ti < 0) {
                ti = (int)g_clip->tracks.size();
                Track t;
                t.type = c.pool == Pool::Ped ? 0 : 1;
                t.player = c.p == me;
                t.model = modelOf(c.p);
                t.ptr = c.p;
                t.slot = c.slot;
                g_clip->tracks.push_back(std::move(t));
            }
            g_live.push_back({ti, c.p, c.slot, c.pool, pose::acquire(), g_t, -1, c.d});
        }
}

void tick() {
    if (g_wantStart && !g_clip) { g_wantStart = false; if (localPed()) begin(); else notify("Load into the game first"); }
    if (!g_clip) return;
    double now = nowSec(), dt = now - g_lastTick;
    if (dt > 0.4) {  // the game was paused or stuck: cut the time out of clip and sound
        g_cuts.push_back({g_lastTick + 0.02, now});
        dt = 0.02;
    }
    g_lastTick = now;
    g_t += (float)dt;

    V3 cp = call<V3>(N::FINAL_CAM_COORD), cr = call<V3>(N::FINAL_CAM_ROT, 2);
    float fov = call<float>(N::FINAL_CAM_FOV);
    if (finite3(cp) && finite3(cr)) g_clip->cam.push_back({g_t, cp, quatFromEuler(cr), fov > 1 && fov < 170 ? fov : 50.f});

    bool lightTime = g_t - g_lastLights > 0.08 || g_lastLights == 0;
    if (lightTime) g_lastLights = g_t + 1e-6;
    // the poses of the last frame and the places it was drawn at belong together
    for (size_t i = 0; i < g_live.size();) {
        Live& l = g_live[i];
        uint32_t s;
        if (!slotOf(l.pool, l.ptr, &s) || s != l.slot) { drop(i); continue; }
        Track& t = g_clip->tracks[l.track];
        XKey k{g_t};
        transformOf(l.ptr, k.p, k.q);
        l.away = length(k.p - cp);
        if (l.away > g_cfg.radius * 1.4f && l.ptr != localPed()) { drop(i); continue; }
        if (t.x.empty() || length(t.x.back().p - k.p) > 0.002f) l.moved = g_t;
        t.x.push_back(k);
        if (t.type && t.look.parts.empty() && g_t - t.x.front().t < 3) car::read(l.ptr, t.look);  // a new one gets its parts late
        if (t.type && lightTime) { uint32_t on = car::lights(l.ptr); if (t.lights.empty() || t.lights.back().on != on) t.lights.push_back({g_t, on}); }
        if (pose::takeCapture(l.pose, g_frame)) t.pose.add(g_t, g_frame);
        i++;
    }
    if (g_t - g_lastScan > 0.5 || g_lastScan == 0) { g_lastScan = g_t + 1e-6; scan(cp); }
    if (g_t - g_lastPose >= 1.0 / g_cfg.poseRate - 0.004 || g_lastPose == 0) {
        g_lastPose = g_t + 1e-6;
        for (auto& l : g_live) {
            if (l.pool == Pool::Vehicle && g_t - l.moved > 1 && l.posed >= 0 && g_t - l.posed < 0.5f) continue;  // parked
            l.posed = g_t;
            pose::setSkeleton(l.pose, skeletonOf(l.ptr)); pose::requestCapture(l.pose); }
    }

    if (g_t >= g_cfg.maxSeconds) { notify("Recording limit reached"); g_wantStop = 1; }
    static int every;
    if (++every % 120 == 0 && g_clip->bytes() > size_t(g_cfg.maxMemoryMB) << 20) { notify("Recording memory limit reached"); g_wantStop = 1; }
    if (g_wantStop) { finish(g_wantStop == 1); g_wantStop = 0; }
}
}  // namespace rec
