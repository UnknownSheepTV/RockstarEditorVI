// The recorded weapons of people who do not have them now. The player is never given one by the editor, which would change
// what they own: it asks the game for the weapon as an object instead. The game never finishes that, and what stays in the
// hand is the weapon's bare model, grey and without its parts. A person can be given a weapon, though, and the game hands out
// the object they hold: so somebody unseen is made, given it, relieved of it and sent away. The editor then holds that
// object, fits its parts and clears it away as if it had made it. Begun as the clip opens. Game thread.
#include "studio.h"
#include "game.h"
using namespace game;

namespace {
constexpr uint32_t kStandIn = 0xA7C80, kBegin = 0xECB0, kPoll = 0xF960, kDropBirth = 0xED50, kGive = 0xEEB0, kDraw = 0x99820, kEntity = 0xB6E0, kDelete = 0xB4B0, kAlive = 0xD220, kWhere = 0xD2D0, kHandle = 0xC020, kMark = 0x21060, kAngles = 0x5930, kSkeleton = 0xD200, kPoseAt = 0x526E0, kBoneIn = 0x507C0, kPathAt = 0x729D0, kPathBone = 0x72C60,
                   kActors = 0x264510, kPlayer = 0x264550;
constexpr uint32_t kUnarmed = 0xA2719263;
constexpr uint64_t HAS_WEAPON = 0x770BD74372134FD0, VALID = 0xA30CCB4C6C838EE9, CURRENT = 0x465FE2ABC5781BB4, TAKE = 0x4BFA2EE339598764,
                   FREEZE = 0x294E68AB82610485, COLLISION = 0xF6BAC47309907DF6, VISIBLE = 0x37B27ED0E86B4B03, ATTACH = 0x54F86920946442C7, BONE = 0x3893EDB145357016, BONE_AT = 0xCB97E35A7D305AF1;
constexpr int kPeds = 0, kObjects = 2, kAtOnce = 3, kTries = 3;
constexpr float kBelow = 25;
constexpr double kPatience = 15, kExportWaits = 25;

// the editor's own
struct StandIn {
    uint32_t weapon; int birth; double asked; uintptr_t ent; int gen, pad; Ent h;
    bool shown, plain, failed; uint8_t rest[5];
};
static_assert(sizeof(StandIn) == 0x38 && offsetof(StandIn, h) == 0x20 && offsetof(StandIn, shown) == 0x30);
template <class T> struct Span { T *begin, *end; };
struct Actor { int track, pad; uintptr_t ent; uint8_t a[0x20]; Span<StandIn> standIns; uint8_t b[0x320 - 0x40]; };
static_assert(sizeof(Actor) == 0x320 && offsetof(Actor, standIns) == 0x30);
struct Held { float from; uint32_t weapon, armed; };
struct PathKey { float t; V3 p; Quat q; };
static_assert(sizeof(PathKey) == 0x20);

StandIn* standIn(Actor* a, const uint8_t* track, uint32_t weapon) {
    __try { return fork::fn<StandIn* (*)(Actor*, const uint8_t*, uint32_t)>(kStandIn)(a, track, weapon); } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
int begin(uint64_t model, V3 at) { __try { return fork::fn<int (*)(int, uint64_t, const V3*, float)>(kBegin)(kPeds, model, &at, 0); } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; } }
int poll(int birth, uintptr_t* e) { __try { return fork::fn<int (*)(int, uintptr_t*)>(kPoll)(birth, e); } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; } }
void order(uint32_t what, Ent h, uint32_t weapon) { alignas(16) Ent a = h; __try { fork::fn<void (*)(Ent*, uint32_t)>(what)(&a, weapon); } __except (EXCEPTION_EXECUTE_HANDLER) {} }  // to give it, to draw it
uintptr_t entityOf(Ent h) { alignas(16) Ent a = h; __try { return fork::fn<uintptr_t (*)(Ent*)>(kEntity)(&a); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
void mark(uintptr_t e, bool ours) { __try { fork::fn<void (*)(uintptr_t, bool)>(kMark)(e, ours); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
void drop(int birth) { __try { fork::fn<void (*)(int)>(kDropBirth)(birth); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
void destroy(uintptr_t e, int pool) { __try { fork::fn<void (*)(uintptr_t, int)>(kDelete)(e, pool); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
bool alive(int pool, uintptr_t e, int* gen) { __try { return e && fork::fn<bool (*)(int, uintptr_t, int*)>(kAlive)(pool, e, gen); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool alive(int pool, uintptr_t e, int gen) { int g = 0; return alive(pool, e, &g) && g == gen; }
bool where(uintptr_t e, V3& at, Quat* turn = nullptr) {
    alignas(16) V3 p; alignas(16) Quat q;
    __try { fork::fn<void (*)(uintptr_t, V3*, Quat*)>(kWhere)(e, &p, &q); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    at = p;
    if (turn) *turn = q;
    return finite3(p);
}
Ent handleOf(uintptr_t e) {
    alignas(16) Ent h;
    __try { fork::fn<void* (*)(Ent*, uintptr_t, int)>(kHandle)(&h, e, 200); } __except (EXCEPTION_EXECUTE_HANDLER) { return {}; }
    return h;
}
// A thing is drawn when each of 32 parts of the game says so. The one for weapons says no to a weapon that was only just drawn
// from its holster, and scripts cannot reach it.
void unhide(uintptr_t e) {
    __try {
        if (!(*(const uint8_t*)(e + 0x34) & 1)) (*(void (**)(uintptr_t, int, bool, bool))(*(uintptr_t*)e + 0x1E0))(e, 4, true, true);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
uint64_t modelOf(uintptr_t e) { uintptr_t m = 0; uint64_t r = 0; return safeRead((void*)(e + 0x20), &m, 8) && m && safeRead((void*)(m + 0x60), &r, 8) ? r : 0; }

struct Want {  // somebody unseen, who gets the weapon and has it taken off them
    int birth = -1, gen = 0, tries = 0;
    uintptr_t ped = 0;
    Ent h;
    double first = 0, since = 0, next = 0;
    bool over = false, got = false;
};
std::map<std::pair<int, uint32_t>, Want> g_wants;  // by track and weapon
const void* g_clip;
int g_frame;
double g_waitUntil;
bool g_waiting;

void sendAway(Want& w) {
    if (w.birth >= 0) drop(w.birth);
    if (alive(kPeds, w.ped, w.gen)) destroy(w.ped, kPeds);
    w.birth = -1; w.ped = 0;
}
int underWay() { int n = 0; for (auto& [k, w] : g_wants) n += w.birth >= 0 || w.ped; return n; }
// The weapon as an object, once there is one. Asked for again and again.
Ent fetch(Want& w, uint32_t weapon, uint64_t like, V3 at, double now) {
    if (w.over || now < w.next) return {};
    if (!w.first) w.first = now;
    if (w.birth < 0 && !w.ped) {
        if (underWay() >= kAtOnce) return {};
        w.birth = begin(like, at - V3{0, 0, kBelow});  // out of sight
        w.since = now;
        w.tries++;
        return {};
    }
    bool lost = now - w.since > kPatience;
    if (w.birth >= 0) {
        int r = poll(w.birth, &w.ped);
        if (r) w.birth = -1;
        if (r > 0 && alive(kPeds, w.ped, &w.gen)) {
            w.h = handleOf(w.ped);
            call(COLLISION, w.h, false, false, false);
            call(FREEZE, w.h, true);
            order(kGive, w.h, weapon);
            w.next = now + .2;
        } else if (r) w.ped = 0, lost = true;
    } else if (!alive(kPeds, w.ped, w.gen)) {
        w.ped = 0; lost = true;
    } else {
        uint32_t held = 0;
        call(CURRENT, w.h, (const void*)&held, 0, false);
        if (held == weapon) {
            if (Ent o = call<Ent>(TAKE, w.h); o.a && entityOf(o)) { sendAway(w); w.over = true; return o; }
        } else if (call<bool>(HAS_WEAPON, w.h, weapon, 0, false)) order(kDraw, w.h, weapon);
        else order(kGive, w.h, weapon);
        w.next = now + .25;
    }
    if (lost) { sendAway(w); w.next = now + 1; w.over = w.tries >= kTries; }
    return {};
}
void better(Actor& a, StandIn& s, double now) {
    Want& w = g_wants[{a.track, s.weapon}];
    V3 at;
    if (w.over || !where(a.ent, at)) return;
    Ent o = fetch(w, s.weapon, modelOf(a.ent), at, now);
    if (uintptr_t e = o.a ? entityOf(o) : 0) {
        call(FREEZE, o, true);
        call(COLLISION, o, false, false, false);  // it goes where it went
        call(VISIBLE, o, false, false);
        if (s.birth) drop(s.birth);
        if (alive(kObjects, s.ent, s.gen)) mark(s.ent, false), destroy(s.ent, kObjects);
        s.birth = 0; s.ent = e; s.h = o;
        s.shown = s.plain = s.failed = false;  // the editor shows it when it is held
        alive(kObjects, e, &s.gen);
        mark(e, true);
        w.got = true;
        ((uint8_t*)&a)[0x200] = 0;  // what it gave up on was the bare model
        *(uint64_t*)((uint8_t*)&a + 0x15C) = 0;
        logf("weapons: person %d has %08X itself, after %.1f s", a.track, s.weapon, now - w.first);
    } else if (w.over) logf("weapons: %08X for person %d is not to be had, its bare model stays", s.weapon, a.track);
}

// ---- in the hand -------------------------------------------------------------------------------------------
// A weapon was recorded as a path of its own, a moment apart from the pose of who holds it: right while they are still, up to
// a hand's length off while they move. How it sits in the hand is in there, though: it is what the still moments agree on. That
// is worked out once from the recording, and then the weapon is simply held.
struct BoneAt { Quat q; V3 p; };  // in the person's own frame
static_assert(sizeof(BoneAt) == 0x1C);
struct Grip { bool known = false; int bone = -1; V3 at; Quat turn; };
std::map<std::pair<int, uint32_t>, Grip> g_grips;  // by track and weapon
constexpr int kSamples = 400;
constexpr float kNear = .012f, kAlike = .9986f;  // 1.2 cm, 6 degrees

uint32_t hash(const char* s) { uint32_t h = 0; for (; *s; s++) { h += (uint8_t)*s; h += h << 10; h ^= h >> 6; } h += h << 3; h ^= h >> 11; return h + (h << 15); }
V3 anglesOf(Quat q) { alignas(16) V3 r; alignas(16) Quat a = q; __try { fork::fn<void* (*)(V3*, const Quat*)>(kAngles)(&r, &a); } __except (EXCEPTION_EXECUTE_HANDLER) { return {}; } return r; }  // as the game attaches by
float dot4(Quat a, Quat b) { return std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w); }
// Where the weapon, the right hand and its forearm were recorded at one moment.
bool recorded(uintptr_t ent, const uint8_t* track, float t, const int (&which)[2], BoneAt& gun, BoneAt (&out)[2]) {
    static uint8_t* bones[3];  // the editor's own list, kept from one time to the next
    __try {
        alignas(16) V3 p; alignas(16) Quat q;
        if (!fork::fn<bool (*)(const uint8_t*, float, V3*, Quat*)>(kPathAt)(track, t, &p, &q)) return false;
        const int from = fork::fn<int (*)(const uint8_t*, float)>(kPathBone)(track, t);
        const uint8_t* pose = track + 0x198;
        if (!fork::fn<bool (*)(const uint8_t*, float, void*, const uint8_t**)>(kPoseAt)(track + 0x198, t, bones, &pose)) return false;
        const uintptr_t skel = fork::fn<uintptr_t (*)(uintptr_t)>(kSkeleton)(ent);
        if (!skel) return false;
        auto bone = fork::fn<bool (*)(uintptr_t, const uint8_t*, void*, int, BoneAt*)>(kBoneIn);
        alignas(16) BoneAt b;
        if (from >= 0 && !bone(skel, pose, bones, from, &b)) return false;
        gun.p = from >= 0 ? b.p + rotate(b.q, p) : p;
        gun.q = from >= 0 ? normalize(mul(b.q, q)) : q;
        for (int i = 0; i < 2; i++) if (which[i] < 0 || !bone(skel, pose, bones, which[i], &out[i])) return false;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// The game holds every weapon much the same way: a right angle to the hand, just ahead of the palm. What is far from that is a
// moment gone wrong, a weapon let go of, or a thing carried some other way.
bool aGrip(const BoneAt& g) {
    const float c = std::sqrt(.5f);
    return dot4(g.q, {-c, 0, 0, c}) > .966f && g.p.x > .02f && g.p.x < .25f && std::abs(g.p.y) < .075f && std::abs(g.p.z) < .075f;
}
Grip learn(const Actor& a, const uint8_t* track, uint32_t weapon) {
    Grip g;
    Span<const Held> held{};
    Span<const PathKey> path{};
    if (!safeRead(track + 0x78, &held, sizeof held) || !held.begin || !safeRead(track + 0x90, &path, sizeof path) || !path.begin) return g;
    Ent who = handleOf(a.ent);
    const int bones[2] = {call<int>(BONE, who, hash("skel_r_hand")), call<int>(BONE, who, hash("skel_r_forearm"))};
    std::vector<float> times;  // when it was recorded with this in hand
    auto h = held.begin;
    for (auto k = path.begin; k < path.end; k++) {
        while (h + 1 < held.end && h[1].from <= k->t) h++;
        if (h->weapon == weapon && h->armed && h->from <= k->t) times.push_back(k->t);
    }
    const size_t step = times.size() / kSamples + 1;
    float scale = 0;  // people come in sizes: the pose has none, the path does
    std::vector<BoneAt> f;
    size_t all = 0;
    for (size_t i = 0; i < times.size(); i += step) {
        BoneAt gun, hand[2];
        if (!recorded(a.ent, track, times[i], bones, gun, hand)) continue;
        if (!scale) {
            const float bare = length(hand[0].p - hand[1].p), real = length(call<V3>(BONE_AT, who, bones[0]) - call<V3>(BONE_AT, who, bones[1]));
            scale = bare > .05f && real > .75f * bare && real < 1.33f * bare ? real / bare : 1;
        }
        all++;
        const Quat back = conj(hand[0].q);
        BoneAt x{normalize(mul(back, gun.q)), rotate(back, gun.p * (1 / scale) - hand[0].p)};
        if (aGrip(x)) f.push_back(x);
    }
    auto near_ = [](const BoneAt& x, const BoneAt& y) { return length(x.p - y.p) < kNear && dot4(x.q, y.q) > kAlike; };
    size_t best = 0, most = 0;  // what most moments agree on
    for (size_t j = 0; j < f.size(); j++) { size_t c = 0; for (auto& y : f) c += near_(f[j], y); if (c > most) most = c, best = j; }
    if (most) {
        V3 p; float q[4] = {};
        for (auto& y : f) if (near_(f[best], y)) {
            float s = f[best].q.x * y.q.x + f[best].q.y * y.q.y + f[best].q.z * y.q.z + f[best].q.w * y.q.w < 0 ? -1.f : 1.f;
            p = p + y.p; q[0] += s * y.q.x; q[1] += s * y.q.y; q[2] += s * y.q.z; q[3] += s * y.q.w;
        }
        g.bone = bones[0]; g.at = p * (1.f / most); g.turn = normalize(Quat{q[0], q[1], q[2], q[3]});
    }
    g.known = most >= 4 && most * 25 >= all || most && most == all;
    logf("weapons: person %d holds %08X %.3f %.3f %.3f, %.3f %.3f %.3f %.3f in the hand (%zu of %zu moments alike, %zu likely, size %.2f)%s", a.track, weapon, g.at.x, g.at.y, g.at.z,
         g.turn.x, g.turn.y, g.turn.z, g.turn.w, most, all, f.size(), scale, g.known ? "" : ": not clear, left as recorded");
    return g;
}
}  // namespace

namespace weapons {
void apply(const fork::Clip* clip) {  // before the editor shows the clip
    if (clip != g_clip) { clear(); g_clip = clip; return; }  // the people are still those of the last one
    Span<uint8_t> tracks{};
    const int n = fork::trackCount(clip);
    if (!n || !safeRead((const uint8_t*)clip + 0xF8, &tracks, sizeof tracks)) return;
    const double now = nowSec();
    const uintptr_t player = fork::at<uintptr_t>(kPlayer);
    auto& actors = fork::at<Span<Actor>>(kActors);
    bool waiting = false;
    g_frame++;
    for (Actor* a = actors.begin; a && a < actors.end; a++) {
        if (a->track < 0 || a->track >= n || !a->ent) continue;
        const uint8_t* track = tracks.begin + 0x278 * a->track;
        if (a->ent == player && g_frame % 6 == 0) {  // nobody gives the player a weapon: what is missing is made ready now
            Span<const Held> held{};
            safeRead(track + 0x78, &held, sizeof held);
            uint32_t seen[8];
            int k = 0;
            for (auto h = held.begin; h && h < held.end && k < 8; h++) {
                if (h->weapon == kUnarmed || !h->armed || std::find(seen, seen + k, h->weapon) != seen + k) continue;
                seen[k++] = h->weapon;
                auto &v = a->standIns;
                auto s = std::find_if(v.begin, v.end, [&](auto& x) { return x.weapon == h->weapon; });
                if (s != v.end && (s->ent || s->failed)) continue;
                if (call<bool>(HAS_WEAPON, handleOf(player), h->weapon, 0, false) || !call<bool>(VALID, h->weapon)) continue;
                standIn(a, track, h->weapon);
                waiting = true;
            }
        } else if (a->ent == player && g_waiting) waiting = true;
        for (StandIn* s = a->standIns.begin; s && s < a->standIns.end; s++)
            if (!s->ent || s->plain) {
                better(*a, *s, now);
                if (!g_wants[{a->track, s->weapon}].over) waiting = true;
            } else if (s->shown) {
                auto w = g_wants.find({a->track, s->weapon});
                if (w != g_wants.end() && w->second.got) unhide(s->ent);
            }
    }
    if (waiting && !g_waiting) g_waitUntil = now + kExportWaits;
    g_waiting = waiting;
}
void hold(const fork::Clip* clip, float t) {
    Span<uint8_t> tracks{};
    const int n = fork::trackCount(clip);
    if (clip != g_clip || !n || !safeRead((const uint8_t*)clip + 0xF8, &tracks, sizeof tracks)) return;
    auto& actors = fork::at<Span<Actor>>(kActors);
    for (Actor* a = actors.begin; a && a < actors.end; a++) {
        if (a->track < 0 || a->track >= n || !a->ent) continue;
        const uint8_t* track = tracks.begin + 0x278 * a->track;
        Span<const Held> held{};
        safeRead(track + 0x78, &held, sizeof held);
        const Held* now = nullptr;
        for (auto h = held.begin; h && h < held.end && h->from <= t; h++) now = h;
        if (!now || !now->armed || now->weapon == kUnarmed) continue;
        uint8_t* raw = (uint8_t*)a;
        const Ent h = *(const Ent*)(raw + 0x120);  // what the editor has in their hand
        uintptr_t e = h.a ? entityOf(h) : 0;
        if (!e || raw[0x200]) continue;
        auto [g, fresh] = g_grips.try_emplace({a->track, now->weapon});
        if (fresh) g->second = learn(*a, track, now->weapon);
        if (!g->second.known) continue;
#ifdef STUDIO_DEV
        if (g_devVars.count("norig")) continue;
#endif
        *(int*)(raw + 0x160) = 0;  // the editor would count it as astray, and give it up
        call(ATTACH, h, handleOf(a->ent), g->second.bone, g->second.at, anglesOf(g->second.turn), false, false, false, false, 2);
    }
}
void clear() {
    g_grips.clear();
    for (auto& [k, w] : g_wants) sendAway(w);
    g_wants.clear();
    g_clip = nullptr;
    g_waiting = false;
}
bool waiting() { return g_waiting && nowSec() < g_waitUntil; }
}  // namespace weapons

#ifdef STUDIO_DEV
namespace weapons {
struct Try { uint32_t weapon; Want w; bool told; Ent o; double at; };
static std::vector<Try> g_tries;
void devMake(uint32_t weapon) { g_tries.push_back({weapon, {}, false, {}, nowSec()}); logf("TRY %08X valid %d", weapon, (int)call<bool>(VALID, weapon)); }
static void devSwitches(uintptr_t ent, bool on, uint32_t& mask, int& gate, int& hid) {
        const uintptr_t G = (uintptr_t)GetModuleHandleA(nullptr);
        uint32_t id = *(uint32_t*)(ent + 0x9c);
        mask = ~0u; gate = hid = -1;
        __try {
            auto l = ((uintptr_t(*)(uintptr_t))(G + 0x4e3bfa0))(ent);
            if (auto x = ((uintptr_t(*)(uintptr_t, uint32_t))(G + 0x4e8f430))(l, *(uint32_t*)(G + 0x92ab4d4))) mask = *(uint32_t*)(x + 8);
            if (auto w = ((uintptr_t(*)(uint32_t))(G + 0x4eaa5a0))(id)) gate = *(uint8_t*)(w + 0x11c9);
            hid = ((bool(*)(uint32_t))(G + 0x4dd11b0))(id);
            if (on) for (int i = 0; i < 32; i++) if (!(mask >> i & 1)) ((void(*)(uintptr_t, int, bool, bool))(*(uintptr_t*)(*(uintptr_t*)ent + 0x1e0)))(ent, i, true, true);
        } __except (EXCEPTION_EXECUTE_HANDLER) { gate = -2; }
}
void devState(int act) {  // what the stand-ins are like, and things to try on them
    const uintptr_t p = fork::at<uintptr_t>(kPlayer);
    V3 me{}; where(p, me);
    auto& v = fork::at<Span<Actor>>(kActors);
    for (Actor* a = v.begin; a && a < v.end; a++) for (StandIn* s = a->standIns.begin; s && s < a->standIns.end; s++) {
        if (!s->ent) continue;
        Ent h = handleOf(s->ent);
        if (a->ent == p) {
            if (act & 1) call(VISIBLE, h, true, false);
            if (act & 2) call(0xB88626548BB4610B, h);           // whole again
            if (act & 4) call(0x4071352C9B321629, h, true, true);  // held by nobody
            if (act & 8) call(0x4035EC575E89D2A4, h);           // in no room
        }
        V3 at{}; where(s->ent, at);
        std::string raw;
        uint8_t b[0x180];
        if (safeRead((void*)s->ent, b, sizeof b)) for (int i = 0; i < 0x180; i += 4) { char t[12]; snprintf(t, sizeof t, "%s%08X", i % 32 ? " " : "\n    ", *(uint32_t*)(b + i)); raw += t; }
        uint32_t mask; int gate, hid;
        devSwitches(s->ent, (act & 16) && a->ent == p, mask, gate, hid);
        Ent me_ = handleOf(p);
        logf("GUN rooms: gun %X in %X, player %X in %X", call<uint32_t>(0x14AD5039F891B91F, h), call<uint32_t>(0xA89B909E4BE89767, h), call<uint32_t>(0x14AD5039F891B91F, me_), call<uint32_t>(0xA89B909E4BE89767, me_));
        if ((act & 32) && a->ent == p) call(0xB36896BA43D65676, h, call<uint32_t>(0xA89B909E4BE89767, me_), call<uint32_t>(0x14AD5039F891B91F, me_));
        logf("GUN switches off %08X gate %X held %d", ~mask, gate, hid);
        logf("GUN person %d %08X shown %d plain %d visible %d attached %d/%d at %.2f %.2f %.2f, %.2f m from the player%s", a->track, s->weapon, s->shown, s->plain,
             (int)call<bool>(0x805BFB3500369134, h), (int)call<bool>(0x40A63F48119529C5, h), (int)call<bool>(0x12D3576537BEEAC2, h), at.x, at.y, at.z, length(at - me), raw.c_str());
    }
}
void devAgain() {  // as if only the bare models were there
    for (auto& [k, w] : g_wants) sendAway(w);
    g_wants.clear();
    auto& v = fork::at<Span<Actor>>(kActors);
    for (Actor* a = v.begin; a && a < v.end; a++) for (StandIn* s = a->standIns.begin; s && s < a->standIns.end; s++) s->plain = true;
}
void devTick() {
    const uintptr_t p = fork::at<uintptr_t>(kPlayer);
    for (auto& t : g_tries) {
        V3 at;
        if (t.told || !p || !where(p, at)) continue;
        Ent o = fetch(t.w, t.weapon, modelOf(p), at, nowSec());
        if (!o.a && !t.w.over) continue;
        t.told = true; t.o = o;
        uintptr_t e = o.a ? entityOf(o) : 0;
        int g = 0;
        logf("TRY %08X %s after %.1f s in %d tries, object %d model %016llX", t.weapon, e ? "made" : "not made", nowSec() - t.at, t.w.tries, (int)alive(kObjects, e, &g), e ? modelOf(e) : 0);
        if (e) destroy(e, kObjects);
    }
}
}
#endif
