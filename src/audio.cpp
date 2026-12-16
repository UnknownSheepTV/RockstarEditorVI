// The game's sound: recorded with a clip (Windows process loopback), played along in the preview, mixed for export.
#include "studio.h"
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <mmdeviceapi.h>
#include <wrl/implements.h>
#include <xaudio2.h>
#include <thread>
using namespace Microsoft::WRL;

namespace audio {
static std::thread g_thread;
static std::atomic<bool> g_run{false};
static Pcm g_pcm;

struct Activated : RuntimeClass<RuntimeClassFlags<ClassicCom>, FtmBase, IActivateAudioInterfaceCompletionHandler> {
    HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ComPtr<IAudioClient> client;
    ~Activated() { CloseHandle(done); }
    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* op) override {
        HRESULT hr = E_FAIL;
        ComPtr<IUnknown> u;
        if (SUCCEEDED(op->GetActivateResult(&hr, &u)) && SUCCEEDED(hr)) u.As(&client);
        SetEvent(done);
        return S_OK;
    }
};

static void captureThread() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    AUDIOCLIENT_ACTIVATION_PARAMS ap{};
    ap.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    ap.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
    ap.ProcessLoopbackParams.TargetProcessId = GetCurrentProcessId();
    PROPVARIANT pv{};
    pv.vt = VT_BLOB;
    pv.blob.cbSize = sizeof ap;
    pv.blob.pBlobData = (BYTE*)&ap;
    auto h = Make<Activated>();
    ComPtr<IActivateAudioInterfaceAsyncOperation> op;
    HRESULT hr = ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient), &pv, h.Get(), &op);
    if (SUCCEEDED(hr)) WaitForSingleObject(h->done, 5000);
    WAVEFORMATEX f{WAVE_FORMAT_PCM, 2, 48000, 48000 * 4, 4, 16, 0};
    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ComPtr<IAudioCaptureClient> cap;
    if (h->client) {
        hr = h->client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 2000000, 0, &f, nullptr);
        if (SUCCEEDED(hr)) hr = h->client->SetEventHandle(ev);
        if (SUCCEEDED(hr)) hr = h->client->GetService(IID_PPV_ARGS(&cap));
        if (SUCCEEDED(hr)) hr = h->client->Start();
    } else if (SUCCEEDED(hr)) hr = E_FAIL;
    if (SUCCEEDED(hr)) {
        g_pcm.start = nowSec();
        while (g_run) {
            WaitForSingleObject(ev, 100);
            UINT32 n = 0;
            // nothing is delivered while the game is silent: keep step with the clock
            size_t due = size_t((nowSec() - g_pcm.start - 0.15) * g_pcm.rate) * 2;
            while (SUCCEEDED(cap->GetNextPacketSize(&n)) && n) {
                BYTE* d;
                DWORD fl;
                if (FAILED(cap->GetBuffer(&d, &n, &fl, nullptr, nullptr))) break;
                size_t at = g_pcm.samples.size();
                g_pcm.samples.resize(at + size_t(n) * 2);
                if (!(fl & AUDCLNT_BUFFERFLAGS_SILENT)) memcpy(&g_pcm.samples[at], d, size_t(n) * 4);
                cap->ReleaseBuffer(n);
            }
            if (nowSec() - g_pcm.start > 0.3 && g_pcm.samples.size() + 9600 < due) g_pcm.samples.resize(due);
        }
        h->client->Stop();
        logf("sound: %.1f s recorded", g_pcm.samples.size() / 2.0 / g_pcm.rate);
    } else logf("the game's sound can't be recorded (0x%08X)", hr);
    CloseHandle(ev);
    CoUninitialize();
}
void startCapture() {
    if (g_thread.joinable()) return;
    g_pcm = {};
    g_run = true;
    g_thread = std::thread(captureThread);
}
Pcm stopCapture() {
    if (!g_thread.joinable()) return {};
    g_run = false;
    g_thread.join();
    return std::move(g_pcm);
}
void removeCuts(Pcm& p, const std::vector<Cut>& cuts) {
    for (size_t i = cuts.size(); i-- > 0;) {
        auto at = [&](double t) { return std::min(p.samples.size(), size_t(std::max(0.0, t - p.start) * p.rate) * 2); };
        size_t a = at(cuts[i].from), b = at(cuts[i].to);
        if (b > a) p.samples.erase(p.samples.begin() + a, p.samples.begin() + b);
    }
}

