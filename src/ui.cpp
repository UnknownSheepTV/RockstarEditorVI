// What the editor looks like: GTA V's Rockstar Editor in layout and feel - dark panels, the chosen row white with
// black text, the world full screen behind the clip editor, the timeline along the bottom, key hints bottom right.
// Everything is laid out on a 1080-line picture and scaled to the game's.
#include "studio.h"
#include <shellapi.h>
#include <thread>
#include "imgui.h"
#include "imgui_internal.h"

extern ImFont* g_font[4];

// ---- notifications ------------------------------------------------------------------------------------------
static std::mutex g_noteLock;
static std::vector<std::pair<double, std::string>> g_notes;
void notify(const std::string& t) {
    logf("note: %s", t.c_str());
    std::lock_guard<std::mutex> l(g_noteLock);
    g_notes.push_back({nowSec() + 5, t});
}

namespace ed {
int g_fakeKey;
static int g_fake;  // this frame's
static float K = 1, W = 1920;
constexpr float H = 1080;
static ImDrawList* D;
constexpr ImU32 kWhite = IM_COL32(255, 255, 255, 255), kBlack = IM_COL32(0, 0, 0, 255), kText = IM_COL32(235, 235, 235, 255), kDim = IM_COL32(150, 150, 150, 255),
                kPanel = IM_COL32(0, 0, 0, 205), kRow = IM_COL32(18, 18, 18, 225), kBlue = IM_COL32(93, 182, 229, 255), kBlueDark = IM_COL32(38, 82, 106, 255),
                kRed = IM_COL32(224, 50, 50, 255), kYellow = IM_COL32(240, 200, 80, 255), kGreen = IM_COL32(114, 204, 114, 255);

static ImVec2 P(float x, float y) { return {std::round(x * K), std::round(y * K)}; }
static void box(float x, float y, float w, float h, ImU32 c) { D->AddRectFilled(P(x, y), P(x + w, y + h), c); }
static void frame(float x, float y, float w, float h, ImU32 c, float t = 2) { D->AddRect(P(x, y), P(x + w, y + h), c, 0, 0, std::max(1.f, t * K)); }
static float widthOf(const std::string& s, int f = 1) { return g_font[f]->CalcTextSizeA(g_font[f]->FontSize, FLT_MAX, 0, s.c_str()).x / K; }
// align: 0 left, 1 centre, 2 right
static void text(float x, float y, const std::string& s, ImU32 c = kText, int f = 1, int align = 0, float maxW = 0) {
    std::string t = s;
    if (maxW > 0 && widthOf(t, f) > maxW) {
        while (t.size() > 1 && widthOf(t + "...", f) > maxW) { do t.pop_back(); while (!t.empty() && (t.back() & 0xC0) == 0x80); }
        t += "...";
    }
    if (align) x -= widthOf(t, f) * (align == 1 ? 0.5f : 1.f);
    D->AddText(g_font[f], g_font[f]->FontSize, P(x, y), c, t.c_str());
}
static float wrapped(float x, float y, float w, const std::string& s, ImU32 c, int f = 1) {
    D->AddText(g_font[f], g_font[f]->FontSize, P(x, y), c, s.c_str(), nullptr, w * K);
    return g_font[f]->CalcTextSizeA(g_font[f]->FontSize, FLT_MAX, w * K, s.c_str()).y / K;
}
static ImVec2 mouse() { ImVec2 m = ImGui::GetIO().MousePos; return {m.x / K, m.y / K}; }
static bool moved() { ImVec2 d = ImGui::GetIO().MouseDelta; return d.x != 0 || d.y != 0; }
static bool over(float x, float y, float w, float h) { ImVec2 m = mouse(); return m.x >= x && m.x < x + w && m.y >= y && m.y < y + h; }
static bool click() { return ImGui::IsMouseClicked(0); }
static bool key(ImGuiKey k, int vk, bool repeat = false) { return g_fake == vk || ImGui::IsKeyPressed(k, repeat); }
static std::string num(float v, const char* f) { char b[48]; snprintf(b, sizeof b, f, v); return b; }

// ---- popups ---------------------------------------------------------------------------------------------------
struct Popup {
    bool on = false, input = false;
    std::string title, text;
    char buf[128] = {};
    int sel = 0;
    bool fresh = false;
    std::function<void(std::string)> yes;
    std::function<void()> no;
    std::string yesText = "Yes", noText = "No";
};
static Popup g_pop;
static void ask(const std::string& title, const std::string& text, std::function<void()> yes, std::function<void()> no = {}, const char* y = "Yes", const char* n = "No") {
    g_pop = {};
    g_pop.on = g_pop.fresh = true;
    g_pop.title = title;
    g_pop.text = text;
    g_pop.yes = [yes](std::string) { yes(); };
    g_pop.no = no;
    g_pop.yesText = y;
    g_pop.noText = n;
}
static void askText(const std::string& title, const std::string& now, std::function<void(std::string)> done) {
    g_pop = {};
    g_pop.on = g_pop.fresh = g_pop.input = true;
    g_pop.title = title;
    snprintf(g_pop.buf, sizeof g_pop.buf, "%s", now.c_str());
    g_pop.yes = done;
    g_pop.yesText = "OK";
    g_pop.noText = "Cancel";
}
static void popup() {
    box(0, 0, W, H, IM_COL32(0, 0, 0, 170));
    float x = W / 2 - 320, y = 400, w = 640;
    box(x, y, w, 240, IM_COL32(10, 10, 10, 250));
    box(x, y, w, 4, kBlue);
    text(W / 2, y + 22, g_pop.title, kWhite, 2, 1);
    bool enter = key(ImGuiKey_Enter, VK_RETURN), esc = key(ImGuiKey_Escape, VK_ESCAPE);
    if (g_pop.input) {
        ImGui::SetNextWindowPos(P(x + 40, y + 88));
        ImGui::SetNextWindowSize(P(w - 80, 50));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10 * K, 8 * K));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(45, 45, 45, 255));
        ImGui::Begin("##in", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings);
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        if (g_pop.fresh) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth((w - 80) * K);
        ImGui::InputText("##t", g_pop.buf, sizeof g_pop.buf, ImGuiInputTextFlags_AutoSelectAll);
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
    } else {
        wrapped(x + 40, y + 78, w - 80, g_pop.text, kText);
        if (key(ImGuiKey_LeftArrow, VK_LEFT) || key(ImGuiKey_RightArrow, VK_RIGHT)) g_pop.sel ^= 1;
    }
    int hit = -1;
    for (int i = 0; i < 2; i++) {
        float bx = x + 40 + i * 290;
        bool h = over(bx, y + 168, 270, 44);
        if (h && moved()) g_pop.sel = i;
        if (h && click()) hit = i;
        bool sel = g_pop.sel == i;
        box(bx, y + 168, 270, 44, sel ? kWhite : IM_COL32(40, 40, 40, 255));
        text(bx + 135, y + 178, i ? g_pop.noText : g_pop.yesText, sel ? kBlack : kText, 1, 1);
    }
    if (!g_pop.fresh && enter) hit = g_pop.input ? 0 : g_pop.sel;
    if (!g_pop.fresh && esc) hit = 1;
    g_pop.fresh = false;
    if (hit < 0) return;
    Popup p = g_pop;
    g_pop.on = false;
    if (hit == 0) p.yes(p.buf);
    else if (p.no) p.no();
}

