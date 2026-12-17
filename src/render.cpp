// The picture: finds the game window's swap chain, draws the editor over it and copies frames out for export.
#include "studio.h"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <deque>
#include "MinHook.h"
#include "imgui.h"
#include "imgui_impl_dx12.h"
#include "imgui_internal.h"
using Microsoft::WRL::ComPtr;

ImFont* g_font[4];  // ui.cpp: small, normal, big, title

namespace render {
std::atomic<uint64_t> presents{0};
std::atomic<int> backW{0}, backH{0}, backFormat{0};
HWND window;
static std::atomic<bool> g_capture{false};
static std::atomic<int> g_thumbWant{0};
static std::mutex g_thumbLock;
static std::vector<uint32_t> g_thumb;

// ---- vtable hooks: the outermost swap chain made for the game's window is the one the game layer presents on -----
struct Patch { void** vt; int slot; void* orig; };
static std::mutex g_patchLock;
static std::vector<Patch> g_patches;
static void* origOf(void* obj, int slot) {
    void** vt = *(void***)obj;
    std::lock_guard<std::mutex> l(g_patchLock);
    for (auto& p : g_patches) if (p.vt == vt && p.slot == slot) return p.orig;
    return nullptr;
}
static void patch(void* obj, int slot, void* fn) {
    void** vt = *(void***)obj;
    std::lock_guard<std::mutex> l(g_patchLock);
    // Once only: if it is another mod's by now, that one calls this one. On top of it again, the two would call each other for ever.
    for (auto& p : g_patches) if (p.vt == vt && p.slot == slot) return;
    DWORD old;
    if (!VirtualProtect(&vt[slot], 8, PAGE_EXECUTE_READWRITE, &old)) { logf("a vtable can't be changed (%lu)", GetLastError()); return; }
    g_patches.push_back({vt, slot, vt[slot]});
    vt[slot] = fn;
    VirtualProtect(&vt[slot], 8, old, &old);
}

static IUnknown* g_main;  // compared only
static ComPtr<ID3D12CommandQueue> g_queue;
static thread_local int t_depth, t_present;
static void onPresent(IDXGISwapChain* sc);

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using CreateHwndFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);

static bool mine(void* sc, UINT flags) { return sc == g_main && t_present == 0 && !(flags & DXGI_PRESENT_TEST); }
static HRESULT STDMETHODCALLTYPE hkPresent(IDXGISwapChain* sc, UINT sync, UINT flags) {
    if (mine(sc, flags)) onPresent(sc);
    auto o = (PresentFn)origOf(sc, 8);
    t_present++;
    HRESULT r = o(sc, sync, flags);
    t_present--;
    return r;
}
static HRESULT STDMETHODCALLTYPE hkPresent1(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* p) {
    if (mine(sc, flags)) onPresent(sc);
    auto o = (Present1Fn)origOf(sc, 22);
    t_present++;
    HRESULT r = o(sc, sync, flags, p);
    t_present--;
    return r;
}
static HRESULT STDMETHODCALLTYPE hkCreateHwnd(IDXGIFactory2* f, IUnknown* dev, HWND w, const DXGI_SWAP_CHAIN_DESC1* d, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fd, IDXGIOutput* out, IDXGISwapChain1** sc) {
    auto o = (CreateHwndFn)origOf(f, 15);
    t_depth++;
    HRESULT r = o(f, dev, w, d, fd, out, sc);
    t_depth--;
    if (FAILED(r) || !sc || !*sc || t_depth) return r;
    RECT rc{};
    GetClientRect(w, &rc);
    if (d->Width && d->Width < 400) return r;  // not a game picture
    ComPtr<ID3D12CommandQueue> q;
    if (dev) dev->QueryInterface(IID_PPV_ARGS(&q));
    if (!q) { logf("a swap chain without a D3D12 queue: left alone"); return r; }
    g_queue = q;
    window = w;
    patch(*sc, 8, (void*)&hkPresent);
    patch(*sc, 22, (void*)&hkPresent1);
    g_main = *sc;
    logf("swap chain %p for window %p: %ux%u format %d, %u buffers", *sc, w, d->Width, d->Height, d->Format, d->BufferCount);
    return r;
}
static void hookFactory(IUnknown* u) {
    ComPtr<IDXGIFactory2> f;
    if (u && SUCCEEDED(u->QueryInterface(IID_PPV_ARGS(&f)))) patch(f.Get(), 15, (void*)&hkCreateHwnd);
}

