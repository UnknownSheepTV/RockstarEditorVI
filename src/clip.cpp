#include "clip.h"
#include <fstream>
#include <sstream>

const char* const kBlendNames[kBlends] = {"None", "Linear", "Smooth", "Ease In / Out"};
const char* const kShakeNames[kShakes] = {"None", "Handheld", "Vehicle", "Explosion", "Drunk"};

std::string fmtTime(float s) {
    s = std::max(0.f, s);
    int cs = (int)std::lround(s * 100);
    char b[32];
    snprintf(b, sizeof b, "%02d:%02d.%02d", cs / 6000, cs / 100 % 60, cs % 100);
    return b;
}
std::string safeName(std::string s) {
    for (char& c : s) if (strchr("<>:\"/\\|?*=[]", c) || (unsigned char)c < 32) c = '_';
    while (!s.empty() && (s.back() == ' ' || s.back() == '.')) s.pop_back();
    return s.empty() ? "Untitled" : s;
}

// ---- tracks -----------------------------------------------------------------------------------------------
template <class K> static size_t upper(const std::vector<K>& v, float t) {
    return std::upper_bound(v.begin(), v.end(), t, [](float a, const K& b) { return a < b.t; }) - v.begin();
}
bool Track::at(float t, V3& p, Quat& q) const {
    float from = x.empty() || x.front().t < 0.3f ? 0 : x.front().t - 0.05f;  // the first places are known a few frames into a recording
    if (x.empty() || t < from || t > x.back().t + 0.1f) return false;
    size_t b = upper(x, t);
    if (b == 0 || b == x.size()) { const XKey& k = b ? x.back() : x.front(); p = k.p; q = k.q; return true; }
    const XKey &k0 = x[b - 1], &k1 = x[b];
    float f = (t - k0.t) / std::max(1e-5f, k1.t - k0.t);
    if (k1.t - k0.t > 1.f) return false;             // it was gone in between
    if (length(k1.p - k0.p) > 8.f + 120.f * (k1.t - k0.t)) f = f < 0.5f ? 0.f : 1.f;  // a warp, not a move
    p = lerp(k0.p, k1.p, f);
    q = slerp(k0.q, k1.q, f);
    return true;
}
CamPose Clip::gameCam(float t) const {
    CamPose c;
    if (cam.empty()) return c;
    size_t b = upper(cam, t);
    if (b == 0 || b == cam.size()) { const CamKey& k = b ? cam.back() : cam.front(); return {k.p, k.q, k.fov, 0}; }
    const CamKey &k0 = cam[b - 1], &k1 = cam[b];
    float f = (t - k0.t) / std::max(1e-5f, k1.t - k0.t);
    if (length(k1.p - k0.p) > 3.f + 120.f * (k1.t - k0.t)) f = f < 0.5f ? 0.f : 1.f;  // a cut
    return {lerp(k0.p, k1.p, f), slerp(k0.q, k1.q, f), lerp(k0.fov, k1.fov, f), 0};
}
size_t Clip::bytes() const {
    size_t n = cam.size() * sizeof(CamKey);
    for (auto& t : tracks) n += t.x.size() * sizeof(XKey) + t.pose.bytes();
    return n;
}