// ---- menus ------------------------------------------------------------------------------------------------------
struct MenuState { int sel = 0, top = 0, count = 0; };
static std::map<std::string, MenuState> g_menus;
struct Menu {
    enum Hit { None, Enter, Left, Right };
    MenuState& m;
    float x, y, w, rowH = 38;
    int i = 0, shown;
    bool active;
    std::string help;
    Menu(const std::string& id, float x, float y, float w, int rows, bool active) : m(g_menus[id]), x(x), y(y), w(w), shown(rows), active(active) {
        if (active && m.count) {
            if (key(ImGuiKey_DownArrow, VK_DOWN, true)) m.sel++;
            if (key(ImGuiKey_UpArrow, VK_UP, true)) m.sel--;
            m.sel = (m.sel + m.count) % m.count;
            if (over(x, y, w, rowH * shown)) m.top -= (int)ImGui::GetIO().MouseWheel;
            else if (m.sel < m.top || m.sel >= m.top + shown) m.top = m.sel < m.top ? m.sel : m.sel - shown + 1;
            if (key(ImGuiKey_DownArrow, VK_DOWN, true) || key(ImGuiKey_UpArrow, VK_UP, true)) m.top = std::clamp(m.top, m.sel - shown + 1, m.sel);
            m.top = std::clamp(m.top, 0, std::max(0, m.count - shown));
        }
    }
    bool selected() const { return m.sel == i - 1; }  // the row just drawn
    Hit row(const std::string& label, const std::string& value = "", bool adjust = false, const char* tip = "", ImU32 icon = 0, bool enabled = true) {
        int n = i++;
        if (n < m.top || n >= m.top + shown) return None;
        float ry = y + (n - m.top) * rowH;
        bool hov = active && over(x, ry, w, rowH - 2);
        if (hov && moved()) m.sel = n;
        bool sel = active && m.sel == n;
        if (m.sel == n) help = tip;
        box(x, ry, w, rowH - 2, sel ? kWhite : m.sel == n ? IM_COL32(70, 70, 70, 230) : kRow);
        ImU32 c = !enabled ? kDim : sel ? kBlack : kText;
        float right = x + w - 14;
        if (icon) { box(right - 18, ry + 9, 18, 18, icon); right -= 30; }
        if (!value.empty()) {
            std::string v = adjust && sel ? "< " + value + " >" : value;
            text(right, ry + 5, v, c, 1, 2, w * 0.62f);
        }
        text(x + 14, ry + 5, label, c, 1, 0, value.empty() ? right - x - 20 : right - x - 34 - std::min(w * 0.62f, widthOf(value) + 24));
        if (!sel || !enabled) return None;
        if (adjust) {
            if (key(ImGuiKey_LeftArrow, VK_LEFT, true)) return Left;
            if (key(ImGuiKey_RightArrow, VK_RIGHT, true)) return Right;
            if (hov && click()) return mouse().x > x + w * 0.75f ? Right : Left;
        }
        if (key(ImGuiKey_Enter, VK_RETURN) || (hov && click() && !adjust)) return adjust ? Right : Enter;
        return None;
    }
    // a number; returns true when changed
    bool number(const char* label, float& v, float step, float lo, float hi, const char* fmt, const char* tip = "") {
        Hit h = row(label, num(v, fmt), true, tip);
        if (ImGui::GetIO().KeyShift) step *= 5;
        float n = std::clamp(v + (h == Left ? -step : h == Right ? step : 0), lo, hi);
        bool c = n != v;
        v = n;
        return c;
    }
    bool number(const char* label, int& v, int step, int lo, int hi, const char* unit, const char* tip = "") {
        float f = (float)v;
        bool c = number(label, f, (float)step, (float)lo, (float)hi, (std::string("%.0f") + unit).c_str(), tip);
        v = (int)std::lround(f);
        return c;
    }
    bool choice(const char* label, int& v, int n, const char* const* names, const char* tip = "") {
        Hit h = row(label, names[std::clamp(v, 0, n - 1)], true, tip);
        if (h == Left) v = (v + n - 1) % n;
        else if (h == Right) v = (v + 1) % n;
        return h != None;
    }
    bool toggle(const char* label, bool& v, const char* tip = "") {
        if (row(label, v ? "On" : "Off", true, tip) == None) return false;
        v = !v;
        return true;
    }
    float end() {  // returns the y below
        m.count = i;
        m.sel = std::clamp(m.sel, 0, std::max(0, i - 1));
        float yy = y + std::min(i, shown) * rowH;
        if (i > shown) {
            box(x, yy, w, 26, kPanel);
            text(x + 14, yy + 2, std::to_string(m.sel + 1) + " / " + std::to_string(i), kDim, 0);
            text(x + w - 14, yy + 2, "\xE2\x86\x91 \xE2\x86\x93", kDim, 0, 2);
            yy += 28;
        }
        return yy;
    }
};

struct Hint { const char *key, *what; };
static void hints(std::initializer_list<Hint> list) {
    float w = 10;
    for (auto& h : list) w += widthOf(h.what, 0) + widthOf(h.key, 0) + 42;
    float x = W - 40 - w;
    box(x, H - 46, w, 32, kPanel);
    x += 14;
    for (auto& h : list) {
        text(x, H - 42, h.what, kText, 0);
        x += widthOf(h.what, 0) + 8;
        float kw = widthOf(h.key, 0) + 12;
        D->AddRectFilled(P(x, H - 41), P(x + kw, H - 19), kWhite, 3 * K);
        text(x + 6, H - 42, h.key, kBlack, 0);
        x += kw + 22;
    }
}
static std::string keyName(int vk) {
    if (vk >= VK_F1 && vk <= VK_F24) return "F" + std::to_string(vk - VK_F1 + 1);
    char b[32] = {};
    GetKeyNameTextA(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) << 16, b, 32);
    return b[0] ? b : "?";
}

// the wallpaper of the menu screens: dark, with faint transport symbols
static void backdrop() {
    D->AddRectFilledMultiColor(P(0, 0), P(W, H), IM_COL32(38, 38, 38, 255), IM_COL32(38, 38, 38, 255), IM_COL32(14, 14, 14, 255), IM_COL32(14, 14, 14, 255));
    ImU32 c = IM_COL32(255, 255, 255, 9);
    for (int r = 0; r < 5; r++)
        for (int i = 0; i < 10; i++) {
            float x = 70 + i * 215.f + (r & 1) * 105, y = 70 + r * 225.f, s = 34;
            float t = 3 * K;
            switch ((i * 3 + r * 2) % 5) {
            case 0: D->AddTriangle(P(x, y), P(x + s, y + s * .6f), P(x, y + s * 1.2f), c, t); break;
            case 1: D->AddRect(P(x, y), P(x + s, y + s), c, 0, 0, t); break;
            case 2: D->AddTriangle(P(x, y), P(x + s * .6f, y + s * .5f), P(x, y + s), c, t); D->AddTriangle(P(x + s * .65f, y), P(x + s * 1.25f, y + s * .5f), P(x + s * .65f, y + s), c, t); break;
            case 3: D->AddRect(P(x, y), P(x + s * .3f, y + s), c, 0, 0, t); D->AddRect(P(x + s * .55f, y), P(x + s * .85f, y + s), c, 0, 0, t); break;
            default: D->AddCircle(P(x + s / 2, y + s / 2), s * .5f * K, c, 24, t);
            }
        }
}
static float left() { return W / 2 - 700; }  // the 1400 wide middle
static void header(const std::string& right) {
    text(left(), 96, "Rockstar Editor", kWhite, 3);
    if (!right.empty()) text(left() + 1400, 110, right, kText, 2, 2, 700);
    box(left(), 156, 1400, 3, kWhite);
}
static void logo(float x, float y, float w) {  // in the clip editor, over the world
    box(x, y, w, 62, IM_COL32(0, 0, 0, 235));
    D->AddRectFilled(P(x + 12, y + 10), P(x + 54, y + 52), kYellow, 7 * K);
    text(x + 33, y + 14, "VI", kBlack, 2, 1);
    text(x + 68, y + 4, "EDITOR", kWhite, 3);
}
static void about(const std::string& help, float x, float y, float w) {
    if (help.empty()) return;
    float h = g_font[0]->CalcTextSizeA(g_font[0]->FontSize, FLT_MAX, (w - 28) * K, help.c_str()).y / K + 16;
    box(x, y + 4, w, h, kPanel);
    box(x, y + 4, w, 2, IM_COL32(255, 255, 255, 90));
    wrapped(x + 14, y + 12, w - 28, help, kText, 0);
}

