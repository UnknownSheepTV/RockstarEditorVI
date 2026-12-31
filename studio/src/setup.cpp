#include "setup.h"
#include "catalogue.h"
#include <sstream>

std::vector<Setup> g_setups;

const PresetInfo kPresets[6] = {  // the game's own six, in its order
    {0xE86B776B, "Stage Light", 1, 20, 60, .1f, .1f, 8},    {0x8B228D7F, "Reflector", 3, 20, 60, .75f, .75f, 8},
    {0x88C6A4A7, "Camera Flash", 1, 10, 80, .05f, .05f, 12}, {0xE3A00975, "Ring Light", 1, 10, 80, .3f, .3f, 12},
    {0x05FCF8DE, "Softbox", 3, 20, 60, .75f, .75f, 12},     {0x1FA6C67D, "Bulb", 0, 20, 60, .02f, .02f, 12},
};
void applyPreset(Light& l, int preset) {
    l.preset = std::clamp(preset, 0, 5);
    const PresetInfo& p = kPresets[l.preset];
    l.type = p.type; l.inner = p.inner; l.outer = p.outer; l.w = p.w; l.h = p.h; l.reach = p.reach;
    l.rectH = 90; l.rectV = 0;
    l.colour = false; l.hue = 0; l.sat = 0; l.val = 1;
}
V3 rgbOf(const Light& l) {
    float h = std::fmod(std::fmod(l.hue, 360.f) + 360.f, 360.f) / 60.f, c = l.val * l.sat, x = c * (1 - std::abs(std::fmod(h, 2.f) - 1)), m = l.val - c;
    static const int at[6][3] = {{2, 1, 0}, {1, 2, 0}, {0, 2, 1}, {0, 1, 2}, {1, 0, 2}, {2, 0, 1}};
    const float v[3] = {0, x, c};
    const int* a = at[std::min(5, int(h))];
    return {v[a[0]] + m, v[a[1]] + m, v[a[2]] + m};
}
V3 dirOf(float pitch, float yaw) {
    float p = pitch * kPi / 180, y = yaw * kPi / 180;
    return {-std::sin(y) * std::cos(p), std::cos(y) * std::cos(p), std::sin(p)};
}
void anglesOf(V3 d, float& pitch, float& yaw) {
    d = normalize(d);
    pitch = std::asin(std::clamp(d.z, -1.f, 1.f)) * 180 / kPi;
    if (std::abs(d.x) + std::abs(d.y) > 1e-5f) yaw = std::atan2(-d.x, d.y) * 180 / kPi;
}

// ---- the file ---------------------------------------------------------------------------------------------
template <class L, class F> static void lightFields(L& l, F f) {
    f("on", l.on); f("ride", l.ride); f("target", l.target); f("aim", l.aim); f("x", l.pos.x); f("y", l.pos.y); f("z", l.pos.z);
    f("pitch", l.pitch); f("yaw", l.yaw); f("roll", l.roll); f("preset", l.preset); f("type", l.type); f("inner", l.inner); f("outer", l.outer);
    f("w", l.w); f("h", l.h); f("recth", l.rectH); f("rectv", l.rectV); f("level", l.level); f("reach", l.reach);
    f("colour", l.colour); f("hue", l.hue); f("sat", l.sat); f("val", l.val);
}
const Part kParts[9] = {{"Whole Body", ""}, {"Right Hand", "ph_r_hand"}, {"Left Hand", "ph_l_hand"}, {"Head", "skel_head"}, {"Chest", "skel_spine3"},
                        {"Hips", "skel_pelvis"}, {"Right Foot", "skel_r_foot"}, {"Left Foot", "skel_l_foot"}, {"Neck", "skel_neck0"}};
