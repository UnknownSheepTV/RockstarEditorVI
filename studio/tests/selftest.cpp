#include "setup.h"
#include "catalogue.h"
#include <cassert>
#include <cstdlib>
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); bad++; } } while (0)
int main() {
    int bad = 0;
    Setup a; a.clip = "Clip 1 with spaces.rec"; a.in = 2.315f; a.out = 8.219f;
    Light l; applyPreset(l, 4); l.pos = {-1572.127f, 1262.13f, 6.17f}; l.colour = true; l.hue = 210; l.sat = .5f; l.aim = 3; l.ride = Ride::Attached; l.on = false;
    a.lights = {l, Light{}}; a.fx.exposure = -.25f; a.fx.dof = true; a.fx.focusOn = 2; a.fx.mirror = true; a.fx.ev = 1.5f; a.fx.sharpness = .4f; a.fx.world = 0; a.fx.streets = .5f; a.fx.vehicles = .25f; a.fx.sirens = 2;
    Setup b; b.clip = "b"; b.in = 0; b.out = 5;
    auto r = readSetups(writeSetups({a, b}));
    CHECK(r.size() == 2); CHECK(r[0].clip == a.clip && r[0].in == a.in && r[0].out == a.out);
    CHECK(r[0].lights.size() == 2 && r[0].lights[0].pos.x == l.pos.x && r[0].lights[0].ride == Ride::Attached && !r[0].lights[0].on && r[0].lights[0].hue == 210);
    CHECK(r[0].fx.exposure == -.25f && r[0].fx.dof && r[0].fx.focusOn == 2 && r[0].fx.mirror); CHECK(r[0].fx.ev == 1.5f && r[0].fx.sharpness == .4f); CHECK(r[0].fx.world == 0 && r[0].fx.streets == .5f && r[0].fx.vehicles == .25f && r[0].fx.sirens == 2);
    { auto o = readSetups("rockstar-editor-vi-studio 1\nclip 0 1 c\npicture ev=-4\n"); CHECK(o.size() == 1 && o[0].fx.ev == -4 && o[0].fx.world == 1 && o[0].fx.streets == 1 && o[0].fx.vehicles == 1 && o[0].fx.sirens == 0); }
    { auto o = readSetups("rockstar-editor-vi-studio 1\nclip 0 1 c\npicture sirens=9\n"); CHECK(o.size() == 1 && o[0].fx.sirens == 2); } CHECK(r[1].empty() && !r[0].empty());
    CHECK(writeSetups(r) == writeSetups({a, b}));
    CHECK(readSetups("nonsense\nlight x=1").empty()); CHECK(readSetups("rockstar-editor-vi-studio 1\nlight x=1\nclip 0 1 c\nlight preset=99 type=-4 reach=nan\n")[0].lights[0].preset == 5);
    // moved, split, trimmed, deleted
    auto m = matchSetups({a, b}, {{"b", 0, 5}, {a.clip, a.in, a.out}}); CHECK(m[1].lights.size() == 2 && m[0].lights.empty());
    m = matchSetups({a, b}, {{a.clip, a.in, 5}, {a.clip, 5, a.out}, {"b", 0, 5}}); CHECK(m[0].lights.size() == 2 && m[1].lights.size() == 2 && m[2].lights.empty());
    m = matchSetups({a, b}, {{a.clip, a.in, 7}, {"b", 0, 5}}); CHECK(m[0].lights.size() == 2 && m[0].out == 7);
    m = matchSetups({a, b}, {{a.clip, 3, 7}, {"b", 0, 5}}); CHECK(m[0].lights.size() == 2);
    m = matchSetups({a, b}, {{"b", 0, 5}}); CHECK(m.size() == 1 && m[0].lights.empty());
    m = matchSetups({a, b}, {{a.clip, a.in, a.out}, {"b", 0, 5}, {"new", 0, 3}}); CHECK(m[2].empty() && m[0].lights.size() == 2);
    // directions and colours
    for (float p : {-80.f, 0.f, 45.f}) for (float y : {-170.f, 0.f, 90.f}) { float q, z; anglesOf(dirOf(p, y), q, z); CHECK(std::abs(q - p) < .01f && std::abs(z - y) < .01f); }
    Light c; c.hue = 120; c.sat = 1; c.val = 1; V3 g = rgbOf(c); CHECK(g.x < .01f && g.y > .99f && g.z < .01f);
    c.hue = 0; g = rgbOf(c); CHECK(g.x > .99f && g.y < .01f); c.hue = 240; g = rgbOf(c); CHECK(g.z > .99f && g.x < .01f); c.sat = 0; g = rgbOf(c); CHECK(g.x == 1 && g.y == 1 && g.z == 1);
    // objects: names, saving, geometry
    CHECK(modelHash("prop_am_barrel_wood_01a") == 0xB2FE9823B284FCE5 && modelHash("PROP_AM_Barrel_Wood_01a") == 0xB2FE9823B284FCE5);
    CHECK(modelHash("prop_am_door_roller_03a_3m5x3m5xm5") == 0xB694DD7EA4450657 && modelHash("prop_am_com_drugs_pharma_bagged_01a") == 0xFD9524DB2F9E8205);
    CHECK(typedModel("0xB2FE9823B284FCE5") == 0xB2FE9823B284FCE5 && !typedModel("0xZZ") && !typedModel("two words") && !typedModel(""));
    CHECK(propTitle("prop_am_barrel_wood_01a") == "Barrel Wood 01A"); CHECK(findProps("WOOD barrel").size() > 0 && findProps("").empty() && findProps("qqqq").empty());
    { int n = 0; for (auto& g : kPropGroups) { CHECK(g.first == n); n += g.count; } CHECK(n == kPropCount); for (auto* k : kProps) CHECK(k && *k && !strchr(k, ' ')); }
    Prop o; o.id = 7; o.model = 0xB2FE9823B284FCE5; o.name = "prop_am_barrel_wood_01a"; o.pos = {-1572.127f, 1262.13f, 6.17f}; o.yaw = 33.5f; o.scale = 2.5f; o.opacity = .5f; o.ride = Ride::Attached; o.part = 1; o.target = 2; o.timed = true; o.from = 3; o.until = 4.5f;
    { Setup s; s.clip = "c"; s.out = 5; s.props = {o}; CHECK(!s.empty()); auto t = readSetups(writeSetups({s})); CHECK(t.size() == 1 && t[0].props.size() == 1); auto& z = t[0].props[0];
      CHECK(z.model == o.model && z.name == o.name && z.pos.x == o.pos.x && z.yaw == o.yaw && z.scale == o.scale && z.opacity == o.opacity && z.ride == o.ride && z.part == 1 && z.target == 2 && z.timed && z.from == 3 && z.until == 4.5f && z.id > 0);
      CHECK(readSetups("rockstar-editor-vi-studio 1\nclip 0 1 c\nobject nonsense x\nobject\n")[0].props.empty()); m = matchSetups(t, {{"c", 0, 2}, {"c", 2, 5}}); CHECK(m[0].props.size() == 1 && m[1].props.size() == 1); }
    { Quat f = quatFromEuler({.3f, -.2f, 2}), q = quatFromEuler({.5f, 1.1f, -2.2f}); V3 fa{100, -50, 3}, a{101, -48, 7}, b; Quat w; Prop k; setPose(k, a, q, fa, f); poseOf(k, fa, f, b, w);
      CHECK(length(a - b) < 1e-4f && std::abs(std::abs(q.x * w.x + q.y * w.y + q.z * w.z + q.w * w.w) - 1) < 1e-5f); }
    CHECK(std::abs(lowest({}, {-1, -1, -.5f}, {1, 1, 2}, 2, {0, 0, 1}) + 1) < 1e-5f && std::abs(lowest(quatFromEuler({kPi / 2, 0, 0}), {-1, -3, 0}, {1, 1, 2}, 1, {0, 0, 1}) + 3) < 1e-4f);
    { float d = 50; CHECK(rayBox({0, -10, 1}, {0, 1, 0}, {}, quatFromEuler({0, 0, kPi / 4}), {-1, -1, 0}, {1, 1, 2}, d) && std::abs(d - (10 - std::sqrt(2.f))) < 1e-3f); d = 5; CHECK(!rayBox({0, -10, 1}, {0, 1, 0}, {}, {}, {-1, -1, 0}, {1, 1, 2}, d)); d = 50; CHECK(!rayBox({0, -10, 3}, {0, 1, 0}, {}, {}, {-1, -1, 0}, {1, 1, 2}, d)); }
    // files nobody would write by hand
    { auto t = readSetups("rockstar-editor-vi-studio 1\nclip 0 1 c\nobject 0x1 a x=1e30 y=-1e30 z=nan scale=0 opacity=9 yaw=1e9 part=99 ride=7 target=-4 sight=0 from=inf\nlight x=1e30 outer=nan level=-3\n"); auto& p = t[0].props[0];
      CHECK(p.pos.x == 30000 && p.pos.y == -30000 && p.pos.z == 0 && p.scale == .05f && p.opacity == 1 && std::abs(p.yaw) <= 180 && p.part == 8 && (int)p.ride == 2 && p.target == 0 && p.sight == 10 && t[0].lights[0].pos.x == 30000); }
    { std::string many = "rockstar-editor-vi-studio 1\nclip 0 1 c\n"; for (int i = 0; i < 500; i++) many += "object 0x2 b\n"; CHECK((int)readSetups(many)[0].props.size() == kMaxProps); }
    { Setup s; s.clip = "c d"; s.out = 5; s.props = {o}; s.lights.resize(2); const std::string good = writeSetups({s, s}); unsigned r = 1; auto rnd = [&] { return r = r * 1664525 + 1013904223, r >> 8; };
      for (int k = 0; k < 20000; k++) { std::string b = good; for (int j = rnd() % 6; j >= 0; j--) { size_t at = rnd() % b.size(); switch (rnd() % 3) { case 0: b[at] = char(rnd()); break; case 1: b.erase(at, rnd() % 40); break; default: b.insert(at, 1, "0-e.=\n "[rnd() % 7]); } if (b.empty()) b = "x"; }
        for (auto& x : readSetups(b)) { CHECK(x.props.size() <= kMaxProps && x.lights.size() <= kMaxLights); for (auto& p : x.props) CHECK(std::isfinite(p.pos.x + p.pos.y + p.pos.z + p.pitch + p.roll + p.yaw + p.from + p.until) && p.scale >= .05f && p.scale <= 20 && std::abs(p.pos.x) <= 30000 && p.part >= 0 && p.part < 9); } } }
    printf(bad ? "%d checks failed\n" : "all checks passed\n", bad);
    return bad;
}