static void thumb(const std::string& id, float x, float y, float w) {
    float h = w * 9 / 16;
    uint64_t t = 0;
    for (auto& c : s.clips) if (c.id == id && !c.thumb.empty()) t = render::texture(id, c.thumb, kThumbW, kThumbH);
    if (t) D->AddImage((ImTextureID)t, P(x, y), P(x + w, y + h));
    else { box(x, y, w, h, IM_COL32(30, 30, 30, 255)); text(x + w / 2, y + h / 2 - 12, "No picture", kDim, 0, 1); }
}
static const ClipInfo* info(const std::string& id) { for (auto& c : s.clips) if (c.id == id) return &c; return nullptr; }
static void clipCard(const ClipInfo& c, float x, float y, float w) {
    thumb(c.id, x, y, w);
    float yy = y + w * 9 / 16;
    char made[48];
    snprintf(made, sizeof made, "%02d/%02d/%04d %02d:%02d", c.made.wDay, c.made.wMonth, c.made.wYear, c.made.wHour, c.made.wMinute);
    std::pair<const char*, std::string> r[] = {{"Name", c.name}, {"Created", made}, {"Size", num(c.fileSize / 1048576.f, "%.1f MB")}, {"Length", fmtTime(c.duration)},
                                               {"People / vehicles", std::to_string(c.peds) + " / " + std::to_string(c.vehicles)}, {"Sound", c.audio ? "Yes" : "No"}};
    for (auto& i : r) {
        box(x, yy, w, 32, kPanel);
        text(x + 12, yy + 4, i.first, kDim, 0);
        text(x + w - 12, yy + 4, i.second, kText, 0, 2, w - 160);
        yy += 33;
    }
}
static void refresh() {
    if (s.clipsStale) { s.clipsStale = false; s.clips = listClips(); }
    if (s.projectsStale) { s.projectsStale = false; s.projects = listProjects(); }
}

// ---- actions ----------------------------------------------------------------------------------------------------
static void go(Screen n) {
    s.screen = n;
    s.playing = s.flying = false;
    s.marker = -1;
    s.scrub = 1;
}
static void saveNow() {
    if (saveProject(s.project)) { s.dirty = false; s.projectsStale = true; notify("Project saved"); }
    else notify("The project could not be saved");
}
static void addClip(const ClipInfo& c, int at) {
    Entry e;
    e.clip = c.id;
    e.name = c.name;
    e.out = c.duration;
    at = std::clamp(at, 0, (int)s.project.entries.size());
    s.project.entries.insert(s.project.entries.begin() + at, e);
    s.entry = at;
    s.dirty = true;
}
static void newProject() {
    s.project = {};
    s.project.name = "Project " + std::to_string(s.projects.size() + 1);
    s.entry = 0;
    s.dirty = false;
    go(kProject);
}
static void leaveProject(std::function<void()> then) {
    if (!s.dirty) { then(); return; }
    ask("Unsaved changes", "Save \"" + s.project.name + "\" before you leave it?", [then] { saveNow(); then(); }, then, "Save", "Don't save");
}
static void editEntry(int i) {
    if (i < 0 || i >= (int)s.project.entries.size()) return;
    s.entry = i;
    go(kEdit);
    s.t = s.project.entries[i].in;
}

// ---- menu screens -------------------------------------------------------------------------------------------------
static void mainMenu() {
    backdrop();
    header("");
    bool act = !g_pop.on;
    Menu m("main", left(), 176, 460, 12, act);
    if (m.row("Create New Project", "", false, "Start a new project and add recorded clips to it.") == Menu::Enter) newProject();
    if (m.row("Load Project", std::to_string(s.projects.size()), false, "Open a project you saved.") == Menu::Enter) go(kProjects);
    if (m.row("Clip Management", std::to_string(s.clips.size()), false, "Look through, rename and delete recorded clips.") == Menu::Enter) go(kClips);
    if (m.row("Video Gallery", "", false, "The videos you exported.") == Menu::Enter) go(kVideos);
    if (m.row("Settings", "", false, "Recording and camera settings.") == Menu::Enter) go(kSettings);
    if (m.row("Exit Rockstar Editor", "", false, "Back to the game.") == Menu::Enter || (act && key(ImGuiKey_Escape, VK_ESCAPE))) s.wantClose = true;
    about(m.help, left(), m.end(), 460);
    float x = left() + 490;
    box(x, 176, 910, 40, kPanel);
    text(x + 14, 182, s.clips.empty() ? "No clips yet" : "Latest clips", kWhite, 1);
    if (s.clips.empty())
        wrapped(x + 14, 232, 860, "Record your gameplay first: press " + keyName(g_cfg.keyRecord) + " in the game to start recording and again to stop and save the clip. " + keyName(g_cfg.keyCancel) +
                                      " throws the recording away. Then come back here with " + keyName(g_cfg.keyEditor) + ".", kText);
    for (int i = 0; i < std::min<int>(6, (int)s.clips.size()); i++) {
        float cx = x + (i % 3) * 305.f, cy = 226 + (i / 3) * 230.f;
        bool h = act && over(cx, cy, 300, 212);
        thumb(s.clips[i].id, cx, cy, 300);
        box(cx, cy + 169, 300, 42, h ? kWhite : kPanel);
        text(cx + 10, cy + 176, s.clips[i].name, h ? kBlack : kText, 0, 0, 200);
        text(cx + 290, cy + 176, fmtTime(s.clips[i].duration), h ? kBlack : kDim, 0, 2);
        if (h && click()) { ClipInfo c = s.clips[i]; newProject(); addClip(c, 0); }
    }
    hints({{"Enter", "Select"}, {"Esc", "Exit"}});
}

static void clipsScreen() {
    backdrop();
    header("Clip Management");
    bool act = !g_pop.on;
    const ClipInfo* c = nullptr;
    Menu m("clips", left(), 176, 860, 18, act);
    bool enter = false;
    for (auto& i : s.clips) { enter |= m.row(i.name, fmtTime(i.duration)) == Menu::Enter; if (m.selected()) c = &i; }
    m.end();
    if (!c) text(left(), 182, "No clips recorded yet", kText);
    else {
        clipCard(*c, left() + 890, 176, 510);
        ClipInfo k = *c;
        if (act && enter) ask(k.name, "Make a new project with this clip?", [k] { newProject(); addClip(k, 0); });
        if (act && key(ImGuiKey_R, 'R'))
            askText("Rename clip", k.name, [k](std::string n) {
                if (n.empty()) return;
                std::thread([k, n] { bool ok = renameClip(k.id, n); Lock l(g_lock); s.clipsStale = true; if (!ok) notify("The clip could not be renamed"); }).detach();
            });
        if (act && key(ImGuiKey_Delete, VK_DELETE))
            ask("Delete clip", "Delete \"" + k.name + "\" for good? Projects that use it will lose it.", [k] { deleteClip(k.id); s.clipsStale = true; }, {}, "Delete", "Keep");
    }
    if (act && key(ImGuiKey_Escape, VK_ESCAPE)) go(kMain);
    hints({{"Enter", "New project"}, {"R", "Rename"}, {"Del", "Delete"}, {"Esc", "Back"}});
}

static void projectsScreen() {
    backdrop();
    header("Load Project");
    bool act = !g_pop.on;
    const ProjectInfo* p = nullptr;
    Menu m("projects", left(), 176, 860, 18, act);
    bool enter = false;
    for (auto& i : s.projects) { enter |= m.row(i.name, fmtTime(i.length)) == Menu::Enter; if (m.selected()) p = &i; }
    m.end();
    if (!p) text(left(), 182, "No projects saved yet", kText);
    else {
        thumb(p->firstClip, left() + 890, 176, 510);
        box(left() + 890, 463, 510, 32, kPanel);
        text(left() + 902, 467, std::to_string(p->clips) + (p->clips == 1 ? " clip" : " clips"), kText, 0);
        std::string f = p->file, n = p->name;
        if (act && enter) { if (loadProject(f, s.project)) { s.entry = 0; s.dirty = false; go(kProject); } else notify("The project could not be read"); }
        else if (act && key(ImGuiKey_Delete, VK_DELETE)) ask("Delete project", "Delete \"" + n + "\"? The clips stay.", [f] { deleteProject(f); s.projectsStale = true; }, {}, "Delete", "Keep");
    }
    if (act && key(ImGuiKey_Escape, VK_ESCAPE)) go(kMain);
    hints({{"Enter", "Load"}, {"Del", "Delete"}, {"Esc", "Back"}});
}

