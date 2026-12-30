// The rows of the Objects tab: choosing one from the game's own, setting it up, and keeping sets of them.
#include "studio.h"
#include "catalogue.h"
#include <fstream>
using namespace fork;

namespace {
std::string g_search;
std::vector<int> g_found;
int g_group = 1;  // 0: what was searched for

bool room(const Setup& s) { return (int)s.props.size() < kMaxProps; }
void put(Setup& s, uint64_t model, const std::string& name) {
    s.props.push_back(objects::add(model, name, g_now.cam));
    g_ui.prop = (int)s.props.size() - 1;
    g_ui.objPage = 1;
    changed();
}
void search(const std::string& text) {
    Lock l(g_lock);
    g_search = text;
    g_found = findProps(text);
    if (!text.empty()) g_group = 0;
    else if (!g_group) g_group = 1;
}
void placeRows(Rows& r, Setup& s) {
    static const char* const tip = "Shown in the middle of the picture. Enter puts it there.";
    const bool can = room(s);
    const char* names[kPropGroupCount + 1] = {"Search Results"};
    for (int i = 0; i < kPropGroupCount; i++) names[i + 1] = kPropGroups[i].name;
    r.choice("Category", g_group, kPropGroupCount + 1, names, "The kinds of object the game has.");
    if (r.act("Search", g_search.empty() ? "..." : g_search, "Part of a name, such as barrel or neon sign. A model's full name or its 0x number works too.") == 1) ask("Search objects", g_search, &search);
    objects::Look v = objects::inView();
    if (r.act("Same as in View", v.model ? propTitle(v.name) : "Nothing", "Another one of the game's object in the middle of the picture. Its outline is white.", 0, v.model && can) == 1) return put(s, v.model, v.name);
    if (!can) r.act("The clip is full", std::to_string(kMaxProps), "", 0, false);
    auto row = [&](const std::string& name, const std::string& title) {
        if (!r.near_()) { r.skip(); return false; }  // not on the screen
        const uint64_t model = typedModel(name);
        const bool pressed = r.act(title.c_str(), "", tip, 0, can) == 1;
        if (r.lit() && can) objects::choose(model);
        if (pressed) put(s, model, name);
        return pressed;
    };
    if (!g_group) {
        const bool known = std::any_of(g_found.begin(), g_found.end(), [&](int i) { return g_search == kProps[i]; });
        if (!known && typedModel(g_search) && row(g_search, "\"" + g_search + "\"")) return;  // a name the list doesn't have
        for (int i : g_found) if (row(kProps[i], propTitle(kProps[i]))) return;
        if (g_found.empty()) r.act(g_search.empty() ? "Nothing searched for yet" : "Nothing found in the list", "", "", 0, false);
        return;
    }
    const PropGroup& g = kPropGroups[g_group - 1];
    for (int i = 0; i < g.count; i++) if (row(kProps[g.first + i], propTitle(kProps[g.first + i]))) return;
}

bool nudge(Rows& r, const char* label, float& v, float step, const char* tip) {
    char b[32];
    snprintf(b, sizeof b, "%.2f m", v);
    const char* n[3] = {b, b, b};
    int i = 1;
    if (!r.choice(label, i, 3, n, tip)) return false;
    v += (i - 1) * step;
    return true;
}
void editRows(Rows& r, Setup& s) {
    const Clip* c = g_now.clip;
    const CamPose& cam = g_now.cam;
    const int n = (int)s.props.size();
    if (!n) { r.act("No objects yet", "", "Choose one on the Place page.", 0, false); return; }
    g_ui.prop = std::clamp(g_ui.prop, 0, n - 1);
    std::vector<std::string> name;
    std::vector<const char*> p;
    for (int i = 0; i < n; i++) name.push_back(std::to_string(i + 1) + "  " + propTitle(s.props[i].name));
    for (auto& x : name) p.push_back(x.c_str());
    r.choice("Object", g_ui.prop, n, p.data(), "The one the rows below are about. You can also click one in the picture.");
    Prop& o = s.props[g_ui.prop];
    const objects::Seen now = objects::seen(o.id);
    const bool person = o.ride == Ride::Attached && !trackIsVehicle(c, o.target), held = person && o.part;
    bool did = false;
    if (*now.state) r.act("Status", now.state, "The object as the game has it.", 0, false);
    if (!held && r.act("Move Object", "", "Fly it like the camera: W A S D, Q E up and down, mouse to turn it, wheel for its size. Enter when done. In the picture you can also drag its arrows and rings.", kAccent) == 1) {
        g_ui.moving = true;
        at<uint8_t>(kMoving) = 1;
    }
    if (!held && r.act("Put on the Ground", "", "Down onto whatever is below it.") == 1) objects::toGround(o.id);
    if (!held && r.act("Bring to Camera", "", "In front of the camera.") == 1) {
        V3 a, at_; Quat f, q;
        if (propFrame(o, g_now, f, a)) {
            poseOf(o, a, f, at_, q);
            setPose(o, cam.pos + rotate(cam.q, {0, 2 + length(now.hi - now.lo) * o.scale / 2, 0}), q, a, f);
            did = true;
        }
    }
    did |= r.toggle("Visible", o.on, "Shows or hides this object.");
    static const float steps[] = {.01f, .05f, .1f, .25f, .5f, 1, 5};
    static const char* const stepNames[] = {"1 cm", "5 cm", "10 cm", "25 cm", "50 cm", "1 m", "5 m"};
    static int step = 2;
    r.choice("Step", step, 7, stepNames, "How far each press of the three rows below moves it.");
    did |= nudge(r, "X", o.pos.x, steps[step], o.ride == Ride::World ? "East and west." : "To the sides.");
    did |= nudge(r, "Y", o.pos.y, steps[step], o.ride == Ride::World ? "North and south." : "Forward and back.");
    did |= nudge(r, "Z", o.pos.z, steps[step], "Up and down.");
    did |= r.slider("Turn", o.yaw, 1, -180, 180, "%.0f\xC2\xB0", "Around the upright axis.");
    did |= r.slider("Tilt", o.pitch, 1, -90, 90, "%.0f\xC2\xB0", "Forward and back.");
    did |= r.slider("Roll", o.roll, 1, -180, 180, "%.0f\xC2\xB0", "To the sides.");
    if (!held) did |= r.slider("Size", o.scale, .05f, .05f, 20, "%.2fx", "How large it is. 1 is as the game made it.", 3);
    did |= r.slider("Opacity", o.opacity, .05f, 0, 1, "%.2f", "Lower lets the background through.");
    static const char* const rides[] = {"World", "Attached", "Camera"};
    if (int v = (int)o.ride; r.choice("Follows", v, 3, rides, "World: stays put. Attached: moves with a recorded person or vehicle. Camera: moves with the camera.")) objects::setRide(o.id, Ride(v), std::clamp(o.target, 0, std::max(0, trackCount(c) - 1)), 0);
    if (o.ride == Ride::Attached) {
        if (int v = o.target; r.who("Attached To", v, c, "Who or what the object moves with.")) objects::setRide(o.id, Ride::Attached, v, 0);
        const char* parts[9];
        for (int i = 0; i < 9; i++) parts[i] = kParts[i].name;
        if (int v = o.part; person && r.choice("Held By", v, 9, parts, "The part of the person it stays with. Moves it there; use the rows above to fit it.")) objects::setRide(o.id, Ride::Attached, o.target, v);
    }
    if (r.toggle("Only Part of the Clip", o.timed, "Lets it appear and disappear at a time.")) { did = true; if (o.timed) o.from = std::clamp(g_now.t, s.in, s.out), o.until = s.out; }
    if (o.timed) {
        float a = o.from - s.in, b = o.until - s.in;
        if (r.slider("Appears At", a, .05f, 0, s.out - s.in, "%.2f s", "Seconds from the start of the clip.")) o.from = s.in + a, o.until = std::max(o.until, o.from), did = true;
        if (r.slider("Disappears At", b, .05f, 0, s.out - s.in, "%.2f s", "Seconds from the start of the clip.")) o.until = s.in + b, o.from = std::min(o.until, o.from), did = true;
    }
    did |= r.slider("Seen From", o.sight, 10, 10, 3000, "%.0f m", "How far away it is still drawn.", 2);
    if (did) changed();
    static double sure;
    if (r.act("Duplicate Object", "", "A second one just like it, beside it.", 0, room(s)) == 1) {
        Prop d = o;
        d.id = newPropId();
        d.pos.x += std::max(.1f, (now.hi.x - now.lo.x) * o.scale);
        s.props.push_back(d);
        g_ui.prop = n;
        changed();
    } else if (r.act("Delete Object", "", "Takes this object away.", 0xFF6A6AFF) == 1) {
        s.props.erase(s.props.begin() + g_ui.prop);
        changed();
    } else if (g_setups.size() > 1 && r.act("Use in All Clips", "", "Gives every clip of the project this clip's objects.") == 1) {
        for (auto& x : g_setups) if (&x != &s) x.props = s.props;
        changed();
    } else if (n > 1 && r.act(nowSec() < sure ? "Press Again to Delete All" : "Delete All", std::to_string(n), "Takes every object out of this clip.", 0xFF6A6AFF) == 1) {
        if (nowSec() < sure) { s.props.clear(); changed(); sure = 0; }
        else sure = nowSec() + 4;
    }
}

std::filesystem::path setsDir() {
    auto d = dataDir() / L"Object Sets";
    std::error_code ec;
    std::filesystem::create_directories(d, ec);
    return d;
}
void setRows(Rows& r, Setup& s) {
    static std::vector<std::filesystem::path> files;
    static double next;
    static std::string note;
    if (nowSec() > next) {
        next = nowSec() + 2;
        files.clear();
        std::error_code ec;
        for (std::filesystem::directory_iterator i(setsDir(), ec), end; !ec && i != end; i.increment(ec)) if (i->path().extension() == L".objects") files.push_back(i->path());
        std::sort(files.begin(), files.end());
    }
    if (r.act("Save as a Set", std::to_string(s.props.size()), "Keeps this clip's objects under a name, to use them in other clips and projects.", kAccent, !s.props.empty()) == 1) {
        Setup only;
        only.clip = "set"; only.out = 1; only.props = s.props;
        ask("Name of the set", "", [text = writeSetups({only})](const std::string& name) {
            std::string f;
            for (char c : name) f += strchr("\\/:*?\"<>|", c) || (unsigned char)c < 32 ? '_' : c;
            while (!f.empty() && (f.back() == ' ' || f.back() == '.')) f.pop_back();
            if (f.empty()) return;
            std::error_code ec;
            const std::wstring base = wide(f);
            auto path = setsDir() / (base + L".objects");
            for (int n = 2; std::filesystem::exists(path, ec) && n < 1000; n++) path = setsDir() / (base + L" " + std::to_wstring(n) + L".objects");  // never over another
            std::ofstream o(path, std::ios::binary);
            o << text;
            o.close();
            Lock l(g_lock);
            note = o ? "Saved" : "Could not be saved";
            next = 0;
        });
    }
    if (!note.empty()) r.act(note.c_str(), "", "", 0, false);
    if (files.empty()) { r.act("No sets yet", "", "", 0, false); return; }
    for (auto& f : files)
        if (r.act(utf8(f.stem().wstring()).c_str(), "Add", "Adds these objects to the clip, where they were.") == 1) {
            std::ifstream in(f, std::ios::binary);
            auto set = readSetups(std::string((std::istreambuf_iterator<char>(in)), {}));
            int n = 0;
            for (auto& x : set) for (auto& p : x.props) if (room(s)) s.props.push_back(p), n++;
            note = std::to_string(n) + (n == 1 ? " object added" : " objects added");
            if (n) changed();
        }
}
}  // namespace

bool propFrame(const Prop& p, const Now& n, Quat& q, V3& at) {
    at = {}; q = {};
    if (p.ride == Ride::Camera) { at = n.cam.pos; q = n.cam.q; }
    if (p.ride != Ride::Attached) return true;
    auto s = objects::seen(p.id);
    at = s.frameAt; q = s.frame;
    return s.there;
}
void objectRows(Rows r, Setup& s) {
    static const char* const pages[] = {"Place", "Edit", "Sets"};
    r.choice("Page", g_ui.objPage, 3, pages, "Choose and place objects, set them up, or keep them for other clips.");
    if (g_ui.objPage == 0) placeRows(r, s);
    else if (g_ui.objPage == 1) editRows(r, s);
    else setRows(r, s);
}
std::string objectMenu() { return g_ui.objPage == 1 ? "objectsedit" : g_ui.objPage == 2 ? "objectsets" : "objects" + std::to_string(g_group) + (g_group ? "" : g_search); }
