// The game poses every skeleton in one routine, eval_pose(state, frame, records), on worker threads. Each bone's
// record names the channels of `frame` (float4s) holding its local position and rotation. Recording reads those
// channels; playback writes the recorded values into them just before the routine runs, so the game itself computes
// the body, skin and attachments from the recorded pose. (Layout: VISE's skeleton-pose notes, checked in the exe.)
#include "pose.h"
#include "game.h"
#include "sites.h"
#include "MinHook.h"

namespace pose {
std::atomic<uint32_t> calls, captured, replayed;

struct Slot {
    std::atomic<uintptr_t> state{0};
    std::atomic<bool> used{false}, want{false}, done{false}, replay{false};
    SRWLOCK lock = SRWLOCK_INIT;
    Frame frame;  // captured, or to replay
};
constexpr int kSlots = 240;
static Slot g_slots[kSlots];
static std::atomic<int> g_top{0};

using EvalPose = void (*)(uintptr_t, uint8_t*, const uint16_t*);
static EvalPose g_orig;

struct Skel {
    uint32_t groups, bones, posed;
    const int16_t* slots;
};
static bool skel(uintptr_t st, Skel& s) {
    s.groups = game::rd<uint32_t>(st + 0x14);
    s.posed = game::rd<uint32_t>(st + 0x1D8);
    uintptr_t arr = game::rd<uintptr_t>(st);
    if (!arr || s.groups == 0 || s.groups > 54 || s.posed > 8192) return false;
    s.bones = 0;
    for (uint32_t g = 0; g < s.groups; g++) s.bones += game::rd<uint16_t>(game::rd<uintptr_t>(st + 0x18 + 8 * g) + 0x6C);
    s.slots = (const int16_t*)(arr + (uintptr_t)s.posed * 0x60 + 0x30);
    return s.bones > 0 && s.bones <= 8192;
}

// How many posed bones read each channel: one written for several bones would turn them all.
struct Uses {
    uint32_t epoch = 0;
    std::vector<uint32_t> mark = std::vector<uint32_t>(0x8000);  // epoch << 1 | shared
    void start() { if (++epoch >= 0x7FFFFFF0) { epoch = 1; std::fill(mark.begin(), mark.end(), 0); } }
    void add(uint16_t c) { uint32_t& m = mark[c & 0x7FFF]; m = (m >> 1) == epoch ? m | 1 : epoch << 1; }
    bool shared(uint16_t c) const { return mark[c & 0x7FFF] & 1; }
};
static void countUses(const Skel& s, const uint16_t* rec, Uses& u) {
    u.start();
    for (uint32_t b = 0; b < s.bones; b++)
        if (s.slots[b] != -1) {
            if (!(rec[b * 6] & 0x8000)) u.add(rec[b * 6]);
            if (!(rec[b * 6 + 1] & 0x8000)) u.add(rec[b * 6 + 1]);
        }
}
static bool isDefault(const float* c) {
    const uint32_t* u = (const uint32_t*)c;
    return (u[0] & u[1] & u[2] & u[3]) == 0xFFFFFFFF;
}

static void capture(Slot& sl, uintptr_t st, uint8_t* frame, const uint16_t* rec, Uses& u) {
    Skel s;
    if (!skel(st, s)) return;
    countUses(s, rec, u);
    Frame& f = sl.frame;
    f.layout.groups.resize(s.groups);
    for (uint32_t g = 0; g < s.groups; g++) f.layout.groups[g] = game::rd<uint16_t>(game::rd<uintptr_t>(st + 0x18 + 8 * g) + 0x6C);
    f.layout.bones = s.bones;
    f.bones.assign(s.bones, Bone{});
    const float* fr = (const float*)frame;
    for (uint32_t b = 0; b < s.bones; b++) {
        if (s.slots[b] == -1) continue;
        uint16_t pc = rec[b * 6], qc = rec[b * 6 + 1];
        Bone& o = f.bones[b];
        if (!(qc & 0x8000) && !u.shared(qc)) {
            const float* c = fr + qc;
            if (isDefault(c)) o.qs = kDefault;
            else if (std::isfinite(c[0]) && std::isfinite(c[1]) && std::isfinite(c[2]) && std::isfinite(c[3])) { o.q = normalize(Quat{c[0], c[1], c[2], c[3]}); o.qs = kValue; }
        }
        if (!(pc & 0x8000) && !u.shared(pc)) {
            const float* c = fr + pc;
            if (isDefault(c)) o.ps = kDefault;
            else if (std::isfinite(c[0]) && std::isfinite(c[1]) && std::isfinite(c[2])) { o.p = {c[0], c[1], c[2]}; o.ps = kValue; }
        }
    }
}

static void write(const Slot& sl, uintptr_t st, uint8_t* frame, const uint16_t* rec, Uses& u) {
    Skel s;
    if (!skel(st, s)) return;
    countUses(s, rec, u);
    const Frame& f = sl.frame;
    float* fr = (float*)frame;
    static const uint32_t ones[4] = {~0u, ~0u, ~0u, ~0u};
    uint32_t b = 0, src = 0;
    for (uint32_t g = 0; g < s.groups; g++) {
        uint32_t n = game::rd<uint16_t>(game::rd<uintptr_t>(st + 0x18 + 8 * g) + 0x6C);
        bool same = g < f.layout.groups.size() && f.layout.groups[g] == n && src + n <= f.bones.size();
        // the body's own skeleton (group 0) maps by index as far as both reach; a garment only if it's the same one
        uint32_t take = same ? n : (g == 0 && !f.layout.groups.empty() ? std::min<uint32_t>(n, f.layout.groups[0]) : 0);
        for (uint32_t i = 0; i < take; i++) {
            uint32_t bi = b + i;
            if (s.slots[bi] == -1) continue;
            const Bone& o = f.bones[src + i];
            uint16_t pc = rec[bi * 6], qc = rec[bi * 6 + 1];
            if (o.qs && !(qc & 0x8000) && !u.shared(qc)) memcpy(fr + qc, o.qs == kDefault ? (const void*)ones : &o.q, 16);
            if (o.ps && !(pc & 0x8000) && !u.shared(pc)) {
                if (o.ps == kDefault) memcpy(fr + pc, ones, 16);
                else {
                    if (isDefault(fr + pc)) fr[pc + 3] = 0;
                    memcpy(fr + pc, &o.p, 12);
                }
            }
        }
        b += n;
        if (g < f.layout.groups.size()) src += f.layout.groups[g];
    }
}

static Slot* find(uintptr_t st) {
    int top = g_top.load(std::memory_order_acquire);
    for (int i = 0; i < top; i++)
        if (g_slots[i].state.load(std::memory_order_relaxed) == st) return &g_slots[i];
    return nullptr;
}
static void handle(Slot* s, uintptr_t st, uint8_t* frame, const uint16_t* rec) {
    thread_local std::unique_ptr<Uses> uses;
    if (!uses) uses = std::make_unique<Uses>();
    if (s->replay.load(std::memory_order_acquire)) {
        AcquireSRWLockShared(&s->lock);
        if (s->replay) { write(*s, st, frame, rec, *uses); replayed++; }
        ReleaseSRWLockShared(&s->lock);
    } else if (s->want.load(std::memory_order_acquire)) {
        AcquireSRWLockExclusive(&s->lock);
        if (s->want) { capture(*s, st, frame, rec, *uses); s->want = false; s->done = true; captured++; }
        ReleaseSRWLockExclusive(&s->lock);
    }
}
static bool handleGuarded(Slot* s, uintptr_t st, uint8_t* frame, const uint16_t* rec) {
    __try { handle(s, st, frame, rec); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static void hkEvalPose(uintptr_t st, uint8_t* frame, const uint16_t* rec) {
    calls.fetch_add(1, std::memory_order_relaxed);
    if (g_top.load(std::memory_order_relaxed))
        if (Slot* s = find(st))
            if (!handleGuarded(s, st, frame, rec)) {
                s->state = 0;  // the lock may be left held: this slot is retired
                static std::atomic<int> said{0};
                if (said++ < 5) logf("the pose of a skeleton faulted: left to the game");
            }
    g_orig(st, frame, rec);
}

bool install() {
    void* t = game::base + S_EVAL_POSE.rva;
    MH_STATUS a = MH_CreateHook(t, (void*)&hkEvalPose, (void**)&g_orig), b = a == MH_OK ? MH_EnableHook(t) : a;
    logf("pose hook: %s", MH_StatusToString(b));
    return b == MH_OK;
}

int acquire() {
    for (int i = 0; i < kSlots; i++)
        if (!g_slots[i].used) {
            Slot& s = g_slots[i];
            s.used = true;
            s.state = 0;
            s.want = s.done = s.replay = false;
            if (i >= g_top) g_top = i + 1;
            return i;
        }
    return -1;
}
void release(int i) {
    if (i < 0) return;
    g_slots[i].replay = g_slots[i].want = false;
    g_slots[i].state = 0;
    g_slots[i].used = false;
}
void setSkeleton(int i, uintptr_t st) { if (i >= 0 && g_slots[i].state != st) g_slots[i].state = st; }
void requestCapture(int i) { if (i >= 0) { g_slots[i].done = false; g_slots[i].want.store(true, std::memory_order_release); } }
bool takeCapture(int i, Frame& out) {
    if (i < 0 || !g_slots[i].done) return false;
    Slot& s = g_slots[i];
    if (!TryAcquireSRWLockExclusive(&s.lock)) return false;
    std::swap(out, s.frame);
    s.done = false;
    ReleaseSRWLockExclusive(&s.lock);
    return !out.bones.empty();
}
void setReplay(int i, const Layout& l, std::vector<Bone>& bones) {
    if (i < 0) return;
    Slot& s = g_slots[i];
    for (int n = 0; !TryAcquireSRWLockExclusive(&s.lock); n++) {
        if (n > 2000) return;  // this frame keeps the last pose
        YieldProcessor();
    }
    if (!(s.frame.layout == l)) s.frame.layout = l;
    s.frame.bones.swap(bones);
    s.replay.store(true, std::memory_order_release);
    ReleaseSRWLockExclusive(&s.lock);
}
void clearReplay(int i) { if (i >= 0) g_slots[i].replay = false; }

// ---- pose track: quantised, only what differs from the reference pose -------------------------------------
static void packQuat(Quat q, uint8_t* o) {  // smallest three, 15 bits each
    float c[4] = {q.x, q.y, q.z, q.w};
    int m = 0;
    for (int i = 1; i < 4; i++) if (std::abs(c[i]) > std::abs(c[m])) m = i;
    float s = c[m] < 0 ? -1.f : 1.f;
    uint64_t v = m;
    for (int i = 0, sh = 2; i < 4; i++)
        if (i != m) {
            float f = std::clamp(c[i] * s / 0.70710678f, -1.f, 1.f);
            v |= uint64_t(std::lround((f * 0.5f + 0.5f) * 32766.f)) << sh;  // 32767 stays free: "default"
            sh += 15;
        }
    memcpy(o, &v, 6);
}
static Quat unpackQuat(const uint8_t* p) {
    uint64_t v = 0;
    memcpy(&v, p, 6);
    int m = v & 3;
    float c[4], sum = 0;
    for (int i = 0, sh = 2; i < 4; i++)
        if (i != m) {
            c[i] = (float((v >> sh) & 0x7FFF) / 32766.f * 2 - 1) * 0.70710678f;
            sum += c[i] * c[i];
            sh += 15;
        }
    c[m] = std::sqrt(std::max(0.f, 1 - sum));
    return {c[0], c[1], c[2], c[3]};
}

void Track::add(float t, const Frame& f) {
    if (ref.empty()) { layout = f.layout; ref = f.bones; }
    if (!(f.layout == layout)) return;  // the ped changed clothes: keep what we have
    uint32_t n = layout.bones, mb = (n + 7) / 8;
    offsets.push_back(data.size());
    times.push_back(t);
    size_t at = data.size();
    data.resize(at + 2 * mb + n * 18);
    uint8_t *qm = &data[at], *pm = qm + mb, *o = pm + mb;
    memset(qm, 0, 2 * mb);
    for (uint32_t i = 0; i < n; i++) {
        const Bone &b = f.bones[i], &r = ref[i];
        if (!b.qs) continue;
        bool same = b.qs == r.qs;
        if (same && b.qs == kValue) {
            float d = b.q.x * r.q.x + b.q.y * r.q.y + b.q.z * r.q.z + b.q.w * r.q.w, s = d < 0 ? -1.f : 1.f;
            same = std::abs(b.q.x - s * r.q.x) < 4e-4f && std::abs(b.q.y - s * r.q.y) < 4e-4f && std::abs(b.q.z - s * r.q.z) < 4e-4f && std::abs(b.q.w - s * r.q.w) < 4e-4f;
        }
        if (same) continue;
        qm[i >> 3] |= 1 << (i & 7);
        if (b.qs == kDefault) memset(o, 0xFF, 6);
        else packQuat(b.q, o);
        o += 6;
    }
    for (uint32_t i = 0; i < n; i++) {
        const Bone &b = f.bones[i], &r = ref[i];
        if (!b.ps) continue;
        if (b.ps == r.ps && (b.ps == kDefault || (std::abs(b.p.x - r.p.x) < 2e-4f && std::abs(b.p.y - r.p.y) < 2e-4f && std::abs(b.p.z - r.p.z) < 2e-4f))) continue;
        pm[i >> 3] |= 1 << (i & 7);
        if (b.ps == kDefault) memset(o, 0xFF, 12);
        else memcpy(o, &b.p, 12);
        o += 12;
    }
    data.resize(o - data.data());
}

void Track::decode(size_t k, std::vector<Bone>& out) const {
    out = ref;
    uint32_t n = layout.bones, mb = (n + 7) / 8;
    const uint8_t *qm = &data[offsets[k]], *pm = qm + mb, *o = pm + mb;
    static const uint8_t ff[12] = {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255};
    for (uint32_t i = 0; i < n; i++)
        if (qm[i >> 3] >> (i & 7) & 1) {
            if (memcmp(o, ff, 6) == 0) out[i].qs = kDefault;
            else { out[i].q = unpackQuat(o); out[i].qs = kValue; }
            o += 6;
        }
    for (uint32_t i = 0; i < n; i++)
        if (pm[i >> 3] >> (i & 7) & 1) {
            if (memcmp(o, ff, 12) == 0) out[i].ps = kDefault;
            else { memcpy(&out[i].p, o, 12); out[i].ps = kValue; }
            o += 12;
        }
}

bool Track::sample(float t, std::vector<Bone>& out) const {
    if (times.empty()) return false;
    size_t b = std::upper_bound(times.begin(), times.end(), t) - times.begin();
    if (b == 0) { decode(0, out); return true; }
    if (b == times.size()) { decode(b - 1, out); return true; }
    decode(b - 1, out);
    float gap = times[b] - times[b - 1], f = gap > 1e-5f ? (t - times[b - 1]) / gap : 0;
    if (f <= 0.001f || gap > 1.0f) return true;
    static thread_local std::vector<Bone> next;
    decode(b, next);
    for (size_t i = 0; i < out.size(); i++) {
        Bone &x = out[i], &y = next[i];
        if (x.qs == kValue && y.qs == kValue) {  // keys are close: a normalised lerp is enough
            float d = x.q.x * y.q.x + x.q.y * y.q.y + x.q.z * y.q.z + x.q.w * y.q.w, g = d < 0 ? -f : f, h = 1 - f;
            x.q = normalize(Quat{x.q.x * h + y.q.x * g, x.q.y * h + y.q.y * g, x.q.z * h + y.q.z * g, x.q.w * h + y.q.w * g});
        }
        if (x.ps == kValue && y.ps == kValue) x.p = lerp(x.p, y.p, f);
    }
    return true;
}
}  // namespace pose