static bool g_adding;
static void projectScreen() {
    backdrop();
    header((s.dirty ? "* " : "") + s.project.name);
    bool act = !g_pop.on;
    auto& es = s.project.entries;
    s.entry = std::clamp(s.entry, 0, std::max(0, (int)es.size() - 1));
    bool has = !es.empty();
    Menu m("project", left(), 176, 420, 16, act && !g_adding);
    if (m.row("Add Clip", "", false, "Put a recorded clip after the chosen one.", kBlue) == Menu::Enter) { if (s.clips.empty()) notify("No clips recorded yet"); else g_adding = true; }
    else if (has) {
        if (m.row("Edit Clip", "", false, "Cameras, speed, start and end of the chosen clip.", kYellow) == Menu::Enter) editEntry(s.entry);
        if (m.row("Move Clip", std::to_string(s.entry + 1) + " / " + std::to_string(es.size()), true, "Earlier or later in the video.") != Menu::None) {
            int to = s.entry + (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || g_fake == VK_LEFT || (click() && mouse().x < left() + 315) ? -1 : 1);
            if (to >= 0 && to < (int)es.size()) { std::swap(es[s.entry], es[to]); s.entry = to; s.dirty = true; }
        }
        if (m.row("Duplicate Clip", "", false, "A second copy, cameras included.") == Menu::Enter) { Entry e = es[s.entry]; es.insert(es.begin() + s.entry + 1, e); s.entry++; s.dirty = true; }
        if (m.row("Remove Clip", "", false, "Out of this project. The recording stays.", kRed) == Menu::Enter) { es.erase(es.begin() + s.entry); s.dirty = true; }
        if (m.row("Full Screen Preview", "", false, "Watch the whole video.") == Menu::Enter) { go(kPreview); s.t = 0; s.playing = true; }
    }
    if (m.row("Save Project", "", false, "", s.dirty ? kRed : kGreen) == Menu::Enter) saveNow();
    if (m.row("Rename Project", "", false, "") == Menu::Enter) askText("Project name", s.project.name, [](std::string n) { if (!n.empty()) { s.project.name = n; s.dirty = true; } });
    if (!es.empty() && m.row("Export", "", false, "Render the project to a video file.") == Menu::Enter) { exporter::cfg.name.clear(); go(kExport); }
    if (m.row("Exit", "", false, "") == Menu::Enter || (act && !g_adding && key(ImGuiKey_Escape, VK_ESCAPE))) leaveProject([] { go(kMain); dropCache(); });
    about(m.help, left(), m.end(), 420);

    if (g_adding) {
        const ClipInfo* c = nullptr;
        Menu l("addclip", left() + 430, 176, 560, 15, act);
        bool enter = false;
        for (auto& i : s.clips) { enter |= l.row(i.name, fmtTime(i.duration)) == Menu::Enter; if (l.selected()) c = &i; }
        l.end();
        if (c) clipCard(*c, left() + 1000, 176, 400);
        static bool first = true;  // the press that opened the list does not also choose
        if (enter && c && !first) { addClip(*c, es.empty() ? 0 : s.entry + 1); g_adding = false; }
        first = !g_adding;
        if (act && key(ImGuiKey_Escape, VK_ESCAPE)) { g_adding = false; first = true; }
        hints({{"Enter", "Add"}, {"Esc", "Back"}});
    } else if (has) {
        if (auto* c = info(es[s.entry].clip)) clipCard(*c, left() + 900, 176, 500);
        else text(left() + 900, 182, "This clip's recording is missing", kRed);
        hints({{"Enter", "Select"}, {"Esc", "Back"}});
    } else {
        wrapped(left() + 450, 182, 900, "The project is empty. Add a clip to begin.", kText);
        hints({{"Enter", "Select"}, {"Esc", "Back"}});
    }

    // the storyboard along the bottom
    float y = 830, x = left();
    box(x, y - 34, 1400, 30, kPanel);
    text(x + 12, y - 32, "Project length", kDim, 0);
    text(x + 1388, y - 32, fmtTime(s.project.length()), kText, 0, 2);
    int first = std::max(0, s.entry - 5);
    for (int i = first; i < (int)es.size() && i < first + 6; i++) {
        float cx = x + (i - first) * 234.f;
        thumb(es[i].clip, cx, y, 230);
        box(cx, y + 129, 230, 28, i == s.entry ? kWhite : kPanel);
        text(cx + 8, y + 131, es[i].name, i == s.entry ? kBlack : kText, 0, 0, 140);
        text(cx + 222, y + 131, fmtTime(es[i].length()), i == s.entry ? kBlack : kDim, 0, 2);
        if (i == s.entry) frame(cx, y, 230, 157, kWhite, 3);
        if (act && !g_adding && over(cx, y, 230, 157) && click()) { if (i == s.entry && ImGui::IsMouseDoubleClicked(0)) editEntry(i); else s.entry = i; }
    }
}

// ---- the clip editor ------------------------------------------------------------------------------------------------
static std::atomic<bool> g_looking{false};
static std::string trackName(const Clip& c, int i) {
    if (i < 0 || i >= (int)c.tracks.size()) return "None";
    if (c.tracks[i].player) return "Player";
    int n = 0;
    for (int k = 0; k <= i; k++) n += c.tracks[k].type == c.tracks[i].type && !c.tracks[k].player;
    return (c.tracks[i].type ? "Vehicle " : "Person ") + std::to_string(n);
}
// the look of the car you came with onto the same model in the clip (clips recorded before looks were saved have none)
static void copyLook(const std::shared_ptr<Clip>& c) {
    const scene::Mine& m = scene::myCar();
    if (!m.model) { notify("Get in (or stand next to) your car, then open the editor"); return; }
    int best = -1;
    float bestD = 1e9f;
    const Track* me = nullptr;
    for (auto& t : c->tracks) if (t.player) me = &t;
    for (int i = 0; i < (int)c->tracks.size(); i++) {
        const Track& t = c->tracks[i];
        if (t.type != 1 || t.model != m.model) continue;
        float d = 1e8f;  // the one that was nearest to you
        for (float at = t.first(); me && at <= t.last(); at += 0.5f) { V3 a, b; Quat q; if (t.at(at, a, q) && me->at(at, b, q)) d = std::min(d, length(a - b)); }
        if (d < bestD) { bestD = d; best = i; }
    }
    if (best < 0) { notify("No car of your car's model is in this clip"); return; }
    if (g_looking) { notify("Still saving the last one"); return; }
    c->tracks[best].look = m.look;
    g_looking = true;
    scene::restage();
    std::thread([c] { bool ok = saveClip(*c); g_looking = false; Lock l(g_lock); notify(ok ? "Your car's look is in the clip now" : "The clip could not be saved"); }).detach();
}
void testUseLook() { auto c = clip(s.project.entries[s.entry].clip); if (c) copyLook(c); }
static void stepTrack(const Clip& c, int& v, int d) {  // only those that are there now
    for (int n = 0; n <= (int)c.tracks.size(); n++) {
        v += d;
        if (v >= (int)c.tracks.size()) v = -1;
        if (v < -1) v = (int)c.tracks.size() - 1;
        V3 p;
        Quat q;
        if (v == -1 || c.tracks[v].player || c.tracks[v].at(s.t, p, q)) return;
    }
}
static void toMarker(Marker& m, const Clip& c, const CamPose& w) {  // a world camera into a marker
    V3 p;
    Quat y;
    if (trackTarget(c, m.attach, m.t, p, y)) { m.pos = rotate(conj(y), w.pos - p); m.rot = eulerFromQuat(mul(conj(y), w.rot)); }
    else { m.pos = w.pos; m.rot = eulerFromQuat(w.rot); }
    m.fov = w.fov;
    m.free = true;
}
static void seek(float t) { s.t = t; s.flying = false; }
static void selectMarker(Entry& e, int i) {
    s.marker = i;
    if (i >= 0 && i < (int)e.marks.size()) { s.playing = false; seek(e.marks[i].t); }
}
static void addMarker(Entry& e, const Clip& c) {
    for (int i = 0; i < (int)e.marks.size(); i++)
        if (std::abs(e.marks[i].t - s.t) < 0.02f) {
            if (s.flying) { toMarker(e.marks[i], c, s.fly); s.flying = false; s.dirty = true; }
            s.marker = i;
            return;
        }
    Marker m;
    int at = 0;
    for (; at < (int)e.marks.size() && e.marks[at].t < s.t; at++) {}
    if (at > 0) { m = e.marks[at - 1]; m.shake = kNoShake; m.attach = m.lookAt = -1; }  // goes on as the one before
    m.t = s.t;
    if (s.flying || m.free) toMarker(m, c, s.flying ? s.fly : s.cam);
    else m.fov = s.cam.fov;
    e.marks.insert(e.marks.begin() + at, m);
    s.marker = at;
    s.flying = false;
    s.playing = false;
    s.dirty = true;
}
static bool g_moving;  // the free camera without a button held
static void fly(float dt, Entry& e, const Clip& c) {
    static bool held;
    bool rmb = ImGui::IsMouseDown(1);
    if (g_pop.on) g_moving = false;
    else if (key(ImGuiKey_F, 'F')) g_moving = !g_moving;
    else if (g_moving && (key(ImGuiKey_Enter, VK_RETURN) || key(ImGuiKey_Escape, VK_ESCAPE) || click())) g_moving = false;
    bool on = (rmb || g_moving) && !g_pop.on;
    float dx, dy;
    input::mouseLook(on, dx, dy);
    ImGui::GetIO().MouseDrawCursor = !on;
    bool ended = held && !on;
    held = on;
    if (on) {
        if (!s.flying) { s.fly = s.cam; s.flying = true; s.playing = false; }
        static float roll;
        V3 r = eulerFromQuat(s.fly.rot);
        roll = r.y;
        float k = 0.0022f * g_cfg.camSens * s.fly.fov / 50;
        r.z -= dx * k;
        r.x = std::clamp(r.x - dy * k, -1.55f, 1.55f);
        if (input::down('Z')) roll -= dt * 0.6f;
        if (input::down('C')) roll += dt * 0.6f;
        if (input::down('X')) roll = 0;
        r.y = roll;
        s.fly.rot = quatFromEuler(r);
        V3 right, fwd, up;
        basisFromQuat(s.fly.rot, right, fwd, up);
        V3 v;
        if (input::down('W')) v = v + fwd;
        if (input::down('S')) v = v - fwd;
        if (input::down('D')) v = v + right;
        if (input::down('A')) v = v - right;
        if (input::down('E')) v.z += 1;
        if (input::down('Q')) v.z -= 1;
        float sp = g_cfg.camSpeed * (input::down(VK_SHIFT) ? 5.f : 1.f) * (input::down(VK_MENU) ? 0.15f : 1.f);
        if (length(v) > 0.01f) s.fly.pos = s.fly.pos + normalize(v) * (sp * dt);
        if (float wh = ImGui::GetIO().MouseWheel) s.fly.fov = std::clamp(s.fly.fov - wh * 2.5f, 2.f, 120.f);
    }
    // letting go puts the camera into the chosen marker
    if (ended && s.flying && s.marker >= 0 && s.marker < (int)e.marks.size() && std::abs(e.marks[s.marker].t - s.t) < 0.02f) {
        toMarker(e.marks[s.marker], c, s.fly);
        e.marks[s.marker].lookAt = -1;
        s.flying = false;
        s.dirty = true;
    }
}