using SlUpgrade = int (*)(void**);
static SlUpgrade g_slUpgrade;
static int hkSlUpgrade(void** iface) {  // Streamline wraps the factory: hook the wrapper too
    int r = g_slUpgrade(iface);
    if (r == 0 && iface && *iface) {
        ComPtr<IDXGIFactory2> f;
        if (SUCCEEDED(((IUnknown*)*iface)->QueryInterface(IID_PPV_ARGS(&f)))) hookFactory((IUnknown*)*iface);
    }
    return r;
}
static void hookStreamline() {
    static bool done;
    HMODULE m = done ? nullptr : GetModuleHandleW(L"sl.interposer.dll");
    void* p = m ? (void*)GetProcAddress(m, "slUpgradeInterface") : nullptr;
    if (!p) return;
    done = true;
    MH_STATUS s = MH_CreateHook(p, (void*)&hkSlUpgrade, (void**)&g_slUpgrade);
    if (s == MH_OK) s = MH_EnableHook(p);
    logf("Streamline hook: %s", MH_StatusToString(s));
}

using Factory2Fn = HRESULT(WINAPI*)(UINT, REFIID, void**);
using Factory1Fn = HRESULT(WINAPI*)(REFIID, void**);
static Factory2Fn g_factory2;
static Factory1Fn g_factory1;
static HRESULT WINAPI hkFactory2(UINT fl, REFIID id, void** out) {
    HRESULT r = g_factory2(fl, id, out);
    if (SUCCEEDED(r) && out) { hookStreamline(); hookFactory((IUnknown*)*out); }
    return r;
}
static HRESULT WINAPI hkFactory1(REFIID id, void** out) {
    HRESULT r = g_factory1(id, out);
    if (SUCCEEDED(r) && out) { hookStreamline(); hookFactory((IUnknown*)*out); }
    return r;
}
bool installHooks() {
    HMODULE d = GetModuleHandleW(L"dxgi.dll");
    void *a = (void*)GetProcAddress(d, "CreateDXGIFactory2"), *b = (void*)GetProcAddress(d, "CreateDXGIFactory1");
    MH_STATUS s = MH_CreateHook(a, (void*)&hkFactory2, (void**)&g_factory2);
    if (s == MH_OK) s = MH_CreateHook(b, (void*)&hkFactory1, (void**)&g_factory1);
    if (s == MH_OK) s = MH_EnableHook(a);
    if (s == MH_OK) s = MH_EnableHook(b);
    logf("DXGI hooks: %s", MH_StatusToString(s));
    return s == MH_OK;
}

// ---- device objects ---------------------------------------------------------------------------------------
constexpr int kFrames = 6, kSrvs = 512;
static ComPtr<ID3D12Device> g_dev;
static ComPtr<ID3D12DescriptorHeap> g_rtvHeap, g_srvHeap;
static ComPtr<ID3D12CommandAllocator> g_alloc[kFrames], g_upAlloc;
static UINT64 g_allocFence[kFrames];
static ComPtr<ID3D12GraphicsCommandList> g_list, g_upList;
static ComPtr<ID3D12Fence> g_fence;
static HANDLE g_event;
static UINT64 g_fenceValue;
static UINT g_srvStep, g_rtvStep;
static bool g_srvUsed[kSrvs];
static int g_frame;
static bool g_broken, g_ready;
static int g_fontH, g_uiFormat;

static void waitFence(UINT64 v) {
    if (g_fence->GetCompletedValue() >= v) return;
    g_fence->SetEventOnCompletion(v, g_event);
    WaitForSingleObject(g_event, 4000);
}
static bool allocSrv(D3D12_CPU_DESCRIPTOR_HANDLE* c, D3D12_GPU_DESCRIPTOR_HANDLE* g, int first = 1) {  // 0 is the font's
    for (int i = first; i < kSrvs; i++)
        if (!g_srvUsed[i]) {
            g_srvUsed[i] = true;
            *c = g_srvHeap->GetCPUDescriptorHandleForHeapStart();
            *g = g_srvHeap->GetGPUDescriptorHandleForHeapStart();
            c->ptr += SIZE_T(i) * g_srvStep;
            g->ptr += UINT64(i) * g_srvStep;
            return true;
        }
    return false;
}

float uiScale() { return std::max(0.5f, backH.load() / 1080.f); }