template <class L, class F> static void propFields(L& p, F f) {
    f("on", p.on); f("ride", p.ride); f("target", p.target); f("part", p.part); f("x", p.pos.x); f("y", p.pos.y); f("z", p.pos.z);
    f("pitch", p.pitch); f("roll", p.roll); f("yaw", p.yaw); f("scale", p.scale); f("opacity", p.opacity); f("sight", p.sight);
    f("timed", p.timed); f("from", p.from); f("until", p.until);
}
template <class X, class F> static void fxFields(X& x, F f) {
    f("filter", x.filter); f("amount", x.filterAmount); f("exposure", x.exposure); f("contrast", x.contrast); f("saturation", x.saturation);
    f("gamma", x.gamma); f("shadows", x.shadows); f("highlights", x.highlights); f("temperature", x.temperature); f("tint", x.tint);
    f("vignette", x.vignette); f("grain", x.grain); f("bloom", x.bloom); f("flare", x.flare); f("chroma", x.chroma); f("mirror", x.mirror);
    f("dof", x.dof); f("focuson", x.focusOn); f("focus", x.focus); f("aperture", x.aperture); f("shutter", x.shutter);
    f("ev", x.ev); f("sharpness", x.sharpness);
    f("world", x.world); f("streets", x.streets); f("vehicles", x.vehicles); f("sirens", x.sirens);
}
struct Put {
    std::string& s;
    template <class T> void operator()(const char* k, const T& v) {
        char b[64];
        if constexpr (std::is_same_v<T, float>) snprintf(b, sizeof b, " %s=%.9g", k, v);
        else snprintf(b, sizeof b, " %s=%d", k, (int)v);
        s += b;
    }
};
struct Get {
    const std::map<std::string, float>& m;
    template <class T> void operator()(const char* k, T& v) {
        auto i = m.find(k);
        if (i == m.end() || !std::isfinite(i->second)) return;
        if constexpr (std::is_same_v<T, float>) v = i->second;
        else if constexpr (std::is_same_v<T, bool>) v = i->second != 0;
        else v = T(int(std::clamp(i->second, -1e6f, 1e6f)));
    }
};
static std::string fxText(const Fx& x) { std::string s; fxFields(x, Put{s}); return s; }
bool Setup::empty() const { static const std::string plain = fxText({}); return lights.empty() && props.empty() && fxText(fx) == plain; }

std::string writeSetups(const std::vector<Setup>& all) {
    std::string o = "rockstar-editor-vi-studio 1\n";
    for (auto& s : all) {
        char b[96];
        snprintf(b, sizeof b, "clip %.9g %.9g ", s.in, s.out);
        o += b + s.clip + "\n";
        for (auto& l : s.lights) { o += "light"; lightFields(l, Put{o}); o += "\n"; }
        for (auto& p : s.props) {
            snprintf(b, sizeof b, "object 0x%016llX ", (unsigned long long)p.model);
            o += b + (p.name.empty() ? std::string("-") : p.name);
            propFields(p, Put{o});
            o += "\n";
        }
        o += "picture" + fxText(s.fx) + "\n";
    }
    return o;
}
static void tidyPos(V3& p) { for (float* f : {&p.x, &p.y, &p.z}) *f = std::clamp(*f, -30000.f, 30000.f); }
static void tidy(Light& l) {
    tidyPos(l.pos);
    l.preset = std::clamp(l.preset, 0, 5); l.type = std::clamp(l.type, 0, 3);
    l.ride = Ride(std::clamp((int)l.ride, 0, 2));
    l.inner = std::clamp(l.inner, 0.f, 90.f); l.outer = std::clamp(l.outer, 0.f, 90.f);
    l.rectH = std::clamp(l.rectH, 0.f, 90.f); l.rectV = std::clamp(l.rectV, 0.f, 90.f);
    l.w = std::clamp(l.w, 0.f, 10.f); l.h = std::clamp(l.h, 0.f, 10.f);
    l.level = std::clamp(l.level, 0.f, 100.f); l.reach = std::clamp(l.reach, .1f, 50.f);
}
static void tidy(Prop& p) {
    tidyPos(p.pos);
    for (float* a : {&p.pitch, &p.roll, &p.yaw}) *a = std::remainder(*a, 360.f);
    p.ride = Ride(std::clamp((int)p.ride, 0, 2)); p.part = std::clamp(p.part, 0, 8); p.target = std::max(p.target, 0);
    p.scale = std::clamp(p.scale, .05f, 20.f); p.opacity = std::clamp(p.opacity, 0.f, 1.f); p.sight = std::clamp(p.sight, 10.f, 3000.f);
}
std::vector<Setup> readSetups(const std::string& text) {
    std::vector<Setup> r;
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line) || line.rfind("rockstar-editor-vi-studio", 0) != 0) return r;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream ls(line);
        std::string kind;
        ls >> kind;
        if (kind == "clip") {
            Setup s;
            ls >> s.in >> s.out;
            ls.get();
            std::getline(ls, s.clip);
            r.push_back(std::move(s));
            continue;
        }
        if (r.empty()) continue;
        Prop o;
        if (kind == "object") {
            std::string hash;
            ls >> hash >> o.name;
            o.model = hash.rfind("0x", 0) == 0 ? strtoull(hash.c_str() + 2, nullptr, 16) : 0;
        }
        std::map<std::string, float> m;
        for (std::string w; ls >> w;)
            if (auto e = w.find('='); e != w.npos) m[w.substr(0, e)] = (float)atof(w.c_str() + e + 1);
        if (kind == "light" && r.back().lights.size() < kMaxLights) {
            Light l;
            lightFields(l, Get{m});
            tidy(l);
            r.back().lights.push_back(l);
        } else if (kind == "object" && o.model && r.back().props.size() < kMaxProps) {
            propFields(o, Get{m});
            tidy(o);
            o.id = newPropId();
            r.back().props.push_back(std::move(o));
        } else if (kind == "picture") {
            fxFields(r.back().fx, Get{m});
            r.back().fx.sirens = std::clamp(r.back().fx.sirens, 0, 2);
        }
    }
    return r;
}