static void timeline(Entry& e, const Clip& c, bool act) {
    float x = 48, w = W - 96, y = H - 96;
    auto X = [&](float t) { return x + w * t / std::max(0.01f, c.duration); };
    box(x, y, w, 14, IM_COL32(0, 0, 0, 200));
    box(X(e.in), y + 2, X(e.out) - X(e.in), 10, kBlueDark);
    if (s.t > e.in) box(X(e.in), y + 2, X(std::min(s.t, e.out)) - X(e.in), 10, kBlue);
    for (int b = 0; b < 2; b++) box(X(b ? e.out : e.in) - 2, y - 5, 4, 24, kWhite);
    static int drag = -1;       // a marker being moved
    static bool scrubbing;
    static float grab;
    if (!ImGui::IsMouseDown(0)) { drag = -1; scrubbing = false; }
    bool hit = false;
    for (int i = 0; i < (int)e.marks.size(); i++) {
        Marker& m = e.marks[i];
        float mx = X(m.t), my = y - 12;
        bool sel = i == s.marker, hov = act && over(mx - 9, my - 12, 18, 36);
        ImU32 col = m.free ? kYellow : kWhite;
        D->AddQuadFilled(P(mx, my - 9), P(mx + 9, my), P(mx, my + 9), P(mx - 9, my), sel || hov ? kBlue : col);
        D->AddQuad(P(mx, my - 9), P(mx + 9, my), P(mx, my + 9), P(mx - 9, my), kBlack, 1.5f * K);
        box(mx - 1, my + 9, 2, 17, col);
        if (hov && click()) { selectMarker(e, i); drag = i; grab = mouse().x; hit = true; }
    }
    float mt = std::clamp((mouse().x - x) / w, 0.f, 1.f) * c.duration;
    if (drag >= 0 && drag < (int)e.marks.size() && (std::abs(mouse().x - grab) > 3 || e.marks[drag].t != s.t)) {
        float lo = drag > 0 ? e.marks[drag - 1].t + 0.034f : 0, hi = drag + 1 < (int)e.marks.size() ? e.marks[drag + 1].t - 0.034f : c.duration;
        if (lo < hi) { e.marks[drag].t = std::clamp(mt, lo, hi); seek(e.marks[drag].t); s.dirty = true; }
    }
    if (act && !hit && click() && over(x - 6, y - 4, w + 12, 24)) { scrubbing = true; s.marker = -1; }
    if (scrubbing) { s.playing = false; seek(mt); }
    float px = X(s.t);
    box(px - 1.5f, y - 8, 3, 30, kWhite);
    D->AddTriangleFilled(P(px - 8, y + 30), P(px + 8, y + 30), P(px, y + 20), kWhite);
}