// ---- clip files -------------------------------------------------------------------------------------------
uint64_t sessionId() {
    static uint64_t id = [] { FILETIME c, e, k, u; GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u); return (uint64_t(c.dwHighDateTime) << 32 | c.dwLowDateTime) ^ GetCurrentProcessId(); }();
    return id;
}
constexpr uint32_t kMagic = 0x43365652, kVersion = 2;  // "RV6C"; 2: looks and lights of vehicles
struct Out {
    std::ofstream f;
    template <class T> void v(const T& x) { f.write((const char*)&x, sizeof x); }
    void s(const std::string& x) { v<uint32_t>((uint32_t)x.size()); f.write(x.data(), x.size()); }
    template <class T> void a(const std::vector<T>& x) { v<uint64_t>(x.size()); f.write((const char*)x.data(), x.size() * sizeof(T)); }
};
struct In {
    std::ifstream f;
    uint64_t size = 0;
    template <class T> void v(T& x) { f.read((char*)&x, sizeof x); }
    void s(std::string& x) { uint32_t n = 0; v(n); if (!f || n > 4096) { f.setstate(std::ios::failbit); return; } x.resize(n); f.read(x.data(), n); }
    template <class T> void a(std::vector<T>& x) {
        uint64_t n = 0;
        v(n);
        if (!f || n > size / sizeof(T)) { f.setstate(std::ios::failbit); return; }
        x.resize((size_t)n);
        f.read((char*)x.data(), n * sizeof(T));
    }
};
static std::filesystem::path clipPath(const std::string& id, const wchar_t* ext) { return clipsDir() / (wide(id) + ext); }

uint32_t Track::lightsAt(float t) const {
    uint32_t r = lights.empty() ? 0 : lights.front().on;
    for (auto& k : lights) { if (k.t > t) break; r = k.on; }
    return r;
}
bool saveClip(Clip& c) {
    auto tmp = clipPath(c.id, L".tmp"), dst = clipPath(c.id, L".rec");
    {
        Out o{std::ofstream(tmp, std::ios::binary)};
        if (!o.f) { logf("the clip file can't be written"); return false; }
        o.v(kMagic); o.v(kVersion);
        o.s(c.name); o.v(c.duration); o.v(c.made); o.v(c.peds); o.v(c.vehicles); o.a(c.thumb);
        o.v(c.session); o.v(c.h); o.v(c.m); o.v(c.s); o.v(c.w1); o.v(c.w2); o.v(c.wp);
        o.a(c.cam);
        o.v<uint32_t>((uint32_t)c.tracks.size());
        for (auto& t : c.tracks) {
            o.v(t.type); o.v(t.player); o.v(t.model); o.v(t.ptr); o.v(t.slot);
            o.a(t.x);
            o.a(t.look.parts); o.v(t.look.kit); o.v(t.look.preset); o.v(t.look.plate); o.a(t.lights);
            o.a(t.pose.layout.groups); o.v(t.pose.layout.bones);
            o.a(t.pose.ref); o.a(t.pose.times); o.a(t.pose.offsets); o.a(t.pose.data);
        }
        o.f.flush();
        if (!o.f) { logf("writing the clip failed (disk full?)"); o.f.close(); std::error_code ec; std::filesystem::remove(tmp, ec); return false; }
    }
    std::error_code ec;
    std::filesystem::rename(tmp, dst, ec);
    c.fileSize = std::filesystem::file_size(dst, ec);
    logf("clip \"%s\" saved: %.1f s, %d peds, %d vehicles, %.1f MB", c.name.c_str(), c.duration, c.peds, c.vehicles, c.fileSize / 1048576.0);
    return !ec;
}
static bool readInfo(In& i, ClipInfo& c, uint32_t* version = nullptr) {
    uint32_t m = 0, ver = 0;
    i.v(m); i.v(ver);
    if (!i.f || m != kMagic || ver < 1 || ver > kVersion) return false;
    if (version) *version = ver;
    i.s(c.name); i.v(c.duration); i.v(c.made); i.v(c.peds); i.v(c.vehicles); i.a(c.thumb);
    if (c.thumb.size() != kThumbW * kThumbH) c.thumb.clear();
    c.fileSize = i.size;
    std::error_code ec;
    c.audio = std::filesystem::exists(clipPath(c.id, L".wav"), ec);
    return bool(i.f) && std::isfinite(c.duration);
}
static bool open(In& i, const std::filesystem::path& p) {
    std::error_code ec;
    i.size = std::filesystem::file_size(p, ec);
    i.f.open(p, std::ios::binary);
    return !ec && i.f;
}
std::shared_ptr<Clip> loadClip(const std::string& id) {
    In i;
    auto c = std::make_shared<Clip>();
    c->id = id;
    if (!open(i, clipPath(id, L".rec")) || !readInfo(i, *c, &c->version)) return nullptr;
    i.v(c->session); i.v(c->h); i.v(c->m); i.v(c->s); i.v(c->w1); i.v(c->w2); i.v(c->wp);
    i.a(c->cam);
    uint32_t n = 0;
    i.v(n);
    if (!i.f || n > 4096) return nullptr;
    c->tracks.resize(n);
    for (auto& t : c->tracks) {
        i.v(t.type); i.v(t.player); i.v(t.model); i.v(t.ptr); i.v(t.slot);
        i.a(t.x);
        if (c->version >= 2) { i.a(t.look.parts); i.v(t.look.kit); i.v(t.look.preset); i.v(t.look.plate); i.a(t.lights); }
        i.a(t.pose.layout.groups); i.v(t.pose.layout.bones);
        i.a(t.pose.ref); i.a(t.pose.times); i.a(t.pose.offsets); i.a(t.pose.data);
        if (!i.f) { logf("clip %s is cut short", id.c_str()); return nullptr; }
        // a damaged file must not read outside its data
        auto& p = t.pose;
        uint64_t sum = 0;
        for (auto g : p.layout.groups) sum += g;
        bool ok = p.ref.size() == p.layout.bones && sum == p.layout.bones && p.times.size() == p.offsets.size();
        for (auto o : p.offsets) ok &= o + 2 * ((p.layout.bones + 7) / 8) <= p.data.size();
        if (!ok) p = {};
    }
    return c;
}
std::vector<ClipInfo> listClips() {
    std::vector<ClipInfo> r;
    std::error_code ec;
    for (auto& e : std::filesystem::directory_iterator(clipsDir(), ec)) {
        if (e.path().extension() != L".rec") continue;
        In i;
        ClipInfo c;
        c.id = utf8(e.path().stem().wstring());
        if (open(i, e.path()) && readInfo(i, c)) r.push_back(std::move(c));
    }
    std::sort(r.begin(), r.end(), [](const ClipInfo& a, const ClipInfo& b) {
        FILETIME x, y;
        SystemTimeToFileTime(&a.made, &x);
        SystemTimeToFileTime(&b.made, &y);
        return CompareFileTime(&x, &y) > 0;
    });
    return r;
}
bool renameClip(const std::string& id, const std::string& name) {
    auto c = loadClip(id);
    if (!c) return false;
    c->name = name;
    return saveClip(*c);
}
void deleteClip(const std::string& id) {
    std::error_code ec;
    std::filesystem::remove(clipPath(id, L".rec"), ec);
    std::filesystem::remove(clipPath(id, L".wav"), ec);
}