// ---- which clip is which ----------------------------------------------------------------------------------
std::vector<Setup> matchSetups(const std::vector<Setup>& old, const std::vector<Key>& now) {
    auto near_ = [](float a, float b) { return std::abs(a - b) < 1e-3f; };
    std::vector<Setup> r(now.size());
    std::vector<int> from(now.size(), -1);
    std::vector<char> used(old.size());
    auto pass = [&](bool share, auto same) {  // the nearest in order wins
        for (size_t i = 0; i < now.size(); i++) {
            if (from[i] >= 0) continue;
            int best = -1;
            for (size_t j = 0; j < old.size(); j++)
                if ((share || !used[j]) && old[j].clip == now[i].clip && same(old[j], now[i]) &&
                    (best < 0 || std::abs(int(j) - int(i)) < std::abs(best - int(i)))) best = int(j);
            if (best >= 0) from[i] = best, used[best] = 1;
        }
    };
    pass(false, [&](const Setup& o, const Key& k) { return near_(o.in, k.in) && near_(o.out, k.out); });
    pass(false, [&](const Setup& o, const Key& k) { return near_(o.in, k.in) || near_(o.out, k.out); });              // one end moved
    pass(true, [&](const Setup& o, const Key& k) { return near_(o.out, k.out) || near_(o.in, k.in); });               // the other half of a split
    if (old.size() == now.size()) pass(false, [](const Setup&, const Key&) { return true; });  // both ends moved at once
    for (size_t i = 0; i < now.size(); i++) {
        if (from[i] >= 0) r[i] = old[from[i]];
        r[i].clip = now[i].clip; r[i].in = now[i].in; r[i].out = now[i].out;
    }
    return r;
}