static bool g_hideUi;
static void editScreen() {
    auto& es = s.project.entries;
    if (s.entry < 0 || s.entry >= (int)es.size()) { go(kProject); return; }
    Entry& e = es[s.entry];
    bool failed = false;
    auto cp = clip(e.clip, &failed);
    if (!cp) {
        box(0, 0, W, H, kBlack);
        text(W / 2, 500, failed ? "This clip's recording is missing or damaged" : "Loading clip...", kText, 2, 1);
        if (key(ImGuiKey_Escape, VK_ESCAPE)) go(kProject);
        return;
    }
    const Clip& c = *cp;
    bool act = !g_pop.on && !ImGui::IsMouseDown(1) && !g_moving;
    fly(ImGui::GetIO().DeltaTime, e, c);
    if (s.marker >= (int)e.marks.size()) s.marker = -1;

    // keys
    if (act) {
        ImGuiIO& io = ImGui::GetIO();
        if (key(ImGuiKey_Space, VK_SPACE)) { s.playing = !s.playing; s.flying = false; if (s.playing) { s.marker = -1; if (s.t >= e.out - 0.02f) s.t = e.in; } }
        if (key(ImGuiKey_M, 'M')) addMarker(e, c);
        if (key(ImGuiKey_H, 'H')) g_hideUi = !g_hideUi;
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false)) saveNow();
        float step = io.KeyShift ? 0.5f : 1 / 30.f;
        if (key(ImGuiKey_Comma, VK_OEM_COMMA, true)) { s.marker = -1; s.playing = false; seek(s.t - step); }
        if (key(ImGuiKey_Period, VK_OEM_PERIOD, true)) { s.marker = -1; s.playing = false; seek(s.t + step); }
        if (io.MouseWheel != 0 && !over(48, 48, 460, 800)) { s.marker = -1; s.playing = false; seek(s.t + io.MouseWheel * (io.KeyShift ? 1.f : 0.1f)); }
        if (key(ImGuiKey_Home, VK_HOME)) { s.marker = -1; seek(e.in); }
        if (key(ImGuiKey_End, VK_END)) { s.marker = -1; seek(e.out); }
        if (key(ImGuiKey_PageDown, VK_NEXT)) for (int i = 0; i < (int)e.marks.size(); i++) if (e.marks[i].t > s.t + 0.005f) { selectMarker(e, i); break; }
        if (key(ImGuiKey_PageUp, VK_PRIOR)) for (int i = (int)e.marks.size(); i-- > 0;) if (e.marks[i].t < s.t - 0.005f) { selectMarker(e, i); break; }
        if (s.marker >= 0 && key(ImGuiKey_Delete, VK_DELETE)) { e.marks.erase(e.marks.begin() + s.marker); s.marker = -1; s.dirty = true; }
    }
    float fade = e.fadeAt(e.videoTime(s.t));
    if (fade < 1 && !s.flying && s.t >= e.in && s.t <= e.out) box(0, 0, W, H, IM_COL32(0, 0, 0, int(255 * (1 - fade))));
    bool esc = act && key(ImGuiKey_Escape, VK_ESCAPE);
    if (g_moving) {
        box(W / 2 - 300, 48, 600, 40, kPanel);
        text(W / 2, 52, "Moving the camera", kYellow, 1, 1);
        hints({{"W A S D", "Move"}, {"Q E", "Down, up"}, {"Mouse", "Look"}, {"Wheel", "Zoom"}, {"Z C X", "Roll"}, {"Shift Alt", "Fast, slow"}, {"Enter", "Done"}});
        return;
    }
    if (g_hideUi) { if (esc) g_hideUi = false; return; }

    // top right: where we are
    std::string pos = fmtTime(std::max(0.f, s.t - e.in)) + " / " + fmtTime(e.out - e.in);
    float tw = std::max(230.f, widthOf(pos, 2) + 28);
    box(W - 48 - tw, 48, tw, 40, kPanel);
    text(W - 62, 52, pos, kWhite, 2, 2);
    std::string st = scene::status();
    if (st.empty()) st = s.flying ? "Press M to keep this camera" : s.playing ? "Playing" : "";
    if (!st.empty()) { float sw = widthOf(st, 0) + 24; box(W - 48 - sw, 92, sw, 26, kPanel); text(W - 60, 93, st, kYellow, 0, 2); }

    float mx = 48, mw = 440;
    logo(mx, 48, mw);
    if (s.marker >= 0) {
        Marker& m = e.marks[s.marker];
        box(mx, 112, mw, 34, kPanel);
        text(mx + 14, 115, "Marker " + std::to_string(s.marker + 1) + " / " + std::to_string(e.marks.size()), kWhite);
        text(mx + mw - 14, 115, fmtTime(m.t - e.in), kDim, 1, 2);
        Menu n("marker", mx, 148, mw, 17, act);
        bool ch = false;
        static const char* const cams[2] = {"Game Camera", "Free Camera"};
        int cam = m.free;
        if (n.choice("Camera", cam, 2, cams, "Game Camera is the camera as you played. Free Camera is yours to place with Move Camera.")) {
            if (cam) toMarker(m, c, s.cam); else m.free = false;
            ch = true;
        }
        if (m.free && n.row("Move Camera", "", false, "Fly freely: W A S D, Q E and the mouse. Enter when it is right.", kBlue) == Menu::Enter) { g_moving = true; s.playing = false; }
        if (n.choice("Blend", m.blend, kBlends, kBlendNames, "How the camera goes on to the next marker. None: a cut. Linear: straight at an even speed. Smooth: a curve through the markers. Ease: slow start and stop.")) ch = true;
        float sp = m.speed * 100;
        if (n.number("Speed", sp, 5, 5, 400, "%.0f%%", "Speed of the recording from this marker on: slow or fast motion.")) { m.speed = sp / 100; ch = true; }
        if (m.free) {
            ch |= n.number("Field of View", m.fov, 1, 2, 120, "%.0f\xC2\xB0", "Smaller is more zoom.");
            float roll = m.rot.y * 180 / kPi;
            if (n.number("Roll", roll, 1, -180, 180, "%.0f\xC2\xB0", "Tilt of the picture.")) { m.rot.y = roll * kPi / 180; ch = true; }
            Menu::Hit h = n.row("Look At", trackName(c, m.lookAt), true, "The camera keeps turned to this person or vehicle.");
            if (h) { stepTrack(c, m.lookAt, h == Menu::Left ? -1 : 1); ch = true; }
            h = n.row("Attach To", trackName(c, m.attach), true, "The camera moves along with this person or vehicle.");
            if (h) { CamPose w = s.cam; stepTrack(c, m.attach, h == Menu::Left ? -1 : 1); toMarker(m, c, w); ch = true; }
            ch |= n.choice("Camera Shake", m.shake, kShakes, kShakeNames, "");
            if (m.shake) { float a = m.shakeAmount * 100; if (n.number("Shake Intensity", a, 5, 5, 300, "%.0f%%")) { m.shakeAmount = a / 100; ch = true; } }
            if (m.focus > 0) ch |= n.number("Focus Distance", m.focus, 0.25f, 0, 200, "%.2f m", "Depth of field. 0 leaves the focus to the game.");
            else if (n.row("Focus Distance", "Auto", true, "Depth of field. Auto leaves the focus to the game.") == Menu::Right) { m.focus = 2; ch = true; }
        }
        if (ch) { s.dirty = true; s.flying = false; }
        bool del = n.row("Delete Marker", "", false, "", kRed) == Menu::Enter, back = n.row("Done", "", false, "") == Menu::Enter;
        about(n.help, mx, n.end(), mw);
        if (del) { e.marks.erase(e.marks.begin() + s.marker); s.marker = -1; s.dirty = true; }
        else if (back || esc) s.marker = -1;
        hints({{"RMB / F", "Move camera"}, {"Space", "Play"}, {"PgUp PgDn", "Markers"}, {"Del", "Delete"}, {"Esc", "Done"}});
    } else {
        box(mx, 112, mw, 34, kPanel);
        text(mx + 14, 115, e.name, kWhite, 1, 0, mw - 28);
        Menu n("clip", mx, 148, mw, 17, act);
        bool ch = false;
        if (n.row("Add Marker", "", false, "A keyframe at the playhead, with the camera as you see it now.", kYellow) == Menu::Enter) addMarker(e, c);
        if (n.row("Move Camera", "", false, "Fly freely: W A S D, Q E and the mouse. Enter when it is right, then add a marker there.", kBlue) == Menu::Enter) { g_moving = true; s.playing = false; }
        if (n.row(s.playing ? "Pause" : "Play", "", false, "") == Menu::Enter) { s.playing = !s.playing; s.flying = false; if (s.playing && s.t >= e.out - 0.02f) s.t = e.in; }
        if (n.row("Set Start Here", fmtTime(e.in), false, "The video begins at the playhead.") == Menu::Enter && s.t < e.out - 0.2f) { e.in = s.t; ch = true; }
        if (n.row("Set End Here", fmtTime(e.out), false, "The video ends at the playhead.") == Menu::Enter && s.t > e.in + 0.2f) { e.out = s.t; ch = true; }
        if (n.row("Whole Clip", "", false, "Undo the start and end.") == Menu::Enter) { e.in = 0; e.out = c.duration; ch = true; }
        ch |= n.number("Fade In", e.fadeIn, 0.25f, 0, 5, "%.2f s", "From black.");
        ch |= n.number("Fade Out", e.fadeOut, 0.25f, 0, 5, "%.2f s", "To black.");
        float v = e.volume * 100;
        if (n.number("Clip Volume", v, 5, 0, 200, "%.0f%%")) { e.volume = v / 100; ch = true; }
        float sp = s.scrub * 100;
        if (n.number("Preview Speed", sp, 25, 25, 200, "%.0f%%", "Only while you edit.")) s.scrub = sp / 100;
        if (n.row("Use My Car's Look", "", false, "Puts paint and parts of the car you are in, or next to, onto the same model in this clip.") == Menu::Enter) copyLook(cp);
        if (n.row("Save Project", "", false, "", s.dirty ? kRed : kGreen) == Menu::Enter) saveNow();
        bool back = n.row("Done", "", false, "Back to the project.") == Menu::Enter;
        if (ch) s.dirty = true;
        about(n.help, mx, n.end(), mw);
        if (back || esc) { if (s.flying && !back) s.flying = false; else go(kProject); }
        hints({{"M", "Add marker"}, {"RMB / F", "Free camera"}, {"Space", "Play"}, {", .", "Step"}, {"H", "Hide"}, {"Esc", "Back"}});
    }
    if (s.screen == kEdit) timeline(e, c, act);
}