// ---- timeline ---------------------------------------------------------------------------------------------
float Entry::speedAt(float t) const {
    float s = 1;
    for (auto& m : marks) if (m.t <= t + 1e-4f) s = m.speed;
    return std::clamp(s, 0.05f, 4.f);
}
// walks the pieces of constant speed between in and out
template <class F> static void pieces(const Entry& e, F f) {
    float a = e.in;
    while (a < e.out - 1e-4f) {
        float b = e.out;
        for (auto& m : e.marks) if (m.t > a + 1e-4f) { b = std::min(b, m.t); break; }
        if (!f(a, b, e.speedAt(a))) return;
        a = b;
    }
}
float Entry::length() const { return videoTime(out); }
float Entry::videoTime(float t) const {
    float v = 0;
    pieces(*this, [&](float a, float b, float s) { v += (std::clamp(t, a, b) - a) / s; return t > b; });
    return v;
}
float Entry::clipTime(float v) const {
    float r = out;
    pieces(*this, [&](float a, float b, float s) {
        float d = (b - a) / s;
        if (v <= d) { r = a + std::max(0.f, v) * s; return false; }
        v -= d;
        return true;
    });
    return r;
}
float Entry::fadeAt(float v) const {
    float f = 1, l = length();
    if (fadeIn > 0) f = std::min(f, v / fadeIn);
    if (fadeOut > 0) f = std::min(f, (l - v) / fadeOut);
    return std::clamp(f, 0.f, 1.f);
}
float Project::length() const { float l = 0; for (auto& e : entries) l += e.length(); return l; }
bool Project::find(float v, int& entry, float& in) const {
    for (int i = 0; i < (int)entries.size(); i++) {
        float l = entries[i].length();
        if (v < l || (i + 1 == (int)entries.size() && v <= l + 1e-3f)) { entry = i; in = std::clamp(v, 0.f, l); return true; }
        v -= l;
    }
    return false;
}

