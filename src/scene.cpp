// Playing a clip back in the world: the recorded peds and vehicles (the same ones while they are still there, new ones
// of the same model otherwise) are put where they were each frame, in the pose they had, and everything else is hidden.
#include "studio.h"
#include "sites.h"
#include "MinHook.h"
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
    double asked = 0;
    int pose = -1;
    V3 p0;  // where an adopted one was
    Quat q0;
    V3 last;
};
static bool g_open;
static std::shared_ptr<Clip> g_clip;
static std::vector<Actor> g_actors;
struct Hidden { uintptr_t p; uint32_t slot; Pool pool; };
static std::vector<Hidden> g_hidden;
static int g_cam;
static int g_tick;
static double g_clipAt;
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

// ---- HUD: the game draws its 2D UI from one list ------------------------------------------------------------
using DrawList = void (*)(void*);
static DrawList g_drawList;
static void hkDrawList(void* filter) { if (!hideHud.load(std::memory_order_relaxed)) g_drawList(filter); }
void installHudHook() {
    uint8_t b[16];
    if (!safeRead(base + S_UI_EXEC_DRAW_LIST.rva, b, 16) || memcmp(b, S_UI_EXEC_DRAW_LIST.b, 16)) { logf("HUD hook: not the expected code, the HUD stays"); return; }
    void* t = base + S_UI_EXEC_DRAW_LIST.rva;
    MH_STATUS a = MH_CreateHook(t, (void*)&hkDrawList, (void**)&g_drawList);
    if (a == MH_OK) a = MH_EnableHook(t);
    logf("HUD hook: %s", MH_StatusToString(a));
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
    call(N::AS_MISSION_ENTITY, h, true, true);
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
    call(N::SET_ENTITY_VISIBLE, h, true);
    if (a.ptr != g_me) {  // the player is put back in leave()
        setTransform(a.ptr, a.p0, a.q0, true);
        loose(h, a.pool == Pool::Ped);
        alignas(16) Ent ref = h;
        call(N::NO_LONGER_NEEDED, (void*)&ref);
    }
    a.ptr = 0;
}

static void adoptOrPrepare(Actor& a, const Track& t) {
    uint32_t s;
    uintptr_t me = localPed();
    if (t.player && me && modelOf(me) == t.model) { a.ptr = me; slotOf(Pool::Ped, me, &a.slot); }
    else if (!t.player && g_clip->session == sessionId() && slotOf(a.pool, t.ptr, &s) && s == t.slot && modelOf(t.ptr) == t.model && t.ptr != me) { a.ptr = t.ptr; a.slot = s; }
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
        call(N::SET_ENTITY_INVINCIBLE, h, true);
        call(N::FREEZE_ENTITY, h, true);
    }
    g_h = call<int>(N::CLOCK_H); g_m = call<int>(N::CLOCK_M); g_s = call<int>(N::CLOCK_S);
    readWeather(g_w1, g_w2, g_wp);
    call(N::PAUSE_CLOCK, true, false);
    hideHud = true;
    logf("editor opened at %.1f %.1f %.1f", g_mePos.x, g_mePos.y, g_mePos.z);
}

void leave() {
    if (!g_open) return;
    setClip(nullptr);
    for (auto& h : g_hidden) {
        uint32_t s;
        if (slotOf(h.pool, h.p, &s) && s == h.slot) call(N::SET_ENTITY_VISIBLE, handleOf(h.p), true);
    }
    g_hidden.clear();
    if (g_cam) {
        call(N::SET_CAM_ACTIVE, g_cam, false);
        call(N::RENDER_SCRIPT_CAMS, false, false, 0, true, false, 0);
        call(N::DESTROY_CAM, g_cam, false);
        g_cam = 0;
    }
    call(N::CLEAR_FOCUS);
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
    if (g_unfreezeAt == 0 || g_open || nowSec() < g_unfreezeAt) return;
    g_unfreezeAt = 0;
    if (!call<bool>(N::ENTITY_EXISTS, g_landing)) return;
    loose(g_landing, true);
    if (g_myVehicle && call<bool>(N::ENTITY_EXISTS, g_myVehicle)) call(0x61E3F9C208A4F29Dull, g_landing, g_myVehicle, -1);  // SET_PED_INTO_VEHICLE
}