static void previewScreen() {
    float len = s.project.length(), in;
    int i;
    if (s.project.find(s.t, i, in)) { float f = s.project.entries[i].fadeAt(in); if (f < 1) box(0, 0, W, H, IM_COL32(0, 0, 0, int(255 * (1 - f)))); }
    if (key(ImGuiKey_Space, VK_SPACE)) { s.playing = !s.playing; if (s.playing && s.t >= len - 0.02f) s.t = 0; }
    if (key(ImGuiKey_Escape, VK_ESCAPE)) { go(kProject); return; }
    static float shown;
    shown = moved() || !s.playing ? 2.5f : shown - ImGui::GetIO().DeltaTime;
    ImGui::GetIO().MouseDrawCursor = shown > 0;
    if (shown <= 0) return;
    float x = 48, w = W - 96, y = H - 96;
    box(x, y, w, 14, kPanel);
    box(x, y + 2, w * s.t / std::max(0.01f, len), 10, kBlue);
    float a = 0;
    for (auto& e : s.project.entries) { box(x + w * a / len - 1, y - 4, 3, 22, kWhite); a += e.length(); }
    if (ImGui::IsMouseDown(0) && over(x, y - 8, w, 30)) s.t = std::clamp((mouse().x - x) / w, 0.f, 1.f) * len;
    std::string pos = fmtTime(s.t) + " / " + fmtTime(len);
    text(W - 60, 52, pos, kWhite, 2, 2);
    hints({{"Space", s.playing ? "Pause" : "Play"}, {"Esc", "Back"}});
}

// ---- export ---------------------------------------------------------------------------------------------------------
static void exportScreen() {
    using namespace exporter;
    backdrop();
    header("Export");
    bool act = !g_pop.on;
    Settings& x = cfg;
    Menu m("export", left(), 176, 620, 20, act);
    if (x.name.empty()) x.name = s.project.name;
    if (m.row("File Name", x.name, false, "The video is saved in the mod's Videos folder, or the one set in config.ini.") == Menu::Enter) askText("File name", x.name, [](std::string n) { exporter::cfg.name = n; });
    m.choice("File Type", x.container, 6, kContainers, "MP4 plays everywhere. MKV takes any codec. MOV is for ProRes. PNG images gives one picture a frame.");
    if (x.container != 5) {
        while (!codecFits(x.container, x.codec)) x.codec = (x.codec + 1) % 9;
        Menu::Hit h = m.row("Video Codec", kCodecs[x.codec], true, "The NVIDIA ones use the graphics card and are fastest. ProRes, DNxHR and FFV1 are large files for further editing.");
        if (h) do x.codec = (x.codec + (h == Menu::Left ? 8 : 1)) % 9; while (!codecFits(x.container, x.codec));
    }
    m.choice("Resolution", x.height, 6, kHeights, "Scaled from the game's own picture. A smaller video from a larger picture is the sharpest.");
    Menu::Hit h = m.row("Frame Rate", std::to_string(kFps[x.fps]) + " fps", true, "Independent of how fast the game runs: every frame is rendered.");
    if (h) x.fps = (x.fps + (h == Menu::Left ? 7 : 1)) % 8;
    if (x.container != 5 && x.codec < 6) {
        static const char* const modes[3] = {"Variable bitrate", "Constant bitrate", "Constant quality"};
        m.choice("Rate Control", x.rateMode, 3, modes, "");
        if (x.rateMode == 2) m.number("Quality", x.quality, 1, 0, 51, "", "Lower is better. 18 is hard to tell from the original.");
        else m.number("Bitrate", x.bitrate, 5, 5, 800, " Mbit/s", "Higher is better and larger.");
        m.choice("Encoder Preset", x.preset, 3, kPresets, "Best takes the most time.");
    }
    static const int smp[] = {1, 2, 4, 8, 12, 16, 24, 32, 64};
    h = m.row("Motion Blur Samples", x.samples == 1 ? "Off" : std::to_string(x.samples), true, "Pictures blended into each video frame. More is smoother, and takes that many times longer.");
    if (h) { int i = 0; while (i < 8 && smp[i] < x.samples) i++; x.samples = smp[std::clamp(i + (h == Menu::Left ? -1 : 1), 0, 8)]; }
    if (x.samples > 1) { float sh = x.shutter * 360; if (m.number("Shutter Angle", sh, 15, 15, 360, "%.0f\xC2\xB0", "How long the shutter is open in each frame. 180\xC2\xB0 looks like film.")) x.shutter = sh / 360; }
    if (x.container != 5) {
        m.toggle("Sound", x.audio, "The sound recorded with the clips.");
        if (x.audio) { m.choice("Audio Codec", x.audioCodec, 4, kAudioCodecs, ""); if (x.audioCodec < 2) { Menu::Hit a = m.row("Audio Bitrate", std::to_string(kAudioRates[x.audioRate]) + " kbit/s", true); if (a) x.audioRate = (x.audioRate + (a == Menu::Left ? 3 : 1)) % 4; } }
    }
    bool start = m.row("Start Export", "", false, "Renders the video. The game is busy until it is done.", kGreen) == Menu::Enter;
    bool back = m.row("Back") == Menu::Enter || (act && key(ImGuiKey_Escape, VK_ESCAPE));
    about(m.help, left(), m.end(), 620);

    float px = left() + 650, y = 176;
    if (!s.project.entries.empty()) thumb(s.project.entries[0].clip, px, y, 750);
    y += 750 * 9 / 16.f + 4;
    int frames = int(s.project.length() * kFps[x.fps]);
    static const int px_[6] = {0, 720, 1080, 1440, 2160, 4320};
    int out = x.height ? px_[x.height] : render::backH.load();
    std::pair<const char*, std::string> rows[] = {
        {"Length", fmtTime(s.project.length())}, {"Frames", std::to_string(frames) + " x " + std::to_string(x.samples) + (x.samples == 1 ? " picture" : " pictures")},
        {"Game picture", std::to_string(render::backW) + " x " + std::to_string(render::backH)}, {"Video", std::to_string(out * render::backW / std::max(1, render::backH.load())) + " x " + std::to_string(out)},
        {"Size, about", x.rateMode == 2 || x.codec > 5 || x.container == 5 ? "Depends on the picture" : num((float)estimateMB(s.project), "%.0f MB")},
        {"FFmpeg", findFfmpeg().empty() ? "Not found" : "Found"}};
    for (auto& r : rows) { box(px, y, 750, 34, kPanel); text(px + 14, y + 5, r.first, kDim, 0); text(px + 736, y + 5, r.second, kText, 0, 2); y += 35; }
    if (start) { save(); go(kExporting); exporter::start(s.project); }
    else if (back) { save(); go(kProject); }
    hints({{"Enter", "Select"}, {"\xE2\x86\x90 \xE2\x86\x92", "Change"}, {"Esc", "Back"}});
}