// ---- camera -----------------------------------------------------------------------------------------------
Quat lookRotation(V3 d) {
    d = normalize(d);
    return quatFromEuler({std::asin(std::clamp(d.z, -1.f, 1.f)), 0, std::atan2(-d.x, d.y)});
}
bool trackTarget(const Clip& c, int i, float t, V3& p, Quat& yaw) {
    if (i < 0 || i >= (int)c.tracks.size()) return false;
    const Track& tr = c.tracks[i];
    Quat q;
    if (!tr.at(std::clamp(t, tr.first(), tr.last()), p, q)) return false;
    V3 f = rotate(q, {0, 1, 0});
    float a = std::atan2(-f.x, f.y);
    yaw = {0, 0, std::sin(a / 2), std::cos(a / 2)};
    return true;
}
static CamPose world(const Marker& m, const Clip& c, float t) {
    CamPose r{m.pos, quatFromEuler(m.rot), m.fov, m.focus};
    V3 p;
    Quat y;
    if (trackTarget(c, m.attach, t, p, y)) { r.pos = p + rotate(y, m.pos); r.rot = mul(y, r.rot); }
    return r;
}
static Quat aim(const Marker& m, const Clip& c, float t, V3 from, Quat own) {
    V3 p;
    Quat y;
    if (!trackTarget(c, m.lookAt, t, p, y)) return own;
    if (c.tracks[m.lookAt].type == 0) p.z += 0.45f;  // a ped's chest rather than its hips
    return lookRotation(p - from);
}
static Quat near4(Quat a, Quat ref) { return a.x * ref.x + a.y * ref.y + a.z * ref.z + a.w * ref.w < 0 ? Quat{-a.x, -a.y, -a.z, -a.w} : a; }

