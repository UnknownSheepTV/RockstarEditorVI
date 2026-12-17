// Checks of the parts that need no game: maths, camera blending, timeline, files, pose compression.
#include "clip.h"
#include <cstdlib>

static int bad;
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); bad++; } } while (0)
static bool near_(float a, float b, float e = 1e-3f) { return std::abs(a - b) < e; }
static bool near3(V3 a, V3 b, float e = 1e-3f) { return length(a - b) < e; }
static float rnd() { return rand() / float(RAND_MAX) * 2 - 1; }
static Quat rq() { return normalize(Quat{rnd(), rnd(), rnd(), rnd()}); }
static float angle(Quat a, Quat b) { return 2 * std::acos(std::min(1.f, std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w))); }

int main() {
    for (int i = 0; i < 1000; i++) {
        Quat q = rq();
        CHECK(angle(q, quatFromEuler(eulerFromQuat(q))) < 2e-3f);
        V3 r, f, u;
        basisFromQuat(q, r, f, u);
        CHECK(angle(q, quatFromBasis(r, f, u)) < 2e-3f);
        V3 d = normalize(V3{rnd(), rnd(), rnd() * 0.9f});
        CHECK(near3(rotate(lookRotation(d), {0, 1, 0}), d, 2e-3f));
    }
    // yaw turns left (counter-clockwise) and pitch looks up, as the game's camera does
    CHECK(near3(rotate(quatFromEuler({0, 0, kPi / 2}), {0, 1, 0}), {-1, 0, 0}));
    CHECK(near3(rotate(quatFromEuler({kPi / 2, 0, 0}), {0, 1, 0}), {0, 0, 1}));

    Clip c;
    c.id = "selftest";
    c.name = "Self \xC3\xB8 test";
    c.duration = 10;
    for (int i = 0; i <= 100; i++) c.cam.push_back({i * 0.1f, {float(i), 0, 0}, quatFromEuler({}), 50});
    Track t;
    t.player = true;
    for (int i = 0; i <= 300; i++) t.x.push_back({i / 30.f, {i / 30.f * 2, 5, 1}, quatFromEuler({0, 0, i * 0.01f})});
    // poses
    std::vector<pose::Frame> src;
    pose::Frame f;
    f.layout.groups = {100, 30, 7};
    f.layout.bones = 137;
    f.bones.resize(137);
    for (auto& b : f.bones) { b.q = rq(); b.p = {rnd(), rnd(), rnd()}; b.qs = pose::kValue; b.ps = rand() % 3 ? pose::kDefault : pose::kValue; }
    f.bones[5].qs = pose::kNone;
    for (int i = 0; i < 60; i++) {
        for (int k = 0; k < 40; k++) { f.bones[k].q = normalize(mul(f.bones[k].q, quatFromEuler(V3{rnd(), rnd(), rnd()} * 0.05f))); }
        f.bones[50].p.x += 0.01f;
        f.bones[51].qs = i % 2 ? pose::kDefault : pose::kValue;
        src.push_back(f);
        t.pose.add(i / 30.f, f);
    }
    auto same = [&](const pose::Track& p) {
        std::vector<pose::Bone> o;
        for (int i = 0; i < 60; i++) {
            CHECK(p.sample(i / 30.f, o));
            for (int k = 0; k < 137; k++) {
                auto &a = src[i].bones[k], &b = o[k];
                CHECK(a.qs == b.qs && a.ps == b.ps);
                if (a.qs == pose::kValue) CHECK(angle(a.q, b.q) < 4e-3f);
                if (a.ps == pose::kValue) CHECK(near3(a.p, b.p, 4e-4f));
            }
        }
    };
    same(t.pose);
    printf("pose: %.0f bytes each of %d bones\n", t.pose.data.size() / 60.0, 137);
    t.look.parts = {3, 7, 0xF2345678};
    t.look.kit = 5;
    memcpy(t.look.plate, "SHEEP 17", 8);
    t.lights = {{0.5f, 1}, {2, 3}, {3, 0}};
    c.tracks.push_back(t);
    CHECK(saveClip(c));
    auto l = loadClip("selftest");
    CHECK(l && l->name == c.name && l->tracks.size() == 1 && l->cam.size() == 101);
    if (l) same(l->tracks[0].pose);
    if (l) { auto& k = l->tracks[0]; CHECK(k.look == t.look && k.lightsAt(0) == 1 && k.lightsAt(2.5f) == 3 && k.lightsAt(9) == 0); }
    for (auto& i : listClips()) if (i.id != "selftest") {  // whatever else lies there, of any version
        auto o = loadClip(i.id);
        CHECK(o && !o->tracks.empty());
        if (o) printf("clip %s: version %u, %zu tracks, %.1f s\n", i.id.c_str(), o->version, o->tracks.size(), o->duration);
    }
    CHECK(near3(c.gameCam(2.55f).pos, {25.5f, 0, 0}, 1e-2f));

    // timeline: half speed from 2 s to 4 s
    Entry e;
    e.clip = "selftest";
    e.in = 1;
    e.out = 6;
    Marker a, b, d;
    a.t = 2; a.speed = 0.5f; b.t = 4; b.speed = 1; d.t = 5; d.speed = 2;
    e.marks = {a, b, d};
    CHECK(near_(e.length(), 1 + 4 + 1 + 0.5f));
    for (float v = 0; v < e.length(); v += 0.07f) CHECK(near_(e.videoTime(e.clipTime(v)), v));
    CHECK(near_(e.clipTime(3), 3));

    // camera: through every marker, linear is straight and even, smooth is continuous in speed, cut holds
    for (int bl = 0; bl < kBlends; bl++) {
        e.marks.clear();
        for (int i = 0; i < 5; i++) {
            Marker m;
            m.t = 1 + i * (1 + 0.1f * i);
            m.free = true;
            m.blend = bl;
            m.pos = {i * 2.f, float(i * i), 3};
            m.rot = {0.1f * i, 0, 0.5f * i};
            m.fov = 40 + 5.f * i;
            e.marks.push_back(m);
        }
        for (auto& m : e.marks) {
            CamPose p = evalCamera(e, c, m.t, 0);
            CHECK(near3(p.pos, m.pos, 2e-3f) && near_(p.fov, m.fov, 1e-2f) && angle(p.rot, quatFromEuler(m.rot)) < 5e-3f);
        }
        if (bl == kCut) CHECK(near3(evalCamera(e, c, e.marks[2].t - 0.01f, 0).pos, e.marks[1].pos));
        if (bl == kLinear) CHECK(near3(evalCamera(e, c, (e.marks[1].t + e.marks[2].t) / 2, 0).pos, lerp(e.marks[1].pos, e.marks[2].pos, 0.5f)));
        if (bl == kSmooth) {
            float h = 0.005f, worst = 0;
            for (int i = 1; i < 4; i++) {
                float m = e.marks[i].t;
                V3 v0 = (evalCamera(e, c, m - 1e-4f, 0).pos - evalCamera(e, c, m - h, 0).pos) * (1 / h), v1 = (evalCamera(e, c, m + h, 0).pos - evalCamera(e, c, m + 1e-4f, 0).pos) * (1 / h);
                worst = std::max(worst, length(v1 - v0));
            }
            printf("smooth: speed jump at markers %.3f m/s\n", worst);
            CHECK(worst < 0.25f);
        }
    }
    // a clock read too early or too late is put right, and a car that came late was there before
    {
        Clip k;
        k.name = "jitter";
        k.duration = 8;
        for (int v = 0; v < 3; v++) { Track a; a.type = 1; k.tracks.push_back(a); }
        std::vector<float> real;
        float at = 0, off = 0;
        for (int i = 0; at < 8; i++) {
            at += 0.045f + 0.003f * rnd();
            off = 0.006f * rnd();
            real.push_back(at);
            k.cam.push_back({at + off, {at * 30, 0, 2}, {}, 50});
            k.tracks[0].x.push_back({at + off, {at * 30, 5, 0}, {}});
            k.tracks[1].x.push_back({at + off, {200 - at * 12, 10, 0}, {}});
            if (at > 4) k.tracks[2].x.push_back({at + off, {125, 15, 0}, {}});
        }
        auto worst = [&] { float w = 0; for (size_t i = 10; i + 10 < real.size(); i++) { float s = (k.tracks[0].x[i].t - k.tracks[0].x[i - 1].t) - (real[i] - real[i - 1]); w = std::max(w, std::abs(s)); } return w * 1000; };
        float before = worst();
        steadyTimes(k);
        printf("frame times off by up to %.2f ms, then %.2f ms\n", before, worst());
        CHECK(worst() < 1.2f && worst() < before / 5);
        V3 a;
        Quat b;
        CHECK(!k.tracks[2].at(2, a, b));
        extendTracks(k);
        CHECK(k.tracks[2].at(2, a, b) && near3(a, {125, 15, 0}) && k.tracks[2].begin() < 0.3f);
        // the way between two places is smooth
        V3 p0, p1, p2;
        float jump = 0;
        for (float s = 1; s < 7; s += 0.004f) if (k.tracks[0].at(s, p0, b) && k.tracks[0].at(s + 0.004f, p1, b) && k.tracks[0].at(s + 0.008f, p2, b)) jump = std::max(jump, length(p2 - p1 - (p1 - p0)) / 0.004f);
        printf("speed jump on the way %.2f m/s of 30\n", jump);
        CHECK(jump < 0.6f);
    }
    // look at and attach follow the target
    e.marks.resize(1);
    e.marks[0].t = 1;
    e.marks[0].lookAt = e.marks[0].attach = 0;
    e.marks[0].pos = {0, -3, 1};
    CamPose p = evalCamera(e, c, 3, 0);
    V3 tp;
    Quat ty;
    CHECK(trackTarget(c, 0, 3, tp, ty) && near_(length(p.pos - tp), std::sqrt(10.f), 1e-2f));
    CHECK(dot(rotate(p.rot, {0, 1, 0}), normalize(tp + V3{0, 0, 0.45f} - p.pos)) > 0.9999f);

    Project pr;
    pr.name = "Self test";
    e.marks[0].shake = kHandheld;
    pr.entries = {e, e};
    CHECK(saveProject(pr));
    Project q;
    CHECK(loadProject(pr.file, q) && q.entries.size() == 2 && q.entries[1].marks.size() == 1 && q.entries[1].marks[0].attach == 0 && near3(q.entries[1].marks[0].pos, e.marks[0].pos) && q.entries[0].marks[0].shake == kHandheld);
    int ei;
    float in;
    CHECK(q.find(e.length() + 1, ei, in) && ei == 1 && near_(in, 1));
    deleteProject(pr.file);
    deleteClip("selftest");
    printf(bad ? "%d FAILED\n" : "all passed\n", bad);
    return bad != 0;
}
