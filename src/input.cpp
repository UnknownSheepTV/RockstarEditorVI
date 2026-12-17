// Keyboard and mouse for the editor, and keeping them from the game while it is open.
#include "studio.h"
#include <xinput.h>
#include "MinHook.h"
#include "imgui.h"
#include <intrin.h>

namespace input {
std::atomic<bool> block{false};
static HWND g_wnd;
static WNDPROC g_proc;
static std::atomic<int> g_wheel{0};
static bool g_down[256], g_edge[256];

static SHORT(WINAPI* o_key)(int) = GetAsyncKeyState;
static BOOL(WINAPI* o_getPos)(LPPOINT) = GetCursorPos;
static BOOL(WINAPI* o_setPos)(int, int) = SetCursorPos;
static BOOL(WINAPI* o_clip)(const RECT*) = ClipCursor;
static UINT(WINAPI* o_raw)(HRAWINPUT, UINT, LPVOID, PUINT, UINT) = GetRawInputData;
static DWORD(WINAPI* o_pad)(DWORD, XINPUT_STATE*);
static bool (*o_sdlButton)(void*, int);
static int16_t (*o_sdlAxis)(void*, int);

// Menyoo, the mod menu, may be loaded too. It looks at the keys itself and draws over everything: while the editor is open
// it gets none, but for a few times Backspace at first, which closes its menu and does nothing when that is closed. Its
// free camera and Object Spooner would keep the camera: with one on it passes no mouse wheel on to the next window
// procedure. A wheel message of our own tells, and then it gets the key that turns it off.
constexpr WPARAM kProbe = 0x5645444954ull;
static std::atomic<double> g_backOut{-100}, g_camOff{-100};
static std::atomic<int> g_camKey{0};
static std::atomic<bool> g_probe{false};
static LRESULT(WINAPI* o_callProc)(WNDPROC, HWND, UINT, WPARAM, LPARAM) = CallWindowProcW;
static bool fromOther(void* ret);
static LRESULT WINAPI hkCallProc(WNDPROC f, HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_MOUSEHWHEEL && w == kProbe && fromOther(_ReturnAddress())) { g_probe = true; return 0; }
    return o_callProc(f, h, m, w, l);
}
static HMODULE menyoo() { static HMODULE m = GetModuleHandleW(L"MenyooDX12.dll"); return m; }
void opened() { g_backOut = nowSec(); }
static int menyooCamKey() {
    wchar_t dir[MAX_PATH], v[32];
    GetModuleFileNameW(menyoo(), dir, MAX_PATH);
    for (int i = 0; i < 2; i++) {  // beside it, or in the folder above
        if (wchar_t* e = wcsrchr(dir, L'\\')) *e = 0;
        if (!GetPrivateProfileStringW(L"freecam", L"detached_cam_hotkey", L"", v, 32, (std::wstring(dir) + L"\\menyooStuff\\menyooConfig.ini").c_str())) continue;
        if (int n = _wtoi(v)) return n;
        if (towupper(v[0]) == 'F' && _wtoi(v + 1)) return VK_F1 + _wtoi(v + 1) - 1;
        if (v[0] && !v[1]) return towupper(v[0]);
        static const struct { const wchar_t* n; int vk; } names[] = {{L"Insert", VK_INSERT}, {L"Delete", VK_DELETE}, {L"Home", VK_HOME},
            {L"End", VK_END}, {L"PgUp", VK_PRIOR}, {L"PageUp", VK_PRIOR}, {L"PgDn", VK_NEXT}, {L"PageDown", VK_NEXT}};
        for (auto& k : names) if (!_wcsicmp(v, k.n)) return k.vk;
        return 0;
    }
    return VK_F9;
}
static void otherCamera() {  // each feed
    static double done;
    static bool sent;
    double at = g_backOut, d = nowSec() - at;
    if (!block || o_callProc == CallWindowProcW || done == at || d < 1.6) return;
    if (!sent) { sent = true; g_probe = false; SendNotifyMessageW(g_wnd, WM_MOUSEHWHEEL, kProbe, 0); return; }
    if (!g_probe && d < 2.1) return;
    sent = false;
    done = at;
    if (g_probe) return;
    g_camKey = menyooCamKey();
    g_camOff = nowSec();
    logf("Menyoo has the camera: turned off with its key 0x%02X", g_camKey.load());
}
// It also reads the messages as the game fetches them, before any window procedure does.
static BOOL(WINAPI* o_peek)(LPMSG, HWND, UINT, UINT, UINT) = PeekMessageW;
static BOOL(WINAPI* o_peekA)(LPMSG, HWND, UINT, UINT, UINT) = PeekMessageA;
static BOOL(WINAPI* o_get)(LPMSG, HWND, UINT, UINT) = GetMessageW;
static BOOL(WINAPI* o_getA)(LPMSG, HWND, UINT, UINT) = GetMessageA;
static void quiet(MSG* m) {
    if (!block || !m || (m->message != WM_KEYDOWN && m->message != WM_KEYUP && m->message != WM_SYSKEYDOWN && m->message != WM_SYSKEYUP)) return;
    if (m->message == WM_SYSKEYDOWN && m->wParam == VK_F4) return;  // Alt+F4
    m->message = WM_NULL;
    m->wParam = m->lParam = 0;
}
static BOOL WINAPI hkPeek(LPMSG m, HWND h, UINT a, UINT b, UINT f) { BOOL r = o_peek(m, h, a, b, f); if (r) quiet(m); return r; }
static BOOL WINAPI hkPeekA(LPMSG m, HWND h, UINT a, UINT b, UINT f) { BOOL r = o_peekA(m, h, a, b, f); if (r) quiet(m); return r; }
static BOOL WINAPI hkGet(LPMSG m, HWND h, UINT a, UINT b) { BOOL r = o_get(m, h, a, b); if (r > 0) quiet(m); return r; }
static BOOL WINAPI hkGetA(LPMSG m, HWND h, UINT a, UINT b) { BOOL r = o_getA(m, h, a, b); if (r > 0) quiet(m); return r; }
// Tests: keys that only Menyoo sees, so that no test needs the real keyboard or the game in front.
static std::atomic<double> g_oUntil[256];
static std::atomic<bool> g_other{false};
static HWND(WINAPI* o_front)() = GetForegroundWindow;
static bool fromOther(void* ret) {
    HMODULE c = nullptr;
    return menyoo() && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)ret, &c) && c == menyoo();
}
static HWND WINAPI hkFront() { return g_other && fromOther(_ReturnAddress()) ? g_wnd : o_front(); }
static SHORT WINAPI hkKey(int vk) {
    if (double d = nowSec() - g_backOut; block && vk == VK_BACK && d < 1.4 && fromOther(_ReturnAddress())) return fmod(d, 0.16) < 0.08 ? SHORT(0x8000) : 0;
    if (block && vk && vk == g_camKey && nowSec() - g_camOff < 0.15 && fromOther(_ReturnAddress())) return SHORT(0x8000);
    if (g_other && !block && fromOther(_ReturnAddress())) return vk > 0 && vk < 256 && nowSec() < g_oUntil[vk] ? SHORT(0x8000) : 0;
    return block ? (vk == VK_F11 && exporter::alertKey ? SHORT(0x8000) : 0) : o_key(vk);
}
static BOOL WINAPI hkGetPos(LPPOINT p) {
    if (!block) return o_getPos(p);
    RECT r{};  // resting in the middle: no movement to look around with
    GetClientRect(g_wnd, &r);
    *p = {r.right / 2, r.bottom / 2};
    ClientToScreen(g_wnd, p);
    return TRUE;
}
static BOOL WINAPI hkSetPos(int x, int y) { return block ? TRUE : o_setPos(x, y); }
// The game may keep the cursor in a small box to look around with: it is let out while the editor is open.
static bool g_boxed;
static RECT g_box;
static BOOL WINAPI hkClip(const RECT* r) {
    if (!block) return o_clip(r);
    g_boxed = r != nullptr;
    if (r) g_box = *r;
    return TRUE;
}
static void freeCursor(bool front) {
    static bool was;
    if (block && front) {
        RECT c{}, all{GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN)};
        GetClipCursor(&c);
        if (c.right - c.left < GetSystemMetrics(SM_CXVIRTUALSCREEN) || c.bottom - c.top < GetSystemMetrics(SM_CYVIRTUALSCREEN)) {
            if (!was) { g_boxed = true; g_box = c; logf("cursor box %ld x %ld opened", c.right - c.left, c.bottom - c.top); }
            o_clip(nullptr);
        }
        was = true;
    } else if (!block && was) {
        was = false;
        if (g_boxed && front) o_clip(&g_box);
        g_boxed = false;
    }
}
static UINT WINAPI hkRaw(HRAWINPUT h, UINT cmd, LPVOID data, PUINT size, UINT hs) {
    UINT n = o_raw(h, cmd, data, size, hs);
    if (block && cmd == RID_INPUT && data && n != UINT(-1) && n >= sizeof(RAWINPUTHEADER)) {
        auto r = (RAWINPUT*)data;
        if (r->header.dwType == RIM_TYPEMOUSE) { r->data.mouse.lLastX = r->data.mouse.lLastY = 0; r->data.mouse.ulButtons = 0; r->data.mouse.usFlags = MOUSE_MOVE_RELATIVE; }
        else if (r->header.dwType == RIM_TYPEKEYBOARD) { r->data.keyboard.VKey = 0xFF; r->data.keyboard.Flags = RI_KEY_BREAK; }
    }
    return n;
}
static DWORD WINAPI hkPad(DWORD i, XINPUT_STATE* s) {
    DWORD r = o_pad(i, s);
    if (block && r == ERROR_SUCCESS) memset(&s->Gamepad, 0, sizeof s->Gamepad);
    return r;
}
static bool hkSdlButton(void* g, int b) { bool v = o_sdlButton(g, b); return block ? false : v; }
static int16_t hkSdlAxis(void* g, int a) { int16_t v = o_sdlAxis(g, a); return block ? 0 : v; }