CamPose evalCamera(const Entry& e, const Clip& c, float t, float shakeTime) {
    const auto& ms = e.marks;
    if (ms.empty()) return c.gameCam(t);
    int i = -1;
    for (int k = 0; k < (int)ms.size(); k++) if (ms[k].t <= t + 1e-4f) i = k;
    if (i < 0) { if (!ms[0].free) return c.gameCam(t); i = 0; }
    const Marker& a = ms[i];
    if (!a.free) return c.gameCam(t);
    CamPose r = world(a, c, t);
    const Marker* b = i + 1 < (int)ms.size() && t >= a.t ? &ms[i + 1] : nullptr;
    if (b && a.blend != kCut) {
        // the next marker may be the recorded camera: blend into where that camera is then
        auto at = [&](int k) { return ms[k].free ? world(ms[k], c, t) : c.gameCam(ms[k].t); };
        CamPose n = at(i + 1);
        float h = std::max(1e-4f, b->t - a.t), f = std::clamp((t - a.t) / h, 0.f, 1.f);
        Quat q0 = r.rot, q1 = near4(n.rot, q0);
        if (a.blend == kSmooth) {
            // cubic Hermite through the markers, with the slope at a marker taken from its neighbours (so the camera
            // does not stop at every marker); at a cut or the first and last marker the slope is that of the segment
            bool hasP = i > 0 && ms[i - 1].free && ms[i - 1].blend != kCut, hasN = i + 2 < (int)ms.size() && b->free && b->blend != kCut && ms[i + 2].free;
            CamPose p = hasP ? at(i - 1) : r, m = hasN ? at(i + 2) : n;
            float h0 = hasP ? std::max(1e-4f, a.t - ms[i - 1].t) : h, h1 = hasN ? std::max(1e-4f, ms[i + 2].t - b->t) : h;
            auto curve = [&](float vp, float v0, float v1, float vn) {
                float d = (v1 - v0) / h;
                float s0 = hasP ? ((v0 - vp) / h0 * h + d * h0) / (h + h0) : d;  // weighted by the other side's length
                float s1 = hasN ? (d * h1 + (vn - v1) / h1 * h) / (h + h1) : d;
                float f2 = f * f, f3 = f2 * f;
                return (2 * f3 - 3 * f2 + 1) * v0 + (f3 - 2 * f2 + f) * h * s0 + (-2 * f3 + 3 * f2) * v1 + (f3 - f2) * h * s1;
            };
            r.pos = {curve(p.pos.x, r.pos.x, n.pos.x, m.pos.x), curve(p.pos.y, r.pos.y, n.pos.y, m.pos.y), curve(p.pos.z, r.pos.z, n.pos.z, m.pos.z)};
            Quat qp = near4(p.rot, q0), qn = near4(m.rot, q1);
            r.rot = normalize(Quat{curve(qp.x, q0.x, q1.x, qn.x), curve(qp.y, q0.y, q1.y, qn.y), curve(qp.z, q0.z, q1.z, qn.z), curve(qp.w, q0.w, q1.w, qn.w)});
            r.fov = curve(p.fov, r.fov, n.fov, m.fov);
        } else {
            if (a.blend == kEase) f = f * f * (3 - 2 * f);
            r.pos = lerp(r.pos, n.pos, f);
            r.rot = slerp(q0, q1, f);
            r.fov = lerp(r.fov, n.fov, f);
        }
        if (a.focus > 0 && b->focus > 0) r.focus = lerp(a.focus, b->focus, f);
        if (a.lookAt >= 0 || (b->free && b->lookAt >= 0)) {
            Quat la = aim(a, c, t, r.pos, r.rot), lb = b->free ? aim(*b, c, t, r.pos, r.rot) : r.rot;
            r.rot = slerp(la, lb, f);
        }
    } else if (a.lookAt >= 0) r.rot = aim(a, c, t, r.pos, r.rot);

    if (a.shake != kNoShake && a.shakeAmount > 0) {
        struct S { float f, rot, pos; };
        static const S s[kShakes] = {{0, 0, 0}, {0.55f, 0.016f, 0.02f}, {6.f, 0.006f, 0.012f}, {9.f, 0.04f, 0.06f}, {0.3f, 0.09f, 0.12f}};
        auto noise = [&](float seed) {  // smooth, repeatable: the export shakes as the preview did
            float x = shakeTime * s[a.shake].f * 2 * kPi;
            return std::sin(x + seed) * 0.5f + std::sin(x * 2.17f + seed * 3.1f) * 0.3f + std::sin(x * 4.31f + seed * 5.7f) * 0.2f;
        };
        float k = a.shakeAmount;
        if (a.shake == kExplosionShake) k *= std::exp(-(t - a.t) * 1.6f);
        r.rot = mul(r.rot, quatFromEuler({noise(1) * s[a.shake].rot * k, noise(2) * s[a.shake].rot * 0.6f * k, noise(3) * s[a.shake].rot * k}));
        r.pos = r.pos + V3{noise(4), noise(5), noise(6)} * (s[a.shake].pos * k);
    }
    r.fov = std::clamp(r.fov, 1.f, 130.f);
    return r;
}

