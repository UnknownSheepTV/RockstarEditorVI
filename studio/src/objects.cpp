// Objects of the game put into a clip. They are made by the editor's own spawner, the way it makes the clip's things: it
// loads the model, keeps to the script thread that has to own them, and clears them away with the scene. All on the game
// thread; what the picture thread asks for and gets to know passes through g_lock.
#include "studio.h"
#include "catalogue.h"
#include "game.h"
#include <MinHook.h>
#include <intrin.h>
#include <unordered_map>
using namespace game;

namespace {
// the editor's own functions
constexpr uint32_t kBegin = 0xECB0, kPoll = 0xF960, kDropBirth = 0xED50, kDelete = 0xB4B0, kPut = 0xCF00, kWhere = 0xD2D0, kAlive = 0xD220, kHandle = 0xC020,
                   kList = 0xC240, kFree = 0x2BF0, kComplete = 0x97C70;
constexpr int kPeds = 0, kVehicles = 1, kObjects = 2;
// natives
constexpr uint64_t FREEZE = 0x294E68AB82610485, COLLISION = 0xF6BAC47309907DF6, VISIBLE = 0x37B27ED0E86B4B03, ALPHA = 0xE2618458F20896D4, ALPHA_RESET = 0xB88626548BB4610B,
                   LOD_DIST = 0x58378840A04BF80F, ATTACH = 0x54F86920946442C7, DETACH = 0x4071352C9B321629, BONE = 0x3893EDB145357016, IS_OBJECT = 0xF3059961D8B11E46,
                   PROBE = 0x5CE1AA79C886F927, PROBE_RESULT = 0xAEF704E212175383;

// ---- the editor's functions, guarded ----------------------------------------------------------------------
int begin(uint64_t model, V3 at, float heading) {
    __try { return fork::fn<int (*)(int, uint64_t, const V3*, float)>(kBegin)(kObjects, model, &at, heading); } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
int poll(int birth, uintptr_t* e) {
    __try { return fork::fn<int (*)(int, uintptr_t*)>(kPoll)(birth, e); } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
void dropBirth(int birth) { __try { fork::fn<void (*)(int)>(kDropBirth)(birth); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
void destroy(uintptr_t e) { __try { fork::fn<void (*)(uintptr_t, int)>(kDelete)(e, kObjects); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
bool alive(int pool, uintptr_t e, int* gen) {
    __try { return fork::fn<bool (*)(int, uintptr_t, int*)>(kAlive)(pool, e, gen); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool where(uintptr_t e, V3& at, Quat& q) {
    alignas(16) V3 p;
    alignas(16) Quat r;
    __try { fork::fn<void (*)(uintptr_t, V3*, Quat*)>(kWhere)(e, &p, &r); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    at = p; q = normalize(r);
    return finite3(p) && std::isfinite(q.w);
}
bool put(uintptr_t e, V3 at, Quat q, float scale, bool warp) {  // the game keeps places in squares of 32 m
    alignas(16) V3 row[3];
    basisFromQuat(q, row[0], row[1], row[2]);
    for (V3& r : row) r = r * scale;
    float cx = std::trunc(at.x / 32), cy = std::trunc(at.y / 32);
    alignas(16) V3 in{at.x - 32 * cx, at.y - 32 * cy, at.z};
    __try { return fork::fn<bool (*)(uintptr_t, const V3*, const V3*, int16_t, int16_t, bool)>(kPut)(e, row, &in, (int16_t)cx, (int16_t)cy, warp); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
Ent handleOf(uintptr_t e) {
    alignas(16) Ent h;
    __try { fork::fn<void* (*)(Ent*, uintptr_t, int)>(kHandle)(&h, e, 200); } __except (EXCEPTION_EXECUTE_HANDLER) { return {}; }
    return h;
}
int list(int pool, uintptr_t* out, int most) {
    __try {
        uintptr_t v[3] = {};  // a vector, given back to the editor's own memory
        fork::fn<void* (*)(uintptr_t*, int)>(kList)(v, pool);
        int n = std::min(int((v[1] - v[0]) / 8), most);
        if (n > 0) memcpy(out, (void*)v[0], n * 8);
        if (v[0]) fork::fn<void (*)(uintptr_t, size_t)>(kFree)(v[0], v[2] - v[0]);
        return std::max(n, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
bool boxOf(uintptr_t e, V3& lo, V3& hi, uint64_t* model = nullptr) {
    uintptr_t m = 0;
    if (!safeRead((void*)(e + 0x20), &m, 8) || !m || !safeRead((void*)(m + 0x30), &lo, 12) || !safeRead((void*)(m + 0x40), &hi, 12)) return false;
    if (model && !safeRead((void*)(m + 0x60), model, 8)) return false;
    return finite3(lo) && finite3(hi) && hi.x > lo.x && hi.y > lo.y && hi.z >= lo.z && length(hi - lo) < 500;
}
// The game keeps a record for each thing a script made or has asked about, in a pool of a fixed size, and stops for good
// when one is wanted and none is free. The people and cars of a clip need them too. (game+0xCB5900 takes one)
constexpr uint32_t kRecords = 0x7BC4FD8, kRecordsUse = 0xCB594D;
bool records(int& used, int& size) {
    static const uint8_t code[] = {0x48, 0x8B, 0x0D, 0x84, 0xF6, 0xF0, 0x06};
    static const bool same = !memcmp(base + kRecordsUse, code, sizeof code);
    uintptr_t pool = 0;
    int n[2];  // +0xC the size, +0x10 in use
    if (!same || !safeRead(base + kRecords, &pool, 8) || !pool || !safeRead((void*)(pool + 0xC), n, sizeof n) || n[0] <= 0 || n[1] < 0 || n[1] > n[0]) return false;
    size = n[0]; used = n[1];
    return true;
}
// Its size is 400, of which a busy clip alone takes up to 300. The game makes the pool once, as it starts: when the add-on
// is there in time, a larger one.
constexpr uint32_t kPoolMake = 0x16CBE00, kRecordsMade = 0x5B49FD7;
constexpr int kRoom = 2000;
void* (*g_poolMake)(void*, uint32_t, uint32_t);
void* hkPoolMake(void* pool, uint32_t size, uint32_t each) {
    if ((uint8_t*)_ReturnAddress() == base + kRecordsMade && each == 0x78 && size < kRoom) size = kRoom;
    return g_poolMake(pool, size, each);
}
int spare() { int used, size; return records(used, size) ? size - used : 1 << 20; }
bool crowded() {  // no more objects then
    int used, size;
    return records(used, size) && size - used < std::max(100, size / 6);
}
uint32_t joaat(const char* s) {
    uint32_t h = 0;
    for (; *s; s++) { h += uint8_t(*s); h += h << 10; h ^= h >> 6; }
    h += h << 3; h ^= h >> 11;
    return h + (h << 15);
}

// The game keeps who is see-through in a list of 96, and the editor fills it with every person and car it makes, all as
// fully visible. That is what they are without it too, so one of those gives up its place when an object needs one.
constexpr uint32_t kFades = 0x765A750, kFadesUse = 0x25F65F4;
struct Fade { uintptr_t ent; int alpha; uint32_t frame; bool once; };
uintptr_t idleFade(uintptr_t mine, bool& in) {
    static const uint8_t code[] = {0x48, 0x8D, 0x05, 0x55, 0x41, 0x06, 0x05};
    uintptr_t idle = 0;
    Fade f[96];
    in = true;
    if (memcmp(base + kFadesUse, code, sizeof code) || !safeRead(base + kFades, f, sizeof f)) return 0;  // another version of the game
    in = false;
    for (auto& x : f) {
        if (x.ent == mine) in = true;
        else if (x.ent && x.alpha == 255 && !x.once) idle = x.ent;
    }
    return idle;
}
void fade(Ent h, uintptr_t e, float opacity) {
    call(ALPHA, h, int(opacity * 255 + .5f), false);
    bool in;
    if (uintptr_t idle = idleFade(e, in); !in && idle) {
        call(ALPHA_RESET, handleOf(idle));
        call(ALPHA, h, int(opacity * 255 + .5f), false);
    }
}

// ---- what there is ----------------------------------------------------------------------------------------
constexpr int kGhost = -1;  // the one being chosen from the list
constexpr double kSettle = .7;  // seconds for its pictures to come in before an export goes on
struct Live {
    uint64_t model = 0;
    uintptr_t ent = 0;
    int gen = 0, birth = -1, tries = 0;
    double asked = 0, retry = 0, born = 0;
    Ent h;
    bool failed = false, busy = false, full = false, fresh = true, shown = false, attached = false;
    float alpha = 1, sight = 0;
    V3 lo, hi, at;       // its box; where it was put last
    Quat q;
    uintptr_t actor = 0;  // what it is attached to, and how
    int actorGen = 0;
    Prop how;
};
std::map<int, Live> g_all;
struct Actor { uintptr_t ent = 0; int gen = 0; double looked = -9; };
std::map<int, Actor> g_actors;
const void* g_clip;
unsigned g_frame;
bool g_told;
std::atomic<bool> g_waiting;
std::atomic<double> g_waitFrom;
int g_made;

// passed between the threads, under g_lock
std::map<int, objects::Seen> g_seen;
struct Ask { int id, kind; Ride ride; int target, part; };  // kind 0: down to the ground, 1: rides on something else, 2: was the ghost
std::vector<Ask> g_asks;
struct { uint64_t model = 0; double since = 0, until = 0; bool there = false; V3 at; Quat q; } g_ghost;
objects::Look g_look;

#ifdef STUDIO_DEV
std::map<uintptr_t, int> g_ever;
int leftOver() { int n = 0; for (auto& [e, gen] : g_ever) { int g; n += alive(kObjects, e, &g) && g == gen; } return n; }
#endif
void kill(Live& l) {
    if (l.birth >= 0) dropBirth(l.birth);
    if (int g; l.ent && alive(kObjects, l.ent, &g) && g == l.gen) {
        if (l.alpha < 1) call(ALPHA_RESET, l.h);
        destroy(l.ent);
    }
    l = {};
}
// Makes it if it isn't there. True once it can be placed.
bool ensure(Live& l, uint64_t model, V3 at, Quat q) {
    const double now = nowSec();
    if (l.model != model) { kill(l); l.model = model; }
    if (l.ent) {
        if (int g; alive(kObjects, l.ent, &g) && g == l.gen) return true;
        l = {};
        l.model = model;  // the game took it away
    }
    if (l.failed || now < l.retry) return false;
    if (l.birth < 0) {
        if ((l.full = crowded())) { l.retry = now + 1; return false; }
        if (!call<bool>(IS_OBJECT, (const void*)model)) { l.failed = true; logf("objects: 0x%016llX is not an object of this game", model); return false; }
        l.birth = begin(model, at, eulerFromQuat(q).z * 180 / kPi);
        l.asked = now;
        return false;
    }
    uintptr_t e = 0;
    int r = poll(l.birth, &e);
    if (!r && now - l.asked < 20) return false;
    if (!r) dropBirth(l.birth);
    l.birth = -1;
    if (r <= 0 || !e || !alive(kObjects, e, &l.gen)) {
        l.busy = ++l.tries >= 3;  // tried again now and then, but an export doesn't wait for it any more
        l.retry = now + (l.busy ? 5 : .5);
        if (l.tries <= 3) logf("objects: 0x%016llX could not be made (%d)", model, r);
        return false;
    }
    l.ent = e;
    l.born = now;
#ifdef STUDIO_DEV
    g_ever[e] = l.gen;
#endif
    l.tries = 0;
    l.busy = false;
    l.h = handleOf(e);
    call(FREEZE, l.h, true);
    call(COLLISION, l.h, false, false, false);  // the recorded ones go where they went
    l.fresh = true; l.shown = false; l.alpha = 1; l.sight = 0; l.attached = false;
    if (!boxOf(e, l.lo, l.hi)) l.lo = {-.5f, -.5f, 0}, l.hi = {.5f, .5f, 1};
    return true;
}
void look(Live& l, bool shown, float opacity, float sight) {
    const bool again = g_frame % 60 == 0;
    if (l.shown != shown || again) call(VISIBLE, l.h, shown, false), l.shown = shown;
    if (l.alpha != opacity || (again && opacity < 1)) {
        if (opacity >= 1) call(ALPHA_RESET, l.h);
        else fade(l.h, l.ent, opacity);
        l.alpha = opacity;
    }
    if (l.sight != sight) call(LOD_DIST, l.h, int(sight)), l.sight = sight;
}
void place(Live& l, V3 at, Quat q, float scale) {
    if (l.attached) { call(DETACH, l.h, false, false); call(FREEZE, l.h, true); l.attached = false; l.fresh = true; }
    put(l.ent, at, q, scale, l.fresh || length(at - l.at) > 3);
    l.at = at; l.q = q; l.fresh = false;
}

// ---- who it moves with ------------------------------------------------------------------------------------
// The recording's own lookup knows a place and a turn; the one standing there also leans and has hands.
uintptr_t actorOf(const fork::Clip* c, int i, float t) {
    V3 at, p;
    Quat q;
    if (!fork::track(c, i, t, at, q)) return 0;
    Actor& a = g_actors[i];
    const int pool = fork::trackIsVehicle(c, i) ? kVehicles : kPeds;
    if (int g; a.ent && alive(pool, a.ent, &g) && g == a.gen && where(a.ent, p, q) && length(p - at) < 1.5f) return a.ent;
    a.ent = 0;
    if (nowSec() - a.looked < .1) return 0;
    a.looked = nowSec();
    uintptr_t e[512];
    float best = 1.5f;
    for (int n = list(pool, e, 512), k = 0; k < n; k++)
        if (where(e[k], p, q) && length(p - at) < best && alive(pool, e[k], &a.gen)) best = length(p - at), a.ent = e[k];
    if (a.ent) alive(pool, a.ent, &a.gen);
    return a.ent;
}
bool frameNow(const Prop& p, const fork::Clip* c, float t, const fork::CamPose& cam, V3& at, Quat& q, uintptr_t& actor) {
    actor = 0;
    if (!frameOf(p.ride, p.target, c, t, cam, at, q)) return false;
    if (p.ride != Ride::Attached) return true;
    const bool car = fork::trackIsVehicle(c, p.target);
    if (car || p.part) actor = actorOf(c, p.target, t);
    if (car && actor) where(actor, at, q);
    if (car) actor = 0;  // carried along by hand
    return true;
}
bool hang(Live& l, const Prop& p, uintptr_t actor, int gen) {  // on a part of a person: the game moves it with their pose
    const Prop& w = l.how;
    V3 a, b;
    Quat q;
    if (l.attached && (!where(actor, a, q) || !where(l.ent, b, q) || length(a - b) > 3 + length(p.pos))) l.attached = false;  // it lost its hold
    if (l.attached && l.actor == actor && l.actorGen == gen && w.part == p.part && !length(w.pos - p.pos) && w.pitch == p.pitch && w.roll == p.roll && w.yaw == p.yaw) return true;
    Ent who = handleOf(actor);
    int bone = call<int>(BONE, who, joaat(kParts[p.part].bone));
    if (!who.a || bone < 0) { if (!g_told) logf("objects: no %s on this person", kParts[p.part].name); g_told = true; return false; }
    const float k = kPi / 180;
    call(ATTACH, l.h, who, bone, p.pos, V3{p.pitch, p.roll, p.yaw} * k, false, false, false, false, 2);
    l.attached = true; l.actor = actor; l.actorGen = gen; l.how = p;
    return true;
}

// ---- looking around ---------------------------------------------------------------------------------------
struct Hit { bool there = false; V3 at, normal{0, 0, 1}; float away = 0; };
Hit ray(V3 from, V3 dir, float far_, int but) {
    Hit r;
    r.away = far_;
    alignas(16) float at[4] = {}, n[4] = {};
    alignas(16) Ent e;
    int hit = 0;
    if (int h = call<int>(PROBE, from, from + dir * far_, -1, Ent{}, 4))
        if (call<int>(PROBE_RESULT, h, (const void*)&hit, (const void*)at, (const void*)n, (const void*)&e, false) == 2 && hit) {
            V3 p{at[0], at[1], at[2]}, m{n[0], n[1], n[2]};
            float d = dot(p - from, dir);
            if (finite3(p) && d > 0 && d < far_) { r.there = true; r.at = p; r.away = d; if (length(m) > .5f) r.normal = normalize(m); }
        }
    for (auto& [id, l] : g_all) {  // ours can't be touched: their boxes stand in
        float d = r.away;
        if (id == but || id == kGhost || !l.ent || !l.shown || l.attached || !rayBox(from, dir, l.at, l.q, l.lo, l.hi, d)) continue;
        r = {true, from + dir * d, {0, 0, 1}, d};
    }
    return r;
}
const std::unordered_map<uint64_t, int>& names() {
    static const auto m = [] { std::unordered_map<uint64_t, int> r; for (int i = 0; i < kPropCount; i++) r[modelHash(kProps[i])] = i; return r; }();
    return m;
}
objects::Look lookAhead(V3 from, V3 dir, float far_) {  // the game's own object in the middle of the picture
    objects::Look r;
    static uintptr_t e[4096];
    float best = far_ + .5f;
    for (int n = list(kObjects, e, 4096), k = 0; k < n; k++) {
        V3 lo, hi, at;
        Quat q;
        uint64_t m;
        float d = best;
        if (!where(e[k], at, q) || length(at - from) > 80 || !boxOf(e[k], lo, hi, &m) || length(hi - lo) > 12 || length(hi - lo) < .05f) continue;
        if (std::any_of(g_all.begin(), g_all.end(), [&](auto& a) { return a.second.ent == e[k]; }) || !rayBox(from, dir, at, q, lo, hi, d)) continue;
        best = d;
        r = {m, "", at, q, lo, hi};
    }
    if (!r.model) return r;
    auto i = names().find(r.model);
    char b[24];
    snprintf(b, sizeof b, "0x%016llX", (unsigned long long)r.model);
    r.name = i != names().end() ? kProps[i->second] : b;
    return r;
}

bool (*g_complete)();
bool hkComplete() {  // the export asks this before it takes a frame
    bool r = g_complete();
    if (weapons::waiting()) return false;
    if (!g_waiting) { g_waitFrom = 0; return r; }
    if (!g_waitFrom) g_waitFrom = nowSec();
    if (nowSec() - g_waitFrom > 25) { logf("objects: not waited for any longer"); g_waiting = false; return r; }
    return false;
}
}  // namespace

namespace objects {
void makeRoom() {  // as soon as the game's code is there
    static const uint8_t make[] = {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xEC, 0xA8}, use[] = {0xE8, 0x29, 0x1E, 0xB8, 0xFB, 0x48, 0x8B, 0x4C, 0x24, 0x20};
    uintptr_t pool = 0;
    int used, size;
    if (memcmp(base + kPoolMake, make, sizeof make) || memcmp(base + kRecordsMade - 5, use, sizeof use) || !safeRead(base + kRecords, &pool, 8)) { logf("objects: the game's records are not as expected"); return; }
    if (pool) { logf("objects: the game has made its records already (%d)", records(used, size) ? size : 0); return; }
    bool ok = MH_CreateHook(base + kPoolMake, (void*)&hkPoolMake, (void**)&g_poolMake) == MH_OK && MH_EnableHook(base + kPoolMake) == MH_OK;
    logf(ok ? "objects: more room for the game's records" : "objects: no more room could be made for the game's records");
}
bool install() {
    static const uint8_t head[] = {0x48, 0x81, 0xEC, 0xA8, 0, 0, 0};
    uint8_t* p = fork::mod + kComplete;
    bool ok = !memcmp(p, head, sizeof head) && MH_CreateHook(p, &hkComplete, (void**)&g_complete) == MH_OK && MH_EnableHook(p) == MH_OK;
    logf(ok ? "objects: ready, exports wait for them" : "objects: exports can't be made to wait for them");
    return ok;
}
#ifdef STUDIO_DEV
static double g_devMs, g_devMost;
static bool g_devAsked;
struct DevTime { double at = nowSec(); ~DevTime() { double m = (nowSec() - at) * 1000; g_devMs += (m - g_devMs) * .05; g_devMost = std::max(g_devMost, m); } };
void devCheck() { g_devAsked = true; }
std::string devCount() {
    int there = 0, bad = 0, wait = 0;
    std::string names;
    for (auto& [id, l] : g_all) { there += l.ent != 0; bool b = l.failed || l.busy; bad += b; wait += !l.ent && !b; if (b) names += " " + std::to_string(l.model); }
    char b[160];
    snprintf(b, sizeof b, "there %d, waiting %d, failed %d, %.2f ms a frame, at most %.2f, export waits %d, in the world %d", there, wait, bad, g_devMs, g_devMost, (int)g_waiting, leftOver());
    g_devMost = 0;
    int used = -1, size = -1;
    records(used, size);
    return b + std::string(", records ") + std::to_string(used) + " of " + std::to_string(size) + names;
}
#endif
void apply(const fork::Entry* entry, const fork::Clip* clip, float t, const fork::CamPose& cam, bool choosing) {
#ifdef STUDIO_DEV
    DevTime timing;
    if (g_devAsked) {
        int no = 0;
        for (auto* k : kProps) if (!call<bool>(IS_OBJECT, (const void*)modelHash(k))) logf("MISSING %s", k), no++;
        logf("LIST %d of %d missing", no, kPropCount);
        g_devAsked = false;
    }
#endif
    std::vector<Prop> props;
    std::vector<Ask> asks;
    uint64_t ghost = 0;
    {
        Lock l(g_lock);
        Setup* s = setupOf(entry);
        if (!s) return;
        props = s->props;
        asks.swap(g_asks);
        if (choosing && nowSec() < g_ghost.until && nowSec() > g_ghost.since + .15) ghost = g_ghost.model;  // not those one scrolls past
    }
    if (props.empty() && !ghost && !choosing && g_all.empty()) { g_waiting = false; return; }
    if (clip != g_clip) { g_actors.clear(); g_clip = clip; g_told = false; }
    g_frame++;
    for (auto& a : asks)
        if (a.kind == 2 && g_all.count(kGhost)) {  // the one shown stays, as the clip's own
            kill(g_all[a.id]);
            g_all[a.id] = g_all[kGhost];
            g_all.erase(kGhost);
        }
    for (auto i = g_all.begin(); i != g_all.end();) {
        bool wanted = i->first == kGhost ? ghost != 0 : std::any_of(props.begin(), props.end(), [&](auto& p) { return p.id == i->first; });
        if (wanted) { ++i; continue; }
        kill(i->second);
        i = g_all.erase(i);
    }
    std::map<int, Seen> seen;
    std::map<int, Prop> moved;
    bool waiting = false;
    int making = 0, made = 0;
    const uint8_t* lamps[kMaxProps];
    int nLamps = 0;
    for (auto& p : props) {
        V3 fat, at;
        Quat fq, q;
        uintptr_t actor;
        bool there = frameNow(p, clip, t, cam, fat, fq, actor);
        Live& l = g_all[p.id];
        for (auto& a : asks) {
            if (a.id != p.id || !there) continue;
            if (l.attached && !where(l.ent, at, q)) continue;
            if (!l.attached) poseOf(p, fat, fq, at, q);
            if (a.kind == 0) {
                float low = lowest(q, l.lo, l.hi, p.scale, {0, 0, 1});
                Hit h = ray({at.x, at.y, at.z + low + .5f}, {0, 0, -1}, 300, p.id);
                if (!h.there) continue;
                at.z = h.at.z - low;
                setPose(p, at, q, fat, fq);
            } else if (a.kind == 1) {
                p.ride = a.ride; p.target = a.target; p.part = a.part;
                if (!(there = frameNow(p, clip, t, cam, fat, fq, actor))) continue;
                setPose(p, at, q, fat, fq);
                if (p.part) p.pos = {}, p.pitch = p.roll = p.yaw = 0;  // into the hand; from there it can be moved
            }
            moved[p.id] = p;
        }
        poseOf(p, fat, fq, at, q);
        making += !l.ent && l.birth >= 0;
        const bool on = p.on && there && (!p.timed || (t > p.from - .001f && t < p.until + .001f));
        Seen& s = seen[p.id];
        if ((l.ent || l.birth >= 0 || making < 4) && ensure(l, p.model, at, q)) {
            const bool held = p.part && p.ride == Ride::Attached && !fork::trackIsVehicle(clip, p.target);
            const bool hung = !held || (actor && hang(l, p, actor, g_actors[p.target].gen)), shown = on && hung;
            if (held && l.attached) {
                V3 o; Quat oq;
                if (where(l.ent, o, oq)) {
                    fq = normalize(mul(oq, conj(quatFromEuler(V3{p.pitch, p.roll, p.yaw} * (kPi / 180)))));
                    fat = o - rotate(fq, p.pos);
                    l.at = o; l.q = oq;
                }
            } else if (!held) {
                place(l, at, q, p.scale);
            }
            look(l, shown, p.opacity, p.sight);
            if (nLamps < kMaxProps) lamps[nLamps++] = (const uint8_t*)l.ent;
            s = {there && (!held || l.attached), l.lo, l.hi, fat, fq, hung ? there ? "" : "Not here now" : actor ? "Has no such part" : "Not here now"};  // hidden ones can still be moved
        } else {
            s = {there && !l.failed, l.lo, l.hi, fat, fq, l.failed ? "Not in the game" : l.full ? "No room in the game" : l.busy ? "Could not be made" : "Loading..."};
        }
        made += l.ent != 0;
        if (p.on && !l.failed && !l.busy && !l.full && (!l.ent || nowSec() - l.born < kSettle)) waiting = true;
    }
    groups::keep(lamps, nLamps);
    // the one being chosen, where the middle of the picture is
    Look ahead;
    bool ghostThere = false;
    V3 gat; Quat gq;
    if (choosing) {
        const V3 dir = rotate(cam.q, {0, 1, 0});
        Hit h = ray(cam.pos + dir * .3f, dir, 60, kGhost), g = h;
        if (ghost) {
            Live& l = g_all[kGhost];
            gq = quatFromEuler({0, 0, eulerFromQuat(cam.q).z});
            const float big = length(l.hi - l.lo);
            if (!g.there || g.away > std::max(12.f, 3 * big)) g = ray(cam.pos + dir * (5 + big) + V3{0, 0, 1}, {0, 0, -1}, 12, kGhost);  // too far off to see: nearer, on the ground
            gat = g.there ? g.at : cam.pos + dir * 6;
            if (ensure(l, ghost, gat, gq)) {
                if (g.there) gat = gat - g.normal * lowest(gq, l.lo, l.hi, 1, g.normal);  // against what it stands on or hangs from
                else gat = gat + dir * (length(l.hi - l.lo) / 2) - rotate(gq, (l.lo + l.hi) * .5f);
                place(l, gat, gq, 1);
                look(l, true, 1, 500);
                ghostThere = true;
            }
            seen[kGhost] = {ghostThere, l.lo, l.hi, gat, gq, l.failed ? "Not in the game" : ghostThere ? "" : l.full ? "No room in the game" : "Loading..."};
        }
        static Look last;
        if (g_frame % 12 == 0) last = lookAhead(cam.pos, dir, h.there ? h.away + .3f : 60);
        ahead = last;
    }
    if (spare() < 40)  // the clip's own things need the last ones: the newest object goes
        if (auto i = std::find_if(props.rbegin(), props.rend(), [](auto& p) { return g_all[p.id].ent != 0; }); i != props.rend()) {
            Live& l = g_all[i->id];
            kill(l);
            l.model = i->model; l.full = true; l.retry = nowSec() + 5;
            logf("objects: the game has no room left, %s is taken out", i->name.c_str());
        }
    if (made != g_made) g_made = made, g_waitFrom = 0;  // it is getting on
    g_waiting = waiting;
    Lock l(g_lock);
    g_seen.swap(seen);
    g_look = ahead;
    if (g_ghost.model == ghost) g_ghost.there = ghostThere, g_ghost.at = gat, g_ghost.q = gq;
    if (!moved.empty())
        if (Setup* s = setupOf(entry)) {
            for (auto& p : s->props) if (auto i = moved.find(p.id); i != moved.end()) p = i->second;
            changed();
        }
}
void clear() {
    for (auto& [id, l] : g_all) kill(l);
    g_all.clear();
    g_actors.clear();
    g_waiting = false;
    groups::keep(nullptr, 0);
    Lock l(g_lock);
    g_seen.clear();
    g_ghost = {};
}

// ---- for the page and the guides, under g_lock ------------------------------------------------------------
Seen seen(int id) { auto i = g_seen.find(id); return i == g_seen.end() ? Seen{} : i->second; }
Seen chosen() { return seen(kGhost); }
Look inView() { return g_look; }
void choose(uint64_t model) {
    if (g_ghost.model != model || nowSec() > g_ghost.until) g_ghost = {model, nowSec()};
    g_ghost.until = nowSec() + .3;
}
void toGround(int id) { g_asks.push_back({id, 0}); }
void setRide(int id, Ride r, int target, int part) { g_asks.push_back({id, 1, r, target, part}); }
Prop add(uint64_t model, const std::string& name, const fork::CamPose& cam) {
    Prop p;
    p.id = newPropId();
    p.model = model;
    p.name = name;
    V3 at = cam.pos + rotate(cam.q, {0, 6, 0});
    Quat q = quatFromEuler({0, 0, eulerFromQuat(cam.q).z});
    if (g_ghost.model == model && g_ghost.there) { at = g_ghost.at; q = g_ghost.q; g_asks.push_back({p.id, 2}); g_ghost = {}; }
    else toGround(p.id);
    setPose(p, at, q, {}, {});
    return p;
}
}  // namespace objects