// Test input (config.ini [dev]): a mouse and keyboard of the mod's own, so a test leaves the real ones alone.
static std::atomic<bool> g_virtual{false};
static std::atomic<double> g_vUntil[256];
static std::atomic<int> g_vx{0}, g_vy{0};
void virtualKey(int vk, double seconds) { g_virtual = true; if (vk > 0 && vk < 256) g_vUntil[vk] = seconds > 0 ? nowSec() + seconds : 0; }
void virtualMouse(int x, int y, bool relative) { g_virtual = true; g_vx = relative ? g_vx + x : x; g_vy = relative ? g_vy + y : y; }
void virtualWheel(int n) { g_wheel += n * 120; }
static bool isDown(int vk) { return g_virtual ? nowSec() < g_vUntil[vk] : (o_key(vk) & 0x8000) != 0; }
static void mouseAt(POINT* p) {
    if (!g_virtual) { o_getPos(p); return; }
    *p = {g_vx, g_vy};
    ClientToScreen(g_wnd, p);
}
static void putMouse(POINT p) {
    if (!g_virtual) { o_setPos(p.x, p.y); return; }
    ScreenToClient(g_wnd, &p);
    g_vx = p.x; g_vy = p.y;
}

template <class F> static void hook(void* target, F* det, F** orig, const char* name) {
    if (!target) return;
    MH_STATUS s = MH_CreateHook(target, (void*)det, (void**)orig);
    if (s == MH_OK) s = MH_EnableHook(target);
    if (s != MH_OK) logf("input hook %s: %s", name, MH_StatusToString(s));
}
void install() {
    HMODULE u = GetModuleHandleW(L"user32.dll");
    auto p = [](HMODULE m, const char* n) { return m ? (void*)GetProcAddress(m, n) : nullptr; };
    hook(p(u, "GetAsyncKeyState"), hkKey, &o_key, "GetAsyncKeyState");
    hook(p(u, "PeekMessageW"), hkPeek, &o_peek, "PeekMessageW");
    hook(p(u, "PeekMessageA"), hkPeekA, &o_peekA, "PeekMessageA");
    hook(p(u, "GetMessageW"), hkGet, &o_get, "GetMessageW");
    hook(p(u, "GetMessageA"), hkGetA, &o_getA, "GetMessageA");
    if (menyoo()) hook(p(u, "CallWindowProcW"), hkCallProc, &o_callProc, "CallWindowProcW");
    hook(p(u, "GetCursorPos"), hkGetPos, &o_getPos, "GetCursorPos");
    hook(p(u, "SetCursorPos"), hkSetPos, &o_setPos, "SetCursorPos");
    hook(p(u, "ClipCursor"), hkClip, &o_clip, "ClipCursor");
    hook(p(u, "GetRawInputData"), hkRaw, &o_raw, "GetRawInputData");
    HMODULE sdl = GetModuleHandleW(L"SDL3.dll");
    hook(p(sdl, "SDL_GetGamepadButton"), hkSdlButton, &o_sdlButton, "SDL_GetGamepadButton");
    hook(p(sdl, "SDL_GetGamepadAxis"), hkSdlAxis, &o_sdlAxis, "SDL_GetGamepadAxis");
    for (auto n : {L"xinput1_4.dll", L"xinput9_1_0.dll", L"xinput1_3.dll"})
        if (void* f = p(GetModuleHandleW(n), "XInputGetState")) { hook(f, hkPad, &o_pad, "XInputGetState"); break; }
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (w == kProbe && m == WM_MOUSEHWHEEL && !menyoo()) return 0;
    if (block && !(m == WM_MOUSEHWHEEL && w == kProbe)) {
        switch (m) {
        case WM_MOUSEWHEEL: g_wheel += GET_WHEEL_DELTA_WPARAM(w); return 0;
        case WM_SETCURSOR: SetCursor(nullptr); return TRUE;
        case WM_SYSKEYDOWN:
            if (w == VK_F4) break;
            return 0;
        case WM_KEYDOWN: case WM_KEYUP: case WM_SYSKEYUP: case WM_CHAR: case WM_SYSCHAR:
        case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_RBUTTONDOWN: case WM_RBUTTONUP:
        case WM_MBUTTONDOWN: case WM_MBUTTONUP: case WM_XBUTTONDOWN: case WM_XBUTTONUP:
        case WM_LBUTTONDBLCLK: case WM_RBUTTONDBLCLK: case WM_MOUSEHWHEEL: return 0;
        case WM_INPUT: return DefWindowProcW(h, m, w, l);
        }
    }
    return CallWindowProcW(g_proc, h, m, w, l);
}
void otherKey(int vk, double seconds) {
    static bool hooked;
    if (!hooked) { hooked = true; hook((void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetForegroundWindow"), hkFront, &o_front, "GetForegroundWindow"); }
    g_other = true;
    if (vk > 0 && vk < 256) g_oUntil[vk] = nowSec() + seconds;
}
void postKey(int vk) {
    LPARAM sc = LPARAM(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC)) << 16 | 1;
    PostMessageW(g_wnd, WM_KEYDOWN, vk, sc);
    PostMessageW(g_wnd, WM_KEYUP, vk, sc | 0xC0000000);
}
void attach(HWND w) {
    if (!w || g_wnd == w) return;
    g_wnd = w;
    g_proc = (WNDPROC)SetWindowLongPtrW(w, GWLP_WNDPROC, (LONG_PTR)&proc);
    logf("window %p: input attached%s", w, g_proc ? "" : " FAILED");
}

static ImGuiKey toImgui(int vk) {
    if (vk >= 'A' && vk <= 'Z') return ImGuiKey(ImGuiKey_A + vk - 'A');
    if (vk >= '0' && vk <= '9') return ImGuiKey(ImGuiKey_0 + vk - '0');
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return ImGuiKey(ImGuiKey_Keypad0 + vk - VK_NUMPAD0);
    if (vk >= VK_F1 && vk <= VK_F12) return ImGuiKey(ImGuiKey_F1 + vk - VK_F1);
    switch (vk) {
    case VK_TAB: return ImGuiKey_Tab; case VK_LEFT: return ImGuiKey_LeftArrow; case VK_RIGHT: return ImGuiKey_RightArrow;
    case VK_UP: return ImGuiKey_UpArrow; case VK_DOWN: return ImGuiKey_DownArrow; case VK_PRIOR: return ImGuiKey_PageUp;
    case VK_NEXT: return ImGuiKey_PageDown; case VK_HOME: return ImGuiKey_Home; case VK_END: return ImGuiKey_End;
    case VK_INSERT: return ImGuiKey_Insert; case VK_DELETE: return ImGuiKey_Delete; case VK_BACK: return ImGuiKey_Backspace;
    case VK_SPACE: return ImGuiKey_Space; case VK_RETURN: return ImGuiKey_Enter; case VK_ESCAPE: return ImGuiKey_Escape;
    case VK_LCONTROL: return ImGuiKey_LeftCtrl; case VK_RCONTROL: return ImGuiKey_RightCtrl;
    case VK_LSHIFT: return ImGuiKey_LeftShift; case VK_RSHIFT: return ImGuiKey_RightShift;
    case VK_LMENU: return ImGuiKey_LeftAlt; case VK_RMENU: return ImGuiKey_RightAlt;
    case VK_OEM_COMMA: return ImGuiKey_Comma; case VK_OEM_PERIOD: return ImGuiKey_Period; case VK_OEM_MINUS: return ImGuiKey_Minus; case VK_OEM_PLUS: return ImGuiKey_Equal;
    }
    return ImGuiKey_None;
}

void feed(float sx, float sy, float dt) {
    ImGuiIO& io = ImGui::GetIO();
    otherCamera();
    bool front = g_virtual || GetForegroundWindow() == g_wnd;
    if (!g_virtual) freeCursor(front);
    static int repeatKey;
    static float repeatIn;
    BYTE ks[256] = {};
    for (int vk = 1; vk < 255; vk++) {
        bool d = front && isDown(vk);
        g_edge[vk] = d && !g_down[vk];
        g_down[vk] = d;
        if (d) ks[vk] = 0x80;
    }
    ks[VK_CAPITAL] = GetKeyState(VK_CAPITAL) & 1;
    if (!block) { if (io.MouseDrawCursor) { io.MouseDrawCursor = false; io.ClearInputKeys(); io.ClearInputMouse(); } g_wheel = 0; return; }
    io.AddKeyEvent(ImGuiMod_Ctrl, g_down[VK_CONTROL]);
    io.AddKeyEvent(ImGuiMod_Shift, g_down[VK_SHIFT]);
    io.AddKeyEvent(ImGuiMod_Alt, g_down[VK_MENU]);
    for (int vk = 8; vk < 255; vk++) {
        ImGuiKey k = toImgui(vk);
        if (k != ImGuiKey_None) io.AddKeyEvent(k, g_down[vk]);
        bool type = g_edge[vk];
        if (type) { repeatKey = vk; repeatIn = 0.45f; }
        else if (vk == repeatKey && g_down[vk] && (repeatIn -= dt) <= 0) { type = true; repeatIn = 0.035f; }
        if (type && (!g_down[VK_CONTROL] || g_down[VK_RMENU])) {
            wchar_t b[8];
            int n = ToUnicode(vk, MapVirtualKeyW(vk, MAPVK_VK_TO_VSC), ks, b, 8, 4);
            for (int i = 0; i < n; i++) if (b[i] >= 32 && b[i] != 127) io.AddInputCharacterUTF16(b[i]);
        }
    }
    static const int mb[] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON};
    for (int i = 0; i < 3; i++) io.AddMouseButtonEvent(i, g_down[mb[i]]);
    POINT p;
    mouseAt(&p);
    if (ScreenToClient(g_wnd, &p)) io.AddMousePosEvent(p.x * sx, p.y * sy);
    if (int w = g_wheel.exchange(0)) io.AddMouseWheelEvent(0, w / 120.f);
    io.MouseDrawCursor = front;
}
bool pressed(int vk) { return vk > 0 && vk < 256 && g_edge[vk]; }
bool down(int vk) { return vk > 0 && vk < 256 && g_down[vk]; }

bool mouseLook(bool on, float& dx, float& dy) {
    static bool was;
    static POINT home;
    dx = dy = 0;
    if (!on) { was = false; return false; }
    POINT p;
    mouseAt(&p);
    RECT r{};
    GetClientRect(g_wnd, &r);
    POINT c{r.right / 2, r.bottom / 2};
    ClientToScreen(g_wnd, &c);
    if (was) { dx = float(p.x - c.x); dy = float(p.y - c.y); }
    was = true;
    putMouse(c);
    return true;
}
}  // namespace input