// ---- WAV ----------------------------------------------------------------------------------------------------
bool saveWav(const std::filesystem::path& f, const Pcm& p) {
    FILE* o = _wfopen(f.c_str(), L"wb");
    if (!o) return false;
    uint32_t n = uint32_t(p.samples.size() * 2);
    struct { char r[4]; uint32_t s; char w[8]; uint32_t fs; uint16_t tag, ch; uint32_t rate, bps; uint16_t al, bits; char d[4]; uint32_t ds; } h{
        {'R', 'I', 'F', 'F'}, 36 + n, {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '}, 16, 1, 2, (uint32_t)p.rate, (uint32_t)p.rate * 4, 4, 16, {'d', 'a', 't', 'a'}, n};
    bool ok = fwrite(&h, 44, 1, o) == 1 && fwrite(p.samples.data(), 2, p.samples.size(), o) == p.samples.size();
    return fclose(o) == 0 && ok;
}
bool loadWav(const std::filesystem::path& f, Pcm& p) {
    FILE* i = _wfopen(f.c_str(), L"rb");
    if (!i) return false;
    uint8_t h[44];
    bool ok = fread(h, 44, 1, i) == 1 && !memcmp(h, "RIFF", 4) && !memcmp(h + 36, "data", 4);
    if (ok) {
        uint32_t n;
        memcpy(&p.rate, h + 24, 4);
        memcpy(&n, h + 40, 4);
        p.samples.resize(n / 2);
        p.samples.resize(fread(p.samples.data(), 2, p.samples.size(), i) & ~size_t(1));
    }
    fclose(i);
    return ok && p.rate > 0;
}

bool mixProject(const Project& pr, const std::filesystem::path& out) {
    Pcm o;
    o.samples.resize(size_t(pr.length() * o.rate + 1) * 2);
    double base = 0;
    bool any = false;
    for (auto& e : pr.entries) {
        Pcm in;
        float len = e.length();
        if (e.volume > 0 && loadWav(clipsDir() / (wide(e.clip) + L".wav"), in)) {
            any = true;
            size_t n = size_t(len * o.rate), first = size_t(base * o.rate), have = in.samples.size() / 2;
            float edge = 0.01f;  // no click at a cut
            double t = 0, v0 = 0, speed = 1;
            for (size_t i = 0; i < n && (first + i) * 2 + 1 < o.samples.size(); i++) {
                double v = double(i) / o.rate;
                if (i % 480 == 0) { v0 = v; t = e.clipTime((float)v); speed = e.speedAt((float)t); }
                double s = (t + (v - v0) * speed) * in.rate;
                size_t k = (size_t)s;
                if (k + 1 >= have) continue;
                float f = float(s - k), g = e.volume * e.fadeAt((float)v) * std::min({1.f, float(v) / edge, float(len - v) / edge});
                for (int c = 0; c < 2; c++)
                    o.samples[(first + i) * 2 + c] = (int16_t)std::clamp(lerp(in.samples[k * 2 + c], in.samples[k * 2 + 2 + c], f) * g, -32768.f, 32767.f);
            }
        }
        base += len;
    }
    return any && saveWav(out, o);
}

// ---- preview ------------------------------------------------------------------------------------------------
static ComPtr<IXAudio2> g_xa;
static IXAudio2MasteringVoice* g_master;
static IXAudio2SourceVoice* g_voice;
static std::string g_loaded;
static Pcm g_play;
void stop() {
    if (!g_voice) return;
    g_voice->DestroyVoice();
    g_voice = nullptr;
}
void play(const std::string& clip, float from, float speed, float volume) {
    stop();
    if (!g_xa) {
        if (FAILED(XAudio2Create(&g_xa)) || FAILED(g_xa->CreateMasteringVoice(&g_master))) { g_xa.Reset(); return; }
    }
    if (g_loaded != clip) { g_play = {}; g_loaded = clip; loadWav(clipsDir() / (wide(clip) + L".wav"), g_play); }
    size_t at = size_t(std::max(0.f, from) * g_play.rate), have = g_play.samples.size() / 2;
    if (at + 100 >= have) return;
    WAVEFORMATEX f{WAVE_FORMAT_PCM, 2, (DWORD)g_play.rate, (DWORD)g_play.rate * 4, 4, 16, 0};
    if (FAILED(g_xa->CreateSourceVoice(&g_voice, &f, 0, 4.f))) { g_voice = nullptr; return; }
    XAUDIO2_BUFFER b{};
    b.Flags = XAUDIO2_END_OF_STREAM;
    b.AudioBytes = UINT32((have - at) * 4);
    b.pAudioData = (const BYTE*)&g_play.samples[at * 2];
    g_voice->SubmitSourceBuffer(&b);
    g_voice->SetFrequencyRatio(std::clamp(speed, 0.05f, 4.f));
    g_voice->SetVolume(volume);
    g_voice->Start();
}
}  // namespace audio