// ---- project files: plain text, one "key value" a line ------------------------------------------------------
static std::filesystem::path projPath(const std::string& f) { return projectsDir() / (wide(f) + L".rproj"); }
bool saveProject(Project& p) {
    if (p.file.empty()) {
        std::string b = safeName(p.name);
        std::error_code ec;
        p.file = b;
        for (int i = 2; std::filesystem::exists(projPath(p.file), ec); i++) p.file = b + " " + std::to_string(i);
    }
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o.precision(9);
    o << "rockstar-editor-vi-project 1\nname " << p.name << "\n";
    for (auto& e : p.entries) {
        o << "clip " << e.clip << "\nclipname " << e.name << "\nrange " << e.in << ' ' << e.out << "\nfade " << e.fadeIn << ' ' << e.fadeOut << "\nvolume " << e.volume << "\n";
        for (auto& m : e.marks)
            o << "marker " << m.t << ' ' << m.free << ' ' << m.pos.x << ' ' << m.pos.y << ' ' << m.pos.z << ' ' << m.rot.x << ' ' << m.rot.y << ' ' << m.rot.z << ' '
              << m.fov << ' ' << m.blend << ' ' << m.speed << ' ' << m.attach << ' ' << m.lookAt << ' ' << m.shake << ' ' << m.shakeAmount << ' ' << m.focus << "\n";
    }
    auto tmp = projectsDir() / (wide(p.file) + L".tmp");
    { std::ofstream f(tmp, std::ios::binary); f << o.str(); if (!f) return false; }
    return MoveFileExW(tmp.c_str(), projPath(p.file).c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}
bool loadProject(const std::string& file, Project& p) {
    std::ifstream f(projPath(file), std::ios::binary);
    std::string line;
    if (!std::getline(f, line) || line.rfind("rockstar-editor-vi-project", 0) != 0) return false;
    p = {};
    p.file = file;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t sp = line.find(' ');
        std::string k = line.substr(0, sp), v = sp == std::string::npos ? "" : line.substr(sp + 1);
        std::istringstream s(v);
        s.imbue(std::locale::classic());
        if (k == "name") p.name = v;
        else if (k == "clip") { p.entries.emplace_back(); p.entries.back().clip = v; }
        else if (p.entries.empty()) continue;
        else if (k == "clipname") p.entries.back().name = v;
        else if (k == "range") s >> p.entries.back().in >> p.entries.back().out;
        else if (k == "fade") s >> p.entries.back().fadeIn >> p.entries.back().fadeOut;
        else if (k == "volume") s >> p.entries.back().volume;
        else if (k == "marker") {
            Marker m;
            s >> m.t >> m.free >> m.pos.x >> m.pos.y >> m.pos.z >> m.rot.x >> m.rot.y >> m.rot.z >> m.fov >> m.blend >> m.speed >> m.attach >> m.lookAt >> m.shake >> m.shakeAmount >> m.focus;
            if (!s) continue;
            m.blend = std::clamp(m.blend, 0, kBlends - 1);
            m.shake = std::clamp(m.shake, 0, kShakes - 1);
            p.entries.back().marks.push_back(m);
        }
    }
    for (auto& e : p.entries) std::stable_sort(e.marks.begin(), e.marks.end(), [](auto& a, auto& b) { return a.t < b.t; });
    return true;
}
std::vector<ProjectInfo> listProjects() {
    std::vector<std::pair<std::filesystem::file_time_type, ProjectInfo>> v;
    std::error_code ec;
    for (auto& e : std::filesystem::directory_iterator(projectsDir(), ec)) {
        if (e.path().extension() != L".rproj") continue;
        Project p;
        if (!loadProject(utf8(e.path().stem().wstring()), p)) continue;
        v.push_back({e.last_write_time(ec), {p.file, p.name, (int)p.entries.size(), p.length(), p.entries.empty() ? "" : p.entries[0].clip}});
    }
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first > b.first; });
    std::vector<ProjectInfo> r;
    for (auto& x : v) r.push_back(x.second);
    return r;
}
void deleteProject(const std::string& file) { std::error_code ec; std::filesystem::remove(projPath(file), ec); }