static void buildFonts() {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    float k = uiScale();
    wchar_t win[MAX_PATH];
    GetWindowsDirectoryW(win, MAX_PATH);
    auto load = [&](const wchar_t* name) {
        std::vector<uint8_t> v;
        if (FILE* f = _wfopen((std::wstring(win) + L"\\Fonts\\" + name).c_str(), L"rb")) {
            fseek(f, 0, SEEK_END);
            v.resize(ftell(f));
            fseek(f, 0, SEEK_SET);
            v.resize(fread(v.data(), 1, v.size(), f));
            fclose(f);
        }
        return v;
    };
    static std::vector<uint8_t> text = load(L"segoeui.ttf"), head = load(L"bahnschrift.ttf");
    static const ImWchar ranges[] = {0x20, 0x17F, 0x2010, 0x2027, 0x2190, 0x2193, 0x25A0, 0x25CF, 0};
    ImFontConfig c;
    c.FontDataOwnedByAtlas = false;
    c.OversampleH = 2;
    auto add = [&](std::vector<uint8_t>& d, float px) {
        return d.empty() ? io.Fonts->AddFontDefault() : io.Fonts->AddFontFromMemoryTTF(d.data(), (int)d.size(), std::round(px * k), &c, ranges);
    };
    g_font[0] = add(text, 17);
    g_font[1] = add(text, 20);
    g_font[2] = add(head.empty() ? text : head, 26);
    g_font[3] = add(head.empty() ? text : head, 46);
    io.FontDefault = g_font[1];
    g_fontH = backH;
}

static bool setup(IDXGISwapChain* sc) {
    if (FAILED(sc->GetDevice(IID_PPV_ARGS(&g_dev)))) return false;
    D3D12_DESCRIPTOR_HEAP_DESC h{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kFrames, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    if (FAILED(g_dev->CreateDescriptorHeap(&h, IID_PPV_ARGS(&g_rtvHeap)))) return false;
    h = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kSrvs, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    if (FAILED(g_dev->CreateDescriptorHeap(&h, IID_PPV_ARGS(&g_srvHeap)))) return false;
    g_srvStep = g_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    g_rtvStep = g_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    for (auto& a : g_alloc) if (FAILED(g_dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a)))) return false;
    if (FAILED(g_dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_upAlloc)))) return false;
    if (FAILED(g_dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_alloc[0].Get(), nullptr, IID_PPV_ARGS(&g_list)))) return false;
    if (FAILED(g_dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_upAlloc.Get(), nullptr, IID_PPV_ARGS(&g_upList)))) return false;
    g_list->Close();
    g_upList->Close();
    if (FAILED(g_dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence)))) return false;
    g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigErrorRecoveryEnableAssert = false;
    input::attach(window);
    logf("overlay ready, %dx%d", backW.load(), backH.load());
    return true;
}
static void setupUiFormat(DXGI_FORMAT f) {
    if (g_uiFormat) { waitFence(g_fenceValue); ImGui_ImplDX12_Shutdown(); }
    ImGui_ImplDX12_InitInfo i;
    i.Device = g_dev.Get();
    i.CommandQueue = g_queue.Get();
    i.NumFramesInFlight = kFrames;
    i.RTVFormat = f;
    i.SrvDescriptorHeap = g_srvHeap.Get();
    i.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE* c, D3D12_GPU_DESCRIPTOR_HANDLE* g) { g_srvUsed[0] = false; allocSrv(c, g, 0); };
    i.SrvDescriptorFreeFn = [](ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_GPU_DESCRIPTOR_HANDLE) {};
    ImGui_ImplDX12_Init(&i);
    g_uiFormat = f;
}

// ---- pictures out of the back buffer ------------------------------------------------------------------------
struct Readback {
    ComPtr<ID3D12Resource> buf;
    UINT64 size = 0, fence = 0, present = 0;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    bool busy = false, thumb = false;
};
static Readback g_rb[5];
static std::deque<int> g_rbOrder;