static void hideOthers() {
    for (Pool pl : {Pool::Ped, Pool::Vehicle})
        for (uintptr_t e : live(pl)) {
            bool ours = false;
            for (auto& a : g_actors) ours |= a.ptr == e;
            if (ours) continue;
            uint32_t s;
            if (!slotOf(pl, e, &s)) continue;
            bool have = false;
            for (auto& h : g_hidden) have |= h.p == e && h.slot == s;
            if (have) continue;
            Ent h = handleOf(e);
            if (!h || !call<bool>(N::IS_ENTITY_VISIBLE, h)) continue;
            call(N::SET_ENTITY_VISIBLE, h, false);
            g_hidden.push_back({e, s, pl});
        }
    g_hidden.erase(std::remove_if(g_hidden.begin(), g_hidden.end(), [](const Hidden& h) { uint32_t s; return !slotOf(h.pool, h.p, &s) || s != h.slot; }), g_hidden.end());
}

static void still(float scale) {
    call(N::SET_TIME_SCALE, std::clamp(scale, 0.001f, 1.f));
    noPopulationNow();
}
void idle() {
    if (!g_open) return;
    hideHud = true;
    still(0.001f);
}

static void camera(const CamPose& c) {
    if (!g_cam) {
        g_cam = call<int>(N::CREATE_CAMERA, 0x019286A9u, false);  // DEFAULT_SCRIPTED_CAMERA
        if (!g_cam) { static bool said; if (!said) logf("the game made no camera"); said = true; return; }
        call(N::SET_CAM_ACTIVE, g_cam, true);
        logf("camera %d", g_cam);
    }
    call(N::SET_CAM_COORD, g_cam, c.pos, false);
    call(N::SET_CAM_ROT, g_cam, eulerFromQuat(c.rot), 2, false);
    call(N::SET_CAM_FOV, g_cam, c.fov);
    if (c.focus > 0) call(N::SET_CAM_FOCUS_DISTANCE, g_cam, c.focus);
    if (!call<bool>(N::IS_CAM_RENDERING, g_cam)) {  // the first time, and when a script took it away
        call(N::SET_CAM_ACTIVE, g_cam, true);
        call(N::RENDER_SCRIPT_CAMS, true, false, 0, true, false, 0);
    }
    call(N::SET_FOCUS, c.pos, V3{});
}

static bool fadingIn();
void show(const std::shared_ptr<Clip>& c, float t, const CamPose& cam, float timeScale) {
    if (!g_open) return;
    if (c != g_clip) setClip(c);
    hideHud = true;
    still(fadingIn() ? 1.f : timeScale);
    camera(cam);
    bool made = false;
    for (auto& a : g_actors) {
        const Track& tr = c->tracks[a.track];
        V3 p;
        Quat q;
        bool here = tr.at(t, p, q);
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
            if (r > 0 && slotOf(a.pool, e, &a.slot)) { a.ptr = e; a.spawned = true; a.born = nowSec(); hold(a); }
            else if (r) { a.failed = true; logf("the game made no %s of model 0x%016llX", a.pool == Pool::Ped ? "ped" : "vehicle", tr.model); }
        } else if (!a.ptr && !a.failed && a.model.ok && !made) {
            if (modelReady(a.model.id, a.req)) {
                V3 at = here ? p : tr.x.empty() ? cam.pos : tr.x.front().p;
                a.birth = beginSpawn(a.pool, tr.model, at, 0);
                a.failed = !a.birth;
                made = true;  // one a frame
            } else if (nowSec() - a.asked > 20) { a.failed = true; logf("model 0x%016llX did not load", tr.model); }
        }
        if (!a.ptr) continue;
        if (here != a.visible) { call(N::SET_ENTITY_VISIBLE, handleOf(a.ptr), here); a.visible = here; }
        if (!here) { pose::clearReplay(a.pose); continue; }
        setTransform(a.ptr, p, q, length(p - a.last) > 5.f);
        a.last = p;
        if (tr.pose.sample(t, g_bones)) {
            pose::setSkeleton(a.pose, skeletonOf(a.ptr));
            pose::setReplay(a.pose, tr.pose.layout, g_bones);
        }
    }
    if (++g_tick % 4 == 0) hideOthers();
}

// The game fades new entities in over game time: it runs normally until they are there (everything recorded is held anyway).
static bool fadingIn() {
    for (auto& a : g_actors) if (a.birth || nowSec() - a.born < 2) return true;
    return false;
}
bool settled() {
    if (fadingIn()) return false;
    if (nowSec() - g_clipAt < 1.0) return false;
    for (auto& a : g_actors) if (!a.ptr && !a.failed && a.model.ok) return false;
    return true;
}
std::string status() {
    int n = 0, left = 0;
    for (auto& a : g_actors) { n++; left += !a.ptr && !a.failed; }
    return left ? "Loading " + std::to_string(n - left) + " / " + std::to_string(n) : "";
}
}  // namespace scene
