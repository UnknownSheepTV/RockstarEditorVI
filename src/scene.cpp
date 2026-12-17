// Playing a clip back in the world: the recorded peds and vehicles (the same ones while they are still there, new ones
// of the same model otherwise) are put where they were each frame, in the pose they had, and everything else is hidden.
#include "studio.h"
#include "sites.h"
#include "MinHook.h"
#include <fstream>
#include <unordered_map>

namespace scene {
using namespace game;
std::atomic<bool> hideHud{false};

struct Actor {
    int track = -1;
    Pool pool = Pool::Ped;
    uintptr_t ptr = 0;
    uint32_t slot = 0;
    bool spawned = false, visible = true, failed = false;
    Model model;
    uint16_t req = 0;
    int birth = 0;  // being created
    double born = -100;
    int tries = 0;
    double asked = 0;
    int pose = -1;
    V3 p0;  // where an adopted one was
    Quat q0;
    V3 last;
    bool here = false;                  // in the picture
    bool dressed = false;               // has its look
    int dressing = 0, checked = 0, settled = 0;
    float far_ = 1e9f;
    bool inView = false;
    double missing = 0;                 // since when the export waits for it
    bool given = false;                 // and no longer does
};
static bool g_open;
static std::shared_ptr<Clip> g_clip;
static std::vector<Actor> g_actors;
struct Hidden { uintptr_t p; uint32_t slot; Pool pool; Ent h; bool seen; };
static std::vector<Hidden> g_hidden;
static int g_cam;
static int g_tick;
static double g_clipAt;
static float g_at;  // where in the clip we are
// The game holds some 200 of a script's peds and vehicles, and a drive passes more: only those around this moment exist.
constexpr float kAhead = 5, kBehind = 2;
constexpr int kMost = 170;
static float away(const Track& t) { return std::max({0.f, t.begin() - g_at, g_at - t.end()}); }  // 0: it is there now
static bool wanted(const Track& t) { return !t.x.empty() && g_at > t.begin() - kAhead && g_at < t.end() + kBehind; }
static bool faraway(const Track& t) { return t.x.empty() || g_at < t.begin() - kAhead * 2 || g_at > t.end() + kBehind * 2; }
// the world as it was
static uintptr_t g_me;
static V3 g_mePos;
static Quat g_meQuat;
static Ent g_myVehicle;
static int g_h, g_m, g_s;
static uint32_t g_w1, g_w2;
static float g_wp;
static double g_unfreezeAt;
static Ent g_landing;
static std::vector<pose::Bone> g_bones;
static Mine g_mine;
static std::atomic<bool> g_restage{false};
const Mine& myCar() { return g_mine; }
void restage() { g_restage = true; }

// ---- HUD: the game draws its 2D UI from one list ------------------------------------------------------------
using DrawList = void (*)(void*);
static DrawList g_drawList;
static void hkDrawList(void* filter) { if (!hideHud.load(std::memory_order_relaxed)) g_drawList(filter); }
// The hook is there only while the editor is open: other mods (Menyoo's Hide HUD) want the same function, and refuse it
// when it is not as the game made it. One that came first is a jump through the 8 bytes behind it, which can be hooked too.
static void hudHook() {
    static bool on, bad;
    static double last;
    if (bad || !known) return;
    void* t = base + S_UI_EXEC_DRAW_LIST.rva;
    if (hideHud) {
        last = nowSec();
        if (on) return;
        static const uint8_t jump[6] = {0xFF, 0x25};
        uint8_t b[16];
        bool read = safeRead(t, b, 16), other = read && !memcmp(b, jump, 6);
        if (!read || (!other && memcmp(b, S_UI_EXEC_DRAW_LIST.b, 16))) { bad = true; logf("HUD hook: not the expected code, the HUD stays"); return; }
        MH_STATUS a = MH_CreateHook(t, (void*)&hkDrawList, (void**)&g_drawList);
        if (a == MH_OK) a = MH_EnableHook(t);
        on = a == MH_OK;
        bad = !on;
        logf("HUD hook: %s%s", MH_StatusToString(a), other ? ", over another mod's" : "");
    } else if (on && nowSec() - last > 1) {
        MH_STATUS a = MH_DisableHook(t);
        if (a == MH_OK) a = MH_RemoveHook(t);
        on = false;
        bad = a != MH_OK;
        logf("HUD hook taken out: %s", MH_StatusToString(a));
    }
}

void readWeather(uint32_t& w1, uint32_t& w2, float& pct) {
    alignas(16) uint32_t a[4] = {}, b[4] = {};
    alignas(16) float p[4] = {};
    call(N::GET_WEATHER, (void*)a, (void*)b, (void*)p);
    w1 = a[0]; w2 = b[0]; pct = p[0];
}
static void setWeather(uint32_t w1, uint32_t w2, float pct, bool freeze) { if (w1) call(N::SET_WEATHER, w1, w2 ? w2 : w1, std::clamp(pct, 0.f, 1.f), freeze); }

static bool alive(const Actor& a) { uint32_t s; return a.ptr && slotOf(a.pool, a.ptr, &s) && s == a.slot; }

static void hold(Actor& a) {  // the game's own hands off
    Ent h = handleOf(a.ptr);
    own([h] { call(N::AS_MISSION_ENTITY, h, true, true); });
    if (a.pool == Pool::Ped) {
        if (call<bool>(N::IS_IN_VEHICLE, h, false, false, false)) call(N::CLEAR_TASKS_NOW, h, false, false);
        call(N::BLOCK_EVENTS, h, true);
        call(N::CAN_RAGDOLL, h, false);
    }
    call(N::SET_ENTITY_INVINCIBLE, h, true);
    call(N::FREEZE_ENTITY, h, true);
    call(N::SET_ENTITY_COLLISION, h, false, false, false);
    call(N::SET_ENTITY_VISIBLE, h, true);
    if (a.spawned) call(N::SET_ENTITY_ALPHA, h, 255, false);
    a.visible = true;
    a.pose = pose::acquire();
}
static void loose(Ent h, bool ped) {
    call(N::SET_ENTITY_COLLISION, h, true, true, false);
    call(N::FREEZE_ENTITY, h, false);
    call(N::SET_ENTITY_INVINCIBLE, h, false);
    if (ped) { call(N::BLOCK_EVENTS, h, false); call(N::CAN_RAGDOLL, h, true); }
}
static void let(Actor& a) {
    pose::release(a.pose);
    a.pose = -1;
    releaseModel(a.req);
    a.req = 0;
    if (a.birth) dropSpawn(a.birth);
    a.birth = 0;
    if (!alive(a)) { a.ptr = 0; return; }
    if (a.spawned) { deleteEntity(a.ptr, a.pool); a.ptr = 0; return; }
    Ent h = handleOf(a.ptr);
    if (a.pool == Pool::Vehicle) { if (!g_clip->tracks[a.track].lights.empty()) car::freeLights(a.ptr); }
    call(N::SET_ENTITY_VISIBLE, h, true);
    if (a.ptr != g_me) {  // the player is put back in leave()
        setTransform(a.ptr, a.p0, a.q0, true);
        loose(h, a.pool == Pool::Ped);
        own([h] { alignas(16) Ent ref = h; call(N::NO_LONGER_NEEDED, (void*)&ref); });
    }
    a.ptr = 0;
}

static void adoptOrPrepare(Actor& a, const Track& t) {
    uint32_t s;
    uintptr_t me = localPed();
    if (t.player && me && modelOf(me) == t.model) { a.ptr = me; slotOf(Pool::Ped, me, &a.slot); }
    else if (!t.player && g_clip->session == sessionId() && slotOf(a.pool, t.ptr, &s) && s == t.slot && modelOf(t.ptr) == t.model && t.ptr != me) {
        car::Look now;  // one that was changed since stays as it is, and another plays the part
        if (t.look.parts.empty() || !car::read(t.ptr, now) || now == t.look) { a.ptr = t.ptr; a.slot = s; a.dressed = true; }
    }
    if (a.ptr) { transformOf(a.ptr, a.p0, a.q0); hold(a); return; }
    a.model = findModel(t.model);
    if (!a.model.ok) { a.failed = true; logf("model 0x%016llX is not in this game", t.model); return; }
    a.req = requestModel(a.model.id);
    a.asked = nowSec();
}

static void setClip(const std::shared_ptr<Clip>& c) {
    for (auto& a : g_actors) let(a);
    g_actors.clear();
    g_clip = c;
    g_clipAt = nowSec();
    if (!c) return;
    call(N::SET_CLOCK_TIME, c->h, c->m, c->s, false);
    setWeather(c->w1, c->w2, c->wp, true);
    for (int i = 0; i < (int)c->tracks.size(); i++) {
        Actor a;
        a.track = i;
        a.pool = c->tracks[i].type ? Pool::Vehicle : Pool::Ped;
        adoptOrPrepare(a, c->tracks[i]);
        g_actors.push_back(a);
    }
    int adopted = 0;
    for (auto& a : g_actors) adopted += a.ptr != 0;
    logf("clip \"%s\" on stage: %zu actors, %d of them still here", c->name.c_str(), g_actors.size(), adopted);
}

bool isOpen() { return g_open; }

void enter() {
    if (g_open) return;
    g_open = true;
    g_me = localPed();
    g_mine = {};
    if (g_me) {
        transformOf(g_me, g_mePos, g_meQuat);
        Ent h = handleOf(g_me);
        g_myVehicle = {};
        if (call<bool>(N::IS_IN_VEHICLE, h, false, false, false)) {  // which one: the nearest, whose box the player is in
            float best = 4;
            for (uintptr_t v : live(Pool::Vehicle)) {
                V3 p;
                Quat q;
                transformOf(v, p, q);
                if (length(p - g_mePos) < best) { best = length(p - g_mePos); g_myVehicle = handleOf(v); }
            }
        }
        uintptr_t car = 0;
        float best = 15;
        for (uintptr_t v : live(Pool::Vehicle)) {
            V3 p;
            Quat q;
            transformOf(v, p, q);
            if (length(p - g_mePos) < best) { best = length(p - g_mePos); car = v; }
        }
        if (car && car::read(car, g_mine.look)) g_mine.model = modelOf(car);
        call(N::SET_ENTITY_INVINCIBLE, h, true);
        call(N::FREEZE_ENTITY, h, true);
    }
    g_h = call<int>(N::CLOCK_H); g_m = call<int>(N::CLOCK_M); g_s = call<int>(N::CLOCK_S);
    readWeather(g_w1, g_w2, g_wp);
    call(N::PAUSE_CLOCK, true, false);
    own([] { call(N::NO_ROAD_POPULATION, true, true); });
    hideHud = true;
    logf("editor opened at %.1f %.1f %.1f", g_mePos.x, g_mePos.y, g_mePos.z);
}

void leave() {
    if (!g_open) return;
    setClip(nullptr);
    for (auto& h : g_hidden) {
        uint32_t s;
        if (!slotOf(h.pool, h.p, &s) || s != h.slot || h.p == g_me) continue;
        call(N::FREEZE_ENTITY, h.h, false);
        if (h.seen) call(N::SET_ENTITY_VISIBLE, h.h, true);
    }
    g_hidden.clear();
    if (g_cam) {
        own([c = g_cam] {
            call(N::SET_CAM_ACTIVE, c, false);
            call(N::RENDER_SCRIPT_CAMS, false, false, 0, true, false, 0);
            call(N::DESTROY_CAM, c, false);
        });
        g_cam = 0;
    }
    own([] { call(N::CLEAR_FOCUS); call(N::ROAD_POPULATION); });
    call(N::SET_TIME_SCALE, 1.f);
    call(N::SET_CLOCK_TIME, g_h, g_m, g_s, false);
    call(N::PAUSE_CLOCK, false, false);
    setWeather(g_w1, g_w2, g_wp, false);
    call(0x9001C33C7F5C670Eull);  // CLEAR_OVERRIDE_WEATHER
    if (g_me && slotOf(Pool::Ped, g_me, nullptr)) {
        setTransform(g_me, g_mePos, g_meQuat, true);
        g_landing = handleOf(g_me);
        call(N::SET_ENTITY_VISIBLE, g_landing, true);
        g_unfreezeAt = nowSec() + 1.5;  // once the ground is there again
    }
    hideHud = false;
    g_open = false;
    logf("editor closed");
}

void afterTick() {
    hudHook();
    if (g_unfreezeAt == 0 || g_open || nowSec() < g_unfreezeAt) return;
    g_unfreezeAt = 0;
    if (!call<bool>(N::ENTITY_EXISTS, g_landing)) return;
    loose(g_landing, true);
    if (g_myVehicle && call<bool>(N::ENTITY_EXISTS, g_myVehicle)) call(0x61E3F9C208A4F29Dull, g_landing, g_myVehicle, -1);  // SET_PED_INTO_VEHICLE
}

// The game's own traffic and people go on living as the clip plays, new ones come, and it shows hidden ones again when it
// likes: every frame whatever is not of the clip is out of sight and held where it is.
static int g_newSeen, g_reshown;  // tests
static int g_near[2][4];
static void countNear(uintptr_t e, Pool pl) { V3 p, c = call<V3>(N::FINAL_CAM_COORD); Quat q; transformOf(e, p, q); float d = length(p - c); g_near[pl == Pool::Vehicle][d < 50 ? 0 : d < 100 ? 1 : d < 200 ? 2 : 3]++; }
static void hideOthers() {
    static std::unordered_map<uintptr_t, size_t> at;
    static std::unordered_map<uintptr_t, bool> ours;
    at.clear();
    ours.clear();
    for (auto& a : g_actors) if (a.ptr) ours[a.ptr] = true;
    g_hidden.erase(std::remove_if(g_hidden.begin(), g_hidden.end(), [](const Hidden& h) { uint32_t s; return !slotOf(h.pool, h.p, &s) || s != h.slot || ours.count(h.p); }), g_hidden.end());
    for (size_t i = 0; i < g_hidden.size(); i++) at[g_hidden[i].p] = i;
    for (Pool pl : {Pool::Ped, Pool::Vehicle})
        for (uintptr_t e : live(pl)) {
            if (ours.count(e)) continue;
            auto i = at.find(e);
            Ent h;
            if (i != at.end()) h = g_hidden[i->second].h;
            else {
                uint32_t s;
                if (!slotOf(pl, e, &s)) continue;
                h = handleOf(e);
                if (!h) continue;
                bool seen = call<bool>(N::IS_ENTITY_VISIBLE, h);
                g_hidden.push_back({e, s, pl, h, seen});
                call(N::FREEZE_ENTITY, h, true);
                if (seen) { g_newSeen++; countNear(e, pl); call(N::SET_ENTITY_VISIBLE, h, false); }
                continue;
            }
            if (!call<bool>(N::IS_ENTITY_VISIBLE, h)) continue;
            g_reshown++;
            countNear(e, pl);
            g_hidden[i->second].seen = true;
            call(N::FREEZE_ENTITY, h, true);
            call(N::SET_ENTITY_VISIBLE, h, false);
        }
}

static void still(float scale) {
    call(N::SET_TIME_SCALE, std::clamp(scale, 0.001f, 1.f));
    noPopulationNow();
}
bool testNoPose, testNoSettle;
static double g_spent[4];  // tests: seconds in placing, posing, the rest of the actors, hiding
std::string spent(int ticks) {
    char b[96];
    snprintf(b, sizeof b, "place %.1f pose %.1f actors %.1f hide %.1f ms", g_spent[0] * 1e3 / ticks, g_spent[1] * 1e3 / ticks, g_spent[2] * 1e3 / ticks, g_spent[3] * 1e3 / ticks);
    for (double& s : g_spent) s = 0;
    return b;
}
void idle() {
    if (!g_open) return;
    hideHud = true;
    still(0.001f);
}

// the thread the camera and the actors belonged to has ended: everything again in the new one's name
void newOwner() {
    if (!g_open) return;
    own([c = g_cam] { if (c) call(N::DESTROY_CAM, c, false); });
    g_cam = 0;
    for (auto& a : g_actors) if (alive(a) && a.ptr != g_me) own([h = handleOf(a.ptr)] { call(N::AS_MISSION_ENTITY, h, true, true); });
}

static void camera(const CamPose& c) {
    static bool asked, focusAsked;
    static V3 focus;
    static const bool canAsk = nativeHandler(0x89B028FBEAC52BA8ull) != nullptr;  // DOES_CAM_EXIST
    if (g_cam && canAsk && !call<bool>(0x89B028FBEAC52BA8ull, g_cam)) { logf("camera %d is gone", g_cam); g_cam = 0; }
    if (!g_cam) {
        if (!asked) own([] {
            asked = false;
            if (!g_open) return;
            g_cam = call<int>(N::CREATE_CAMERA, 0x019286A9u, false);  // DEFAULT_SCRIPTED_CAMERA
            if (!g_cam) { static bool said; if (!said) logf("the game made no camera"); said = true; return; }
            call(N::SET_CAM_ACTIVE, g_cam, true);
            logf("camera %d", g_cam);
        });
        asked = true;
        return;
    }
    call(N::SET_CAM_COORD, g_cam, c.pos, false);
    call(N::SET_CAM_ROT, g_cam, eulerFromQuat(c.rot), 2, false);
    call(N::SET_CAM_FOV, g_cam, c.fov);
    if (c.focus > 0) call(N::SET_CAM_FOCUS_DISTANCE, g_cam, c.focus);
    if (!call<bool>(N::IS_CAM_RENDERING, g_cam) && !asked) {  // the first time, and when a script took it away
        asked = true;
        own([] {
            asked = false;
            if (!g_open || !g_cam) return;
            call(N::SET_CAM_ACTIVE, g_cam, true);
            call(N::RENDER_SCRIPT_CAMS, true, false, 0, true, false, 0);
        });
    }
    focus = c.pos;
    if (!focusAsked) own([] { focusAsked = false; if (g_open) call(N::SET_FOCUS, focus, V3{}); });
    focusAsked = true;
}

// A vehicle's look and lights.
static void keepCar(Actor& a, const Track& tr, float t, float far_) {
    a.far_ = far_;
    if (!a.dressed && g_tick % 4 == 0) {
        int left = tr.look.parts.empty() ? 0 : car::dress(a.ptr, tr.look);
        if (left <= 0 || ++a.dressing > 40) {
            a.dressed = true;
            if (left) logf("vehicle %d: its look could not be restored in full (%d parts)", a.track, left);
        }
    }
    if (a.dressed && a.spawned && far_ < 60 && (g_tick + a.track) % 15 == 0) car::setPlate(a.ptr, tr.look);
    if (!tr.lights.empty() && g_tick - a.checked >= 10) {
        a.checked = g_tick;
        uint32_t want = tr.lightsAt(t), now = car::lights(a.ptr);
        if (want != now) car::setLights(a.ptr, want, now);
    }
}

static bool fadingIn();
void show(const std::shared_ptr<Clip>& c, float t, const CamPose& cam, float timeScale) {
    if (!g_open) return;
    if (g_restage.exchange(false)) setClip(nullptr);
    if (c != g_clip) setClip(c);
    hideHud = true;
    g_at = t;
    still(timeScale < 0.01f && fadingIn() ? 1.f : timeScale);  // while it plays the time they need passes anyway
    camera(cam);
    double began = nowSec(), placed = 0, posed = 0;
    // one new one a frame: the one needed first, and of those the nearest
    auto need = [&](const Track& tr) {
        V3 p;
        Quat q;
        if (tr.player) return -1.f;
        if (!tr.at(t, p, q)) p = t < tr.first() ? tr.x.front().p : tr.x.back().p;
        return away(tr) * 40 + length(p - cam.pos);
    };
    Actor* next = nullptr;
    float nextNeed = 0;
    int births = 0, there = 0;
    for (auto& a : g_actors) {
        const Track& tr = c->tracks[a.track];
        births += a.birth != 0;
        there += a.ptr || a.birth;
        if (a.ptr || a.birth || a.failed || !a.model.ok || !wanted(tr)) continue;
        if (!a.req) { a.req = requestModel(a.model.id); a.asked = nowSec(); }  // let go before
        if (!modelReady(a.model.id, a.req)) { if (nowSec() - std::max(a.asked, g_clipAt) > 60) { a.failed = true; logf("model 0x%016llX did not load", tr.model); } continue; }
        float n = need(tr);
        if (!next || n < nextNeed) { next = &a; nextNeed = n; }
    }
    if (next && there >= kMost) {  // the game has no room for more: in place of the one needed least
        Actor* least = nullptr;
        float most = nextNeed + 20;
        for (auto& a : g_actors)
            if (a.spawned && a.ptr && !a.inView) { float n = need(c->tracks[a.track]); if (n > most) { most = n; least = &a; } }
        if (least) { let(*least); least->spawned = false; least->visible = true; least->here = false; }
        next = nullptr;
    }
    if (next && births < 12) {
        const Track& tr = c->tracks[next->track];
        V3 p;
        Quat q;
        next->birth = beginSpawn(next->pool, tr.model, tr.at(t, p, q) ? p : g_at > tr.last() ? tr.x.back().p : tr.x.front().p, 0);
    }
    for (auto& a : g_actors) {
        const Track& tr = c->tracks[a.track];
        if ((a.spawned || a.birth) && faraway(tr)) { let(a); a.spawned = false; a.visible = true; a.here = false; continue; }
        V3 p;
        Quat q;
        bool here = a.here = tr.at(t, p, q);
        if (a.ptr && !alive(a)) {  // the game took it away: make another
            pose::release(a.pose);
            a.pose = -1;
            a.ptr = 0;
            a.spawned = false;
            if (tr.player) continue;
            a.model = findModel(tr.model);
            if (a.model.ok && !a.req) a.req = requestModel(a.model.id);
            a.asked = nowSec();
        }
        if (!a.ptr && a.birth) {
            uintptr_t e = 0;
            int r = pollSpawn(a.birth, &e);
            if (r) a.birth = 0;
            if (r > 0 && slotOf(a.pool, e, &a.slot)) { a.ptr = e; a.spawned = true; a.born = nowSec(); a.dressed = a.given = false; a.dressing = a.settled = 0; a.missing = 0; hold(a); }
            else if (r && a.tries++ < 2) a.asked = nowSec();
            else if (r) { a.failed = true; logf("the game made no %s of model 0x%016llX", a.pool == Pool::Ped ? "ped" : "vehicle", tr.model); }
        }
        if (!a.ptr) continue;
        a.inView = here && [&] { V3 to = p - cam.pos; return length(to) > 0.1f && rotate(cam.rot, {0, 1, 0}).x * to.x + rotate(cam.rot, {0, 1, 0}).y * to.y + rotate(cam.rot, {0, 1, 0}).z * to.z > 0.8f * length(to); }();
        if (tr.type) keepCar(a, tr, t, length((here ? p : tr.x.front().p) - cam.pos));
        if (here != a.visible) { call(N::SET_ENTITY_VISIBLE, handleOf(a.ptr), here); a.visible = here; }
        // A new vehicle's tyres may be drawn far from its wheels after a while, unless it was put somewhere anew once it
        // was complete: done twice, as a rule before it comes into the picture.
        bool settle = tr.type && a.spawned && a.dressed && a.settled < 2 && nowSec() - a.born > 0.8 + a.settled && !testNoSettle;
        a.settled += settle;
        if (!here) {
            pose::clearReplay(a.pose);
            if (settle) { const XKey& k = t < tr.first() ? tr.x.front() : tr.x.back(); setTransform(a.ptr, k.p, k.q, true); a.last = k.p; }
            continue;
        }
        double t0 = nowSec();
        setTransform(a.ptr, p, q, settle || length(p - a.last) > 5.f);
        double t1 = nowSec();
        placed += t1 - t0;
        a.last = p;
        if (testNoPose && tr.type) { pose::clearReplay(a.pose); continue; }
        if (tr.pose.sample(t, g_bones)) {
            pose::setSkeleton(a.pose, skeletonOf(a.ptr));
            pose::setReplay(a.pose, tr.pose.layout, g_bones);
        }
        posed += nowSec() - t1;
    }
    g_tick++;
    double done = nowSec();
    g_spent[0] += placed;
    g_spent[1] += posed;
    g_spent[2] += done - began - placed - posed;
    hideOthers();
    g_spent[3] += nowSec() - done;
}

// The game fades new entities in over game time: it runs normally until they are there (everything recorded is held anyway).
static bool fadingIn() {
    for (auto& a : g_actors) if (a.birth || nowSec() - a.born < 2) return true;
    return false;
}
void dumpWheels(const std::string& name) {  // tests: the nearest car's wheels, as they are in memory
    const Actor* b = nullptr;
    for (auto& a : g_actors) if (a.pool == Pool::Vehicle && a.ptr && a.here && (!b || a.far_ < b->far_)) b = &a;
    if (!b) return;
    auto c = fn<uint8_t* (*)(uint32_t)>(0x515D910)(rd<uint32_t>(b->ptr + 0x9C));
    uint8_t head[0x100] = {};
    if (!c || !safeRead(c, head, sizeof head)) { logf("no wheels"); return; }
    uint32_t n;
    uint64_t list;
    memcpy(&n, head + 0x94, 4);
    memcpy(&list, head + 0x98, 8);
    logf("wheels of vehicle %d: component %p, count %u, list %llX, pose keys %zu bones %u", b->track, c, n, list, g_clip->tracks[b->track].pose.times.size(), g_clip->tracks[b->track].pose.layout.bones);
    std::ofstream o(dataDir() / wide(name + ".bin"), std::ios::binary);
    static uint8_t w[0x1400];
    for (int i = 0; i < 4 && i < (int)(n & 0xFF); i++) {
        uint64_t p = 0;
        memset(w, 0, sizeof w);
        safeRead((void*)(list + i * 8), &p, 8);
        safeRead((void*)p, w, sizeof w);
        o.write((char*)w, sizeof w);
    }
}
void logCars() {
    auto say = [](const char* w, int i, uintptr_t v, const car::Look* want, uint32_t wantLights) {
        car::Look l;
        bool ok = car::read(v, l);
        int more = 0, less = 0;
        if (want) { for (auto p : want->parts) more += !std::binary_search(l.parts.begin(), l.parts.end(), p); for (auto p : l.parts) less += !std::binary_search(want->parts.begin(), want->parts.end(), p); }
        logf("%s %d model %016llX: read %d, %zu parts, kit %08X preset %08X plate \"%.8s\" lights %03X detail %d | wanted %zu parts, %d missing, %d too many, plate \"%.8s\", lights %03X", w, i, modelOf(v), ok, l.parts.size(), l.kit, l.preset,
             l.plate, car::lights(v), car::detail(v), want ? want->parts.size() : 0, more, less, want ? want->plate : "", wantLights);
    };
    if (!g_open) { int i = 0; for (uintptr_t v : live(Pool::Vehicle)) if (i < 12) say("world car", i++, v, nullptr, 0); return; }
    for (auto& a : g_actors) if (a.pool == Pool::Vehicle && a.ptr && a.here) { auto& t = g_clip->tracks[a.track]; say(a.spawned ? "new car" : "same car", a.track, a.ptr, &t.look, t.lightsAt(g_at)); logf("   %.0f m away, dressed %d after %d steps", a.far_, a.dressed, a.dressing); }
}
// what is in the world and not of the clip
void logStrays() {
    static std::map<uintptr_t, V3> was;
    int n[2] = {}, seen[2] = {}, moving[2] = {}, noHandle[2] = {}, known_ = 0;
    V3 cam = call<V3>(N::FINAL_CAM_COORD);
    for (Pool pl : {Pool::Ped, Pool::Vehicle})
        for (uintptr_t e : live(pl)) {
            bool ours = false;
            for (auto& a : g_actors) ours |= a.ptr == e;
            if (ours) continue;
            int k = pl == Pool::Vehicle;
            n[k]++;
            Ent h = handleOf(e);
            bool vis = h && call<bool>(N::IS_ENTITY_VISIBLE, h), hid = false;
            for (auto& x : g_hidden) hid |= x.p == e;
            V3 p;
            Quat q;
            transformOf(e, p, q);
            bool mv = was.count(e) && length(was[e] - p) > 0.05f;
            was[e] = p;
            noHandle[k] += !h; seen[k] += vis; moving[k] += mv; known_ += hid && vis;
            if (vis && k) logf("stray vehicle %p %.0f m from the camera, hidden before %d, moving %d, model %016llX", (void*)e, length(p - cam), hid, mv, modelOf(e));
        }
    logf("since the last time: %d new ones were visible, %d shown again by the game", g_newSeen, g_reshown);
    for (auto& n : g_near) { logf("  %s: under 50 m %d, 100 m %d, 200 m %d, farther %d", &n == g_near ? "peds" : "vehicles", n[0], n[1], n[2], n[3]); n[0] = n[1] = n[2] = n[3] = 0; }
    g_newSeen = g_reshown = 0;
    logf("strays: peds %d (visible %d, moving %d, no handle %d), vehicles %d (visible %d, moving %d, no handle %d); %d visible again after hiding", n[0], seen[0], moving[0], noHandle[0], n[1], seen[1], moving[1], noHandle[1], known_);
}
// The game draws a car at level 0 up to some 12 m, 1 to 60 m, then 2 and 3: one far coarser than that is not loaded yet.
// (Those out of view are left coarse.)
static bool coarse(const Actor& a) { if (!a.inView) return false; int d = car::detail(a.ptr); return (a.far_ < 20 && d >= 2) || (a.far_ < 35 && d >= 3); }
static bool full() { int n = 0; for (auto& a : g_actors) n += a.ptr || a.birth; return n >= kMost - 1; }
bool complete() {
    if (!g_clip) return false;
    const bool noRoom = full();
    bool all = true;
    for (auto& a : g_actors) {
        const Track& tr = g_clip->tracks[a.track];
        if (a.failed || a.given || away(tr) > 0.2f || (!a.ptr && !a.model.ok)) continue;
        bool done = a.dressed && (!a.spawned || a.settled >= 2);
        if (a.ptr && !a.inView && done) { a.missing = 0; continue; }
        const char* why = !a.ptr ? "not there" : !tr.type ? nullptr : !done ? "without its look" : a.here && coarse(a) ? "in low detail" : nullptr;
        if (why && !a.missing) logf("waiting for %s %d, %s, %.0f m away, at %.2f s", tr.type ? "vehicle" : "person", a.track, why, a.far_, g_at);
        if (!why) { a.missing = 0; continue; }
        if (!a.missing) a.missing = nowSec();
        if (nowSec() - a.missing > (a.ptr ? 5 : noRoom ? 1 : 15)) { a.given = true; logf("%s %d stays %s at %.2f s: not waited for any longer", tr.type ? "vehicle" : "person", a.track, why, g_at); continue; }
        all = false;
    }
    return all;
}
bool settled() {
    if (fadingIn()) return false;
    if (nowSec() - g_clipAt < 1.0) return false;
    if (full()) return true;
    for (auto& a : g_actors) if (!a.ptr && !a.failed && a.model.ok && wanted(g_clip->tracks[a.track])) return false;
    return true;
}
std::string status() {
    int n = 0, left = 0;
    for (auto& a : g_actors) if (!a.failed && away(g_clip->tracks[a.track]) < 1) { n++; left += !a.ptr; }
    return left ? "Loading " + std::to_string(n - left) + " / " + std::to_string(n) : "";
}
}  // namespace scene