static void makeThumb(const uint8_t* px, UINT pitch, int w, int h, int fmt) {
    std::vector<uint32_t> t(kThumbW * kThumbH);
    for (int y = 0; y < kThumbH; y++)
        for (int x = 0; x < kThumbW; x++) {
            uint32_t sum[3] = {};
            for (int j = 0; j < 4; j++)
                for (int i = 0; i < 4; i++) {
                    uint32_t p = *(const uint32_t*)(px + size_t((y * 4 + j) * h / (kThumbH * 4)) * pitch + size_t((x * 4 + i) * w / (kThumbW * 4)) * 4);
                    if (fmt == DXGI_FORMAT_R10G10B10A2_UNORM) { sum[0] += p >> 2 & 255; sum[1] += p >> 12 & 255; sum[2] += p >> 22 & 255; }
                    else if (fmt == DXGI_FORMAT_B8G8R8A8_UNORM || fmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) { sum[2] += p & 255; sum[1] += p >> 8 & 255; sum[0] += p >> 16 & 255; }
                    else { sum[0] += p & 255; sum[1] += p >> 8 & 255; sum[2] += p >> 16 & 255; }
                }
            t[y * kThumbW + x] = 0xFF000000 | sum[2] / 16 << 16 | sum[1] / 16 << 8 | sum[0] / 16;
        }
    std::lock_guard<std::mutex> l(g_thumbLock);
    g_thumb = std::move(t);
}
static void drain(bool oldest) {
    while (!g_rbOrder.empty()) {
        Readback& r = g_rb[g_rbOrder.front()];
        if (g_fence->GetCompletedValue() < r.fence) {
            if (!oldest) return;
            waitFence(r.fence);
        }
        oldest = false;
        g_rbOrder.pop_front();
        void* p = nullptr;
        D3D12_RANGE rd{0, (SIZE_T)r.size};
        if (SUCCEEDED(r.buf->Map(0, &rd, &p))) {
            if (r.thumb) makeThumb((uint8_t*)p, r.fp.Footprint.RowPitch, r.fp.Footprint.Width, r.fp.Footprint.Height, r.fp.Footprint.Format);
            else exporter::onFrame((uint8_t*)p, r.fp.Footprint.RowPitch, r.fp.Footprint.Width, r.fp.Footprint.Height, r.fp.Footprint.Format, r.present);
            D3D12_RANGE none{0, 0};
            r.buf->Unmap(0, &none);
        }
        r.busy = false;
    }
}
static void barrier(ID3D12Resource* res, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
    D3D12_RESOURCE_BARRIER x{};
    x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    x.Transition = {res, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, a, b};
    g_list->ResourceBarrier(1, &x);
}
static void copyOut(ID3D12Resource* back, uint64_t present, bool thumb) {
    int i = -1;
    while (i < 0) {
        for (int k = 0; k < 5; k++) if (!g_rb[k].busy) i = k;
        if (i < 0) drain(true);
    }
    Readback& r = g_rb[i];
    D3D12_RESOURCE_DESC d = back->GetDesc();
    UINT64 size;
    g_dev->GetCopyableFootprints(&d, 0, 1, 0, &r.fp, nullptr, nullptr, &size);
    if (size > r.size) {
        D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC b{};
        b.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        b.Width = size;
        b.Height = b.DepthOrArraySize = b.MipLevels = 1;
        b.SampleDesc.Count = 1;
        b.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        r.buf.Reset();
        if (FAILED(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &b, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&r.buf)))) { r.size = 0; return; }
        r.size = size;
    }
    barrier(back, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION dst{r.buf.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT}, src{back, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    dst.PlacedFootprint = r.fp;
    g_list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    barrier(back, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
    r.busy = true;
    r.thumb = thumb;
    r.present = present;
    r.fence = g_fenceValue + 1;
    g_rbOrder.push_back(i);
}
void setCapture(bool on) { g_capture = on; }
void requestThumbnail() { std::lock_guard<std::mutex> l(g_thumbLock); g_thumb.clear(); g_thumbWant = 1; }
std::vector<uint32_t> takeThumbnail() { std::lock_guard<std::mutex> l(g_thumbLock); return std::move(g_thumb); }

// ---- textures -----------------------------------------------------------------------------------------------
struct Tex { ComPtr<ID3D12Resource> res; uint64_t id; };
static std::map<std::string, Tex> g_tex;
uint64_t texture(const std::string& key, const std::vector<uint32_t>& px, int w, int h) {
    auto it = g_tex.find(key);
    if (it != g_tex.end()) return it->second.id;
    if ((int)px.size() != w * h) return 0;
    Tex t{};
    D3D12_HEAP_PROPERTIES def{D3D12_HEAP_TYPE_DEFAULT}, up{D3D12_HEAP_TYPE_UPLOAD};
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w;
    d.Height = h;
    d.DepthOrArraySize = d.MipLevels = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    if (FAILED(g_dev->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&t.res)))) return 0;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp;
    UINT64 size;
    g_dev->GetCopyableFootprints(&d, 0, 1, 0, &fp, nullptr, nullptr, &size);
    D3D12_RESOURCE_DESC b{};
    b.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    b.Width = size;
    b.Height = b.DepthOrArraySize = b.MipLevels = 1;
    b.SampleDesc.Count = 1;
    b.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> u;
    if (FAILED(g_dev->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &b, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&u)))) return 0;
    uint8_t* p;
    if (FAILED(u->Map(0, nullptr, (void**)&p))) return 0;
    for (int y = 0; y < h; y++) memcpy(p + size_t(y) * fp.Footprint.RowPitch, &px[size_t(y) * w], size_t(w) * 4);
    u->Unmap(0, nullptr);
    g_upAlloc->Reset();
    g_upList->Reset(g_upAlloc.Get(), nullptr);
    D3D12_TEXTURE_COPY_LOCATION dst{t.res.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX}, src{u.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    src.PlacedFootprint = fp;
    g_upList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    D3D12_RESOURCE_BARRIER x{};
    x.Transition = {t.res.Get(), 0, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE};
    g_upList->ResourceBarrier(1, &x);
    g_upList->Close();
    ID3D12CommandList* l = g_upList.Get();
    g_queue->ExecuteCommandLists(1, &l);
    g_queue->Signal(g_fence.Get(), ++g_fenceValue);
    waitFence(g_fenceValue);
    D3D12_CPU_DESCRIPTOR_HANDLE c;
    D3D12_GPU_DESCRIPTOR_HANDLE g;
    if (!allocSrv(&c, &g)) return 0;
    D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = d.Format;
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sv.Texture2D.MipLevels = 1;
    g_dev->CreateShaderResourceView(t.res.Get(), &sv, c);
    t.id = g.ptr;
    g_tex[key] = t;
    return t.id;
}