static void openFile(const std::string& f, bool show) {
    if (show) ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + wide(f) + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
    else ShellExecuteW(nullptr, L"open", wide(f).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
static void exportingScreen() {
    auto p = exporter::progress();
    float x = W / 2 - 420, y = H - 190;
    if (!p.done) {
        box(x, y, 840, 120, IM_COL32(0, 0, 0, 225));
        text(x + 20, y + 12, p.stage + (p.frame ? "  " + std::to_string(p.frame) + " / " + std::to_string(p.frames) : "..."), kWhite);
        double el = nowSec() - p.started;
        std::string t = fmtTime((float)el);
        static double firstAt;
        if (p.frame <= 1) firstAt = nowSec();
        else t += "   left " + fmtTime(float((nowSec() - firstAt) / (p.frame - 1) * (p.frames - p.frame)));
        text(x + 820, y + 12, t, kDim, 1, 2);
        box(x + 20, y + 52, 800, 14, IM_COL32(60, 60, 60, 255));
        box(x + 20, y + 52, 800.f * p.frame / std::max(1, p.frames), 14, kBlue);
        text(x + 20, y + 80, p.file, kDim, 0, 0, 800);
        hints({{"Esc", "Cancel"}});
        if (!g_pop.on && key(ImGuiKey_Escape, VK_ESCAPE)) ask("Cancel export", "Stop rendering this video?", [] { exporter::cancel(); }, {}, "Stop", "Keep going");
        return;
    }
    if (g_pop.on) g_pop.on = false;
    backdrop();
    header("Export");
    text(left(), 190, p.ok ? "Your video is ready" : "The export did not finish", p.ok ? kGreen : kRed, 2);
    wrapped(left(), 236, 1300, p.ok ? p.file : p.error, kText);
    Menu m("exported", left(), 340, 460, 6, true);
    if (p.ok) { if (m.row("Play Video") == Menu::Enter) openFile(p.file, false); if (m.row("Show in Folder") == Menu::Enter) openFile(p.file, true); }
    if (m.row("Back to Project") == Menu::Enter || key(ImGuiKey_Escape, VK_ESCAPE)) { if (!exporter::active()) go(kProject); }
    m.end();
    hints({{"Enter", "Select"}, {"Esc", "Back"}});
}

static void videosScreen() {
    backdrop();
    header("Video Gallery");
    struct V { std::string name, path; float mb; };
    static std::vector<V> v;
    static double next;
    if (nowSec() > next) {
        next = nowSec() + 2;
        v.clear();
        std::error_code ec;
        for (auto& f : std::filesystem::directory_iterator(videosDir(), ec)) v.push_back({utf8(f.path().filename().wstring()), utf8(f.path().wstring()), f.is_directory(ec) ? 0.f : f.file_size(ec) / 1048576.f});
    }
    Menu m("videos", left(), 176, 1400, 18, !g_pop.on);
    for (auto& i : v) { bool en = m.row(i.name, i.mb > 0 ? num(i.mb, "%.1f MB") : "Images") == Menu::Enter; if (en) openFile(i.path, false); else if (m.selected() && key(ImGuiKey_F, 'F')) openFile(i.path, true); }
    m.end();
    if (v.empty()) text(left(), 182, "No videos yet", kText);
    if (key(ImGuiKey_Escape, VK_ESCAPE)) go(kMain);
    hints({{"Enter", "Play"}, {"F", "Show in folder"}, {"Esc", "Back"}});
}

static int* g_binding;      // the key being chosen
static double g_boundAt;    // the press that chose it does nothing else
static bool binding() { return g_binding || nowSec() - g_boundAt < 0.3; }
static void chooseKey() {
    if (!g_binding || nowSec() - g_boundAt < 0.3) return;
    auto end = [] { g_binding = nullptr; g_boundAt = nowSec(); };
    if (input::pressed(VK_ESCAPE)) { end(); return; }
    for (int vk = VK_BACK; vk < 255; vk++) {
        if (!input::pressed(vk) || (vk >= VK_SHIFT && vk <= VK_MENU) || (vk >= VK_LSHIFT && vk <= VK_RMENU) || vk == VK_LWIN || vk == VK_RWIN) continue;
        bool used = (vk >= 'A' && vk <= 'Z') || (vk >= VK_SPACE && vk <= VK_DOWN) || vk == VK_RETURN || vk == VK_DELETE || vk == VK_OEM_COMMA || vk == VK_OEM_PERIOD;
        if (used) { notify(keyName(vk) + " is used in the editor, choose another"); return; }
        for (int* k : {&g_cfg.keyRecord, &g_cfg.keyCancel, &g_cfg.keyEditor}) if (k != g_binding && *k == vk) *k = *g_binding;  // they swap
        *g_binding = vk;
        if ((vk >= VK_F5 && vk <= VK_F8) || vk == VK_F10) notify("Note: vodka uses " + keyName(vk) + " too");
        saveConfig();
        end();
        return;
    }
}

static void settingsScreen() {
    chooseKey();
    backdrop();
    header("Settings");
    bool act = !g_pop.on && !binding();
    Menu m("settings", left(), 176, 700, 18, act);
    auto keyRow = [&](const char* label, int& k) {
        if (m.row(label, g_binding == &k ? "Press a key..." : keyName(k), false, "Enter, then press the new key. Esc keeps the old one.") == Menu::Enter) { g_binding = &k; g_boundAt = nowSec(); }
    };
    m.number("Body Poses per Second", g_cfg.poseRate, 5, 5, 120, "%.0f", "How often bodies are recorded. Movement in between is blended. More makes larger clips.");
    m.number("People Recorded", g_cfg.maxPeds, 1, 1, 60, "", "The nearest people. More makes larger clips.");
    m.number("Vehicles Recorded", g_cfg.maxVehicles, 5, 5, 150, "", "The nearest vehicles.");
    m.number("Recording Distance", g_cfg.radius, 10, 10, 1000, "%.0f m", "Around the camera.");
    m.number("Longest Recording", g_cfg.maxSeconds, 15, 5, 1800, " s", "");
    m.toggle("Record Sound", g_cfg.recordAudio, "The game's sound, for preview and export.");
    m.number("Camera Speed", g_cfg.camSpeed, 0.5f, 0.5f, 60, "%.1f m/s", "The free camera. Shift is faster, Alt slower.");
    m.number("Mouse Sensitivity", g_cfg.camSens, 0.1f, 0.1f, 5, "%.1f", "");
    keyRow("Record Key", g_cfg.keyRecord);
    keyRow("Cancel Recording Key", g_cfg.keyCancel);
    keyRow("Editor Key", g_cfg.keyEditor);
    bool back = m.row("Back") == Menu::Enter || (act && key(ImGuiKey_Escape, VK_ESCAPE));
    about(m.help, left(), m.end(), 700);
    if (back) { saveConfig(); go(kMain); }
    hints({{"\xE2\x86\x90 \xE2\x86\x92", "Change"}, {"Esc", "Back"}});
}

// ---- each present ---------------------------------------------------------------------------------------------------
static void overlay() {  // in the game
    float y = 40;
    if (rec::active()) {
        box(40, y, 190, 36, kPanel);
        if (fmod(nowSec(), 1.0) < 0.6) D->AddCircleFilled(P(60, y + 18), 8 * K, kRed);
        text(80, y + 5, "REC " + fmtTime(rec::elapsed()).substr(0, 5), kWhite);
        text(220, y + 8, std::to_string(rec::memory() >> 20) + "MB", kDim, 0, 2);
        y += 44;
    }
    std::lock_guard<std::mutex> l(g_noteLock);
    g_notes.erase(std::remove_if(g_notes.begin(), g_notes.end(), [](auto& n) { return n.first < nowSec(); }), g_notes.end());
    for (auto& n : g_notes) {
        float w = widthOf(n.second) + 28, ny = s.open ? H - 190 - (y - 40) : y, nx = s.open ? W / 2 - w / 2 : 40;
        box(nx, ny, w, 36, kPanel);
        box(nx, ny, 4, 36, kBlue);
        text(nx + 16, ny + 5, n.second, kText);
        y += 42;
    }
}

void draw() {
    K = render::uiScale();
    W = render::backW / K;
    D = ImGui::GetForegroundDrawList();
    g_fake = g_fakeKey;
    g_fakeKey = 0;
    if (!exporter::active()) {
        if (input::pressed(g_cfg.keyEditor) && !g_pop.on && !binding()) {
            if (s.open) leaveProject([] { s.wantClose = true; });
            else toggle();
        }
        if (!s.open && input::pressed(g_cfg.keyRecord)) { if (rec::active()) rec::stop(true); else rec::start(); }
        if (!s.open && input::pressed(g_cfg.keyCancel) && rec::active()) rec::stop(false);
    }
    if (s.open) {
        D = ImGui::GetBackgroundDrawList();
        refresh();
        bool pop = g_pop.on;
        switch (s.screen) {
        case kMain: mainMenu(); break;
        case kClips: clipsScreen(); break;
        case kProjects: projectsScreen(); break;
        case kProject: projectScreen(); break;
        case kEdit: editScreen(); break;
        case kPreview: previewScreen(); break;
        case kExport: exportScreen(); break;
        case kExporting: exportingScreen(); break;
        case kSettings: settingsScreen(); break;
        case kVideos: videosScreen(); break;
        }
        if (g_pop.on && pop) popup();
        else if (g_pop.on) g_pop.fresh = true;
    }
    overlay();
}
}  // namespace ed