// ---- objects ----------------------------------------------------------------------------------------------
int newPropId() { static std::atomic<int> n{1}; return n++; }
uint64_t modelHash(const std::string& text) {  // the low half of MurmurHash3 x64 128
    std::string s = text;
    for (char& c : s) c = c == '\\' ? '/' : (c >= 'A' && c <= 'Z') ? char(c + 32) : c;
    const uint64_t c1 = 0x87C37B91114253D5, c2 = 0x4CF5AD432745937F;
    auto rot = [](uint64_t v, int n) { return v << n | v >> (64 - n); };
    auto mix = [](uint64_t k) { k ^= k >> 33; k *= 0xFF51AFD7ED558CCD; k ^= k >> 33; k *= 0xC4CEB9FE1A85EC53; return k ^ k >> 33; };
    uint64_t h1 = 0, h2 = 0;
    const size_t n = s.size() / 16;
    for (size_t i = 0; i < n; i++) {
        uint64_t k[2];
        memcpy(k, s.data() + i * 16, 16);
        h1 = (rot(h1 ^ rot(k[0] * c1, 31) * c2, 27) + h2) * 5 + 0x52DCE729;
        h2 = (rot(h2 ^ rot(k[1] * c2, 33) * c1, 31) + h1) * 5 + 0x38495AB5;
    }
    uint64_t k[2] = {};
    memcpy(k, s.data() + n * 16, s.size() - n * 16);
    h2 ^= rot(k[1] * c2, 33) * c1;
    h1 ^= rot(k[0] * c1, 31) * c2;
    h1 ^= s.size(); h2 ^= s.size();
    h1 += h2; h2 += h1;
    return mix(h1) + mix(h2);
}
std::string propTitle(const std::string& name) {
    std::string r = name.rfind("prop_am_", 0) == 0 ? name.substr(8) : name.rfind("prop_", 0) == 0 ? name.substr(5) : name;
    bool start = true, number = false;
    for (char& c : r) {
        if (c == '_') { c = ' '; start = true; continue; }
        if (start) number = c >= '0' && c <= '9';
        if ((start || number) && c >= 'a' && c <= 'z') c -= 32;
        start = false;
    }
    return r;
}
std::vector<int> findProps(const std::string& words) {
    std::vector<std::string> w;
    std::string low = words;
    for (char& c : low) c = c == '_' ? ' ' : (c >= 'A' && c <= 'Z') ? char(c + 32) : c;
    std::istringstream s(low);
    for (std::string x; s >> x;) w.push_back(x);
    std::vector<int> r;
    for (int i = 0; i < kPropCount && !w.empty(); i++)
        if (std::all_of(w.begin(), w.end(), [&](auto& x) { return strstr(kProps[i], x.c_str()); })) r.push_back(i);
    return r;
}
uint64_t typedModel(const std::string& t) {
    if (t.empty() || t.find_first_of(" \t=") != t.npos) return 0;
    if (t.rfind("0x", 0) != 0 && t.rfind("0X", 0) != 0) return modelHash(t);
    char* end;
    uint64_t h = strtoull(t.c_str() + 2, &end, 16);
    return *end ? 0 : h;
}
void setPose(Prop& p, V3 at, Quat q, V3 frameAt, Quat frame) {
    p.pos = rotate(conj(frame), at - frameAt);
    V3 e = eulerFromQuat(mul(conj(frame), q)) * (180 / kPi);
    p.pitch = e.x; p.roll = e.y; p.yaw = e.z;
    for (float* a : {&p.pitch, &p.roll, &p.yaw}) *a = std::round(*a * 1000) / 1000 + 0.f;  // no -0
}
void poseOf(const Prop& p, V3 frameAt, Quat frame, V3& at, Quat& q) {
    at = frameAt + rotate(frame, p.pos);
    q = normalize(mul(frame, quatFromEuler(V3{p.pitch, p.roll, p.yaw} * (kPi / 180))));
}
float lowest(Quat q, V3 lo, V3 hi, float scale, V3 up) {
    float z = 1e9f;
    for (int i = 0; i < 8; i++) z = std::min(z, dot(up, rotate(q, V3{i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z} * scale)));
    return z;
}
bool rayBox(V3 from, V3 dir, V3 at, Quat q, V3 lo, V3 hi, float& far_) {
    V3 o = rotate(conj(q), from - at), d = rotate(conj(q), dir);
    float a = 0, b = far_;
    const float O[] = {o.x, o.y, o.z}, D[] = {d.x, d.y, d.z}, L[] = {lo.x, lo.y, lo.z}, H[] = {hi.x, hi.y, hi.z};
    for (int i = 0; i < 3; i++) {
        if (std::abs(D[i]) < 1e-7f) { if (O[i] < L[i] || O[i] > H[i]) return false; continue; }
        float x = (L[i] - O[i]) / D[i], y = (H[i] - O[i]) / D[i];
        a = std::max(a, std::min(x, y)); b = std::min(b, std::max(x, y));
        if (a > b) return false;
    }
    if (a <= 0) return false;  // from inside it
    far_ = a;
    return true;
}