// ---- each present -------------------------------------------------------------------------------------------
static void frame(IDXGISwapChain* sc) {
    uint64_t number = ++presents;
    DXGI_SWAP_CHAIN_DESC d;
    if (FAILED(sc->GetDesc(&d))) return;
    ComPtr<IDXGISwapChain3> sc3;
    if (FAILED(sc->QueryInterface(IID_PPV_ARGS(&sc3)))) return;
    ComPtr<ID3D12Resource> back;
    if (FAILED(sc->GetBuffer(sc3->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&back)))) return;
    D3D12_RESOURCE_DESC bd = back->GetDesc();
    backW = (int)bd.Width;
    backH = (int)bd.Height;
    backFormat = bd.Format;
    if (!g_ready) { if (!setup(sc)) { logf("the overlay could not be set up"); g_broken = true; return; } g_ready = true; }
    if (g_uiFormat != (int)bd.Format) setupUiFormat(bd.Format);
    if (g_fontH != backH) { waitFence(g_fenceValue); ImGui_ImplDX12_InvalidateDeviceObjects(); buildFonts(); }

    int fi = g_frame++ % kFrames;
    waitFence(g_allocFence[fi]);
    drain(false);  // may wait for the export's encoder: no lock is held here
    g_alloc[fi]->Reset();
    g_list->Reset(g_alloc[fi].Get(), nullptr);

    if (g_capture && exporter::wantsFrame(number)) copyOut(back.Get(), number, false);
    else if (g_thumbWant == 1 && !ed::s.open) { g_thumbWant = 0; copyOut(back.Get(), number, true); }

    static double last = nowSec();
    double now = nowSec();
    float dt = std::clamp(float(now - last), 0.0001f, 0.25f);
    last = now;
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = {(float)backW, (float)backH};
    io.DeltaTime = dt;
    RECT rc{};
    GetClientRect(window, &rc);
    input::feed(rc.right > 0 ? backW / float(rc.right) : 1, rc.bottom > 0 ? backH / float(rc.bottom) : 1, dt);
    ImGui_ImplDX12_NewFrame();
    ImGui::NewFrame();
    { Lock l(g_lock); ed::draw(); }
    ImGui::Render();
    ImDrawData* dd = ImGui::GetDrawData();
    if (dd->TotalVtxCount > 0) {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += SIZE_T(fi) * g_rtvStep;
        g_dev->CreateRenderTargetView(back.Get(), nullptr, rtv);
        barrier(back.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        g_list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        ID3D12DescriptorHeap* hp = g_srvHeap.Get();
        g_list->SetDescriptorHeaps(1, &hp);
        ImGui_ImplDX12_RenderDrawData(dd, g_list.Get());
        barrier(back.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    }
    g_list->Close();
    ID3D12CommandList* l = g_list.Get();
    g_queue->ExecuteCommandLists(1, &l);
    g_queue->Signal(g_fence.Get(), ++g_fenceValue);
    g_allocFence[fi] = g_fenceValue;
}
static DWORD frameGuarded(IDXGISwapChain* sc) {
    __try { frame(sc); return 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return GetExceptionCode(); }
}
static void onPresent(IDXGISwapChain* sc) {
    if (g_broken) return;
    if (DWORD e = frameGuarded(sc)) { g_broken = true; logf("drawing faulted (0x%08X): the overlay is off", e); }
}
}  // namespace render
