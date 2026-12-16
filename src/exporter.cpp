// Rendering a project to a video file: the scene is stepped one picture at a time (whatever the game's frame rate), the
// finished back buffer of each step is read back, several steps are blended in linear light into one video frame
// (motion blur, the way Extended Video Export does it) and the frames are piped to FFmpeg.
#include "studio.h"
#include <condition_variable>
#include <deque>
#include <ppl.h>
#include <thread>

namespace exporter {
Settings cfg;
const char* const kContainers[6] = {"MP4", "MKV", "MOV", "WebM", "AVI", "PNG images"};
static const wchar_t* const kExt[6] = {L".mp4", L".mkv", L".mov", L".webm", L".avi", L""};
const char* const kCodecs[9] = {"H.264 (NVIDIA)", "H.265 (NVIDIA)", "AV1 (NVIDIA)", "H.264 (x264)", "H.265 (x265)", "VP9", "ProRes 422 HQ", "DNxHR HQ", "FFV1 (lossless)"};
const char* const kHeights[6] = {"Game resolution", "720p", "1080p", "1440p", "2160p (4K)", "4320p (8K)"};
static const int kHeightPx[6] = {0, 720, 1080, 1440, 2160, 4320};
const char* const kPresets[3] = {"Fast", "Balanced", "Best"};
const char* const kAudioCodecs[4] = {"AAC", "Opus", "FLAC", "PCM"};
const int kFps[8] = {24, 25, 30, 48, 50, 60, 90, 120};
const int kAudioRates[4] = {128, 192, 256, 320};
bool codecFits(int c, int v) {
    static const unsigned fits[6] = {0b000011111, 0b111111111, 0b011011011, 0b000100100, 0b100001001, 0b111111111};
    return fits[c] >> v & 1;
}

template <class F> static void fields(F f) {
    f(L"container", cfg.container, 0, 5); f(L"codec", cfg.codec, 0, 8); f(L"fps", cfg.fps, 0, 7); f(L"height", cfg.height, 0, 5);
    f(L"rate_mode", cfg.rateMode, 0, 2); f(L"preset", cfg.preset, 0, 2); f(L"bitrate", cfg.bitrate, 1, 800); f(L"quality", cfg.quality, 0, 51);
    f(L"samples", cfg.samples, 1, 64); f(L"audio_codec", cfg.audioCodec, 0, 3); f(L"audio_rate", cfg.audioRate, 0, 3);
}
static std::wstring ini() { return (dataDir() / L"config.ini").wstring(); }
void load() {
    fields([](const wchar_t* k, int& v, int lo, int hi) { v = std::clamp((int)GetPrivateProfileIntW(L"video", k, v, ini().c_str()), lo, hi); });
    cfg.shutter = std::clamp((int)GetPrivateProfileIntW(L"video", L"shutter_percent", 50, ini().c_str()), 1, 100) / 100.f;
    cfg.audio = GetPrivateProfileIntW(L"video", L"audio", 0, ini().c_str()) != 0;
}
void save() {
    auto put = [](const wchar_t* k, int v) { WritePrivateProfileStringW(L"video", k, std::to_wstring(v).c_str(), ini().c_str()); };
    fields([&](const wchar_t* k, int& v, int, int) { put(k, v); });
    put(L"shutter_percent", (int)std::lround(cfg.shutter * 100));
    put(L"audio", cfg.audio);
}

std::string findFfmpeg() {
    static std::string found;
    std::error_code ec;
    if (!g_cfg.ffmpeg.empty() && std::filesystem::is_regular_file(wide(g_cfg.ffmpeg), ec)) return g_cfg.ffmpeg;
    if (!found.empty()) return found;
    wchar_t b[MAX_PATH];
    std::vector<std::filesystem::path> t{dataDir() / L"ffmpeg.exe", dataDir().parent_path() / L"ffmpeg.exe"};
    if (SearchPathW(nullptr, L"ffmpeg.exe", nullptr, MAX_PATH, b, nullptr)) t.push_back(b);
    for (auto d : {L"C:\\Program Files\\FFmpeg\\ffmpeg.exe", L"C:\\Program Files\\FFmpeg\\bin\\ffmpeg.exe", L"C:\\ffmpeg\\bin\\ffmpeg.exe", L"C:\\ffmpeg\\ffmpeg.exe"}) t.push_back(d);
    for (auto& p : t) if (std::filesystem::is_regular_file(p, ec)) return found = utf8(p.wstring());
    return "";
}
double estimateMB(const Project& p) { return cfg.rateMode == 2 ? 0 : p.length() * cfg.bitrate / 8.0; }

// ---- state ------------------------------------------------------------------------------------------------
enum Stage { kIdle, kPrepare, kCalibrate, kWarm, kRender, kDrain, kClosing };
struct Tag { int frame, sub; float fade; int no; };  // no: the how many-th picture
struct Job { std::vector<uint8_t> px; int w = 0, h = 0, fmt = 0; Tag tag{}; bool end = false; };

static std::mutex g_m;  // everything below that both threads touch
static std::condition_variable g_cv;
static std::atomic<int> g_stage{kIdle};
static Progress g_prog;
static std::map<uint64_t, Tag> g_tags;  // present number -> what it shows
static std::deque<Job> g_jobs;
static std::vector<std::vector<uint8_t>> g_spare;
static std::atomic<bool> g_cancel{false}, g_workerDone{true}, g_workerFailed{false}, g_mixed{false};
static bool g_hasSound;
// calibration: how many presents after its tick a frame comes out
static std::map<uint64_t, float> g_change;  // present -> difference from the one before
static std::vector<uint8_t> g_lastSig;

// tick thread only
static Project g_p;
static Settings g_s;
static int64_t g_tick, g_offset, g_base;
static int g_stalls;  // while measuring
static int g_rest;    // ticks stood still on the picture to go on from
static int g_late;    // presents from a tick to its picture, measured
static int g_unsure;  // measured in vain, one after the other
static std::atomic<bool> g_probe{false};  // every present is looked at, none is taken
constexpr int kTurn = 10, kHeld = 16;  // measuring: the tick the camera turns at, and for how many
constexpr double kPrepareTime = 240;
static int g_frame, g_sub, g_entry, g_wait, g_drift, g_steady, g_tries, g_fast;
static int64_t g_lagWas;
static bool g_hold;
// Every picture is used once and in order. One is taken only as the next in line, and goes to the encoder only once the
// game is known not to have stood still before it was presented; after a stand still it goes on from the first that isn't.
static std::vector<std::pair<int, int>> g_issued;  // frame and sub of every picture asked for
static int g_got, g_sure;                          // taken, and known to be right (under g_m)
static int g_again, g_stuck;                       // ticks since something came; stand stills without any progress
static double g_since;
static uint64_t g_p0;
static int64_t g_t0;
static float g_lastV;

bool active() { return g_stage != kIdle; }
Progress progress() { std::lock_guard<std::mutex> l(g_m); return g_prog; }
static void stage(Stage s, const char* text) { std::lock_guard<std::mutex> l(g_m); g_stage = s; g_prog.stage = text; }
static void fail(const std::string& e) {
    logf("export: %s", e.c_str());
    { std::lock_guard<std::mutex> l(g_m); if (g_prog.error.empty()) g_prog.error = e; }
    g_cancel = true;
    g_cv.notify_all();
}
void cancel() { if (active()) fail("Cancelled"); }

// ---- the encoder --------------------------------------------------------------------------------------------
static std::wstring g_audioFile;
static std::filesystem::path g_out;

static std::wstring arguments(int w, int h, bool bgr) {
    const Settings& s = g_s;
    auto q = [](const std::wstring& x) { return L"\"" + x + L"\""; };
    std::wstring a = q(wide(findFfmpeg())) + L" -hide_banner -loglevel warning -y -f rawvideo -pix_fmt " + (bgr ? L"bgr0" : L"rgb0") + L" -video_size " +
                     std::to_wstring(w) + L"x" + std::to_wstring(h) + L" -framerate " + std::to_wstring(kFps[s.fps]) + L" -i pipe:0";
    bool sound = g_hasSound && s.container != 5;
    if (sound) a += L" -i " + q(g_audioFile) + L" -map 0:v -map 1:a";
    int hh = kHeightPx[s.height] ? kHeightPx[s.height] : h & ~1;
    if (s.container == 5) {
        if (hh != h) a += L" -vf scale=-2:" + std::to_wstring(hh) + L":flags=lanczos";
        return a + L" -pix_fmt rgb24 -compression_level 3 " + q((g_out / L"frame_%06d.png").wstring());
    }
    const wchar_t* pix = s.codec == 6 ? L"yuv422p10le" : s.codec == 7 ? L"yuv422p" : s.codec == 8 ? L"yuv444p" : L"yuv420p";
    a += L" -vf scale=-2:" + std::to_wstring(hh) + L":flags=lanczos+accurate_rnd+full_chroma_int:out_color_matrix=bt709:out_range=tv,format=" + pix +
         L" -color_primaries bt709 -color_trc bt709 -colorspace bt709 -color_range tv";
    std::wstring br = std::to_wstring(s.bitrate) + L"M", br2 = std::to_wstring(s.bitrate * 3 / 2 + 1) + L"M", buf = std::to_wstring(s.bitrate * 2) + L"M", cq = std::to_wstring(s.quality);
    static const wchar_t* const enc[9] = {L"h264_nvenc", L"hevc_nvenc", L"av1_nvenc", L"libx264", L"libx265", L"libvpx-vp9", L"prores_ks", L"dnxhd", L"ffv1"};
    a += std::wstring(L" -c:v ") + enc[s.codec];
    if (s.codec <= 2) {
        static const wchar_t* const pr[3] = {L"p3", L"p5", L"p7"};
        a += std::wstring(L" -preset ") + pr[s.preset] + L" -tune hq";
        if (s.rateMode == 2) a += L" -rc vbr -b:v 0 -cq " + cq;
        else if (s.rateMode == 1) a += L" -rc cbr -b:v " + br + L" -maxrate " + br + L" -bufsize " + buf;
        else a += L" -rc vbr -b:v " + br + L" -maxrate " + br2 + L" -bufsize " + buf;
    } else if (s.codec <= 4) {
        static const wchar_t* const pr[3] = {L"veryfast", L"medium", L"slow"};
        a += std::wstring(L" -preset ") + pr[s.preset];
        if (s.rateMode == 2) a += L" -crf " + cq;
        else if (s.rateMode == 1) a += L" -b:v " + br + L" -minrate " + br + L" -maxrate " + br + L" -bufsize " + buf;
        else a += L" -b:v " + br + L" -maxrate " + br2 + L" -bufsize " + buf;
    } else if (s.codec == 5) {
        static const wchar_t* const pr[3] = {L"5", L"3", L"1"};
        a += std::wstring(L" -row-mt 1 -deadline good -cpu-used ") + pr[s.preset] + (s.rateMode == 2 ? L" -b:v 0 -crf " + cq : L" -b:v " + br);
    } else if (s.codec == 6) a += L" -profile:v 3 -vendor apl0";
    else if (s.codec == 7) a += L" -profile:v dnxhr_hq";
    else a += L" -level 3 -g 1 -slices 16";
    if ((s.codec == 1 || s.codec == 4) && s.container != 1) a += L" -tag:v hvc1";
    if (sound) {
        int c = s.container == 3 ? 1 : s.container == 4 ? 3 : s.container == 0 && s.audioCodec == 3 ? 0 : s.container == 2 && (s.audioCodec == 1 || s.audioCodec == 2) ? 0 : s.audioCodec;
        static const wchar_t* const ac[4] = {L"aac", L"libopus", L"flac", L"pcm_s16le"};
        a += std::wstring(L" -c:a ") + ac[c];
        if (c < 2) a += L" -b:a " + std::to_wstring(kAudioRates[s.audioRate]) + L"k";
    }
    if (s.container == 0 || s.container == 2) a += L" -movflags +faststart";
    return a + L" " + q(g_out.wstring());
}

struct Encoder {
    PROCESS_INFORMATION pi{};
    HANDLE in = nullptr;
    bool open(const std::wstring& cmd) {
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
        HANDLE rd;
        if (!CreatePipe(&rd, &in, &sa, 16 << 20)) return false;
        SetHandleInformation(in, HANDLE_FLAG_INHERIT, 0);
        HANDLE log = CreateFileW((dataDir() / L"ffmpeg.log").c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, 0, nullptr);
        // only these two handles go to FFmpeg, none of the game's
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof si;
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = rd;
        si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = log;
        HANDLE pass[2] = {rd, log};
        SIZE_T n = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &n);
        std::vector<uint8_t> mem(n);
        si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)mem.data();
        InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &n);
        UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, pass, sizeof pass, nullptr, nullptr);
        std::wstring c = cmd;
        BOOL ok = CreateProcessW(nullptr, c.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT | BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &si.StartupInfo, &pi);
        DWORD e = GetLastError();
        DeleteProcThreadAttributeList(si.lpAttributeList);
        CloseHandle(rd);
        CloseHandle(log);
        if (!ok) { CloseHandle(in); in = nullptr; logf("FFmpeg did not start (%lu)", e); }
        return ok;
    }
    bool write(const uint8_t* p, size_t n) {
        while (n) {
            DWORD w = 0;
            if (!WriteFile(in, p, (DWORD)std::min<size_t>(n, 4 << 20), &w, nullptr)) return false;
            p += w;
            n -= w;
        }
        return true;
    }
    int close(bool kill) {
        if (in) CloseHandle(in);
        in = nullptr;
        if (!pi.hProcess) return -1;
        if (kill && WaitForSingleObject(pi.hProcess, 5000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD c = 1;
        GetExitCodeProcess(pi.hProcess, &c);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        pi = {};
        return (int)c;
    }
};
static std::string ffmpegSays() {
    FILE* f = _wfopen((dataDir() / L"ffmpeg.log").c_str(), L"rb");
    if (!f) return "";
    char b[600] = {};
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, std::max(0L, n - 500), SEEK_SET);
    fread(b, 1, 500, f);
    fclose(f);
    return b;
}

// ---- blending -------------------------------------------------------------------------------------------------
struct Luts {
    uint16_t lin[256];
    uint8_t srgb[65536];
    float pq[1024];
    Luts() {
        for (int i = 0; i < 256; i++) { double c = i / 255.0; lin[i] = (uint16_t)std::lround((c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4)) * 65535); }
        for (int i = 0; i < 65536; i++) { double c = i / 65535.0; srgb[i] = (uint8_t)std::lround(std::clamp(c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055, 0.0, 1.0) * 255); }
        for (int i = 0; i < 1024; i++) {
            double p = std::pow(i / 1023.0, 1 / 78.84375), n = std::max(0.0, p - 0.8359375) / (18.8515625 - 18.6875 * p);
            pq[i] = float(std::pow(n, 1 / 0.1593017578125) * 10000 / 203);  // 1 = HDR reference white
        }
    }
};
static const Luts& luts() { static Luts l; return l; }
static void addPicture(std::vector<uint32_t>& acc, const Job& j) {  // acc: 3 x 32 bit linear per pixel
    const Luts& L = luts();
    concurrency::parallel_for(0, j.h, [&](int y) {
        const uint8_t* s = &j.px[size_t(y) * j.w * 4];
        uint32_t* d = &acc[size_t(y) * j.w * 3];
        if (j.fmt == 24)  // HDR10: to SDR, bright parts rolled off
            for (int x = 0; x < j.w; x++, s += 4, d += 3) {
                uint32_t p;
                memcpy(&p, s, 4);
                float r = L.pq[p & 1023], g = L.pq[p >> 10 & 1023], b = L.pq[p >> 20 & 1023];
                float c[3] = {1.6605f * r - 0.5876f * g - 0.0728f * b, -0.1246f * r + 1.1329f * g - 0.0083f * b, -0.0182f * r - 0.1006f * g + 1.1187f * b};
                for (int i = 0; i < 3; i++) {
                    float v = std::max(0.f, c[i]);
                    if (v > 0.75f) v = 0.75f + 0.25f * (1 - std::exp(-(v - 0.75f) / 0.25f));
                    d[i] += uint32_t(v * 65535);
                }
            }
        else
            for (int x = 0; x < j.w; x++, s += 4, d += 3) { d[0] += L.lin[s[0]]; d[1] += L.lin[s[1]]; d[2] += L.lin[s[2]]; }
    });
}
static void finish(const std::vector<uint32_t>& acc, int n, float fade, int w, int h, std::vector<uint8_t>& out) {
    const Luts& L = luts();
    out.resize(size_t(w) * h * 4);
    float k = fade / std::max(1, n);
    concurrency::parallel_for(0, h, [&](int y) {
        const uint32_t* s = &acc[size_t(y) * w * 3];
        uint8_t* d = &out[size_t(y) * w * 4];
        for (int x = 0; x < w; x++, s += 3, d += 4) {
            for (int i = 0; i < 3; i++) d[i] = L.srgb[std::min(65535, int(s[i] * k + 0.5f))];
            d[3] = 255;
        }
    });
}

static void worker() {
    SetThreadDescription(GetCurrentThread(), L"RockstarEditor export");
    Encoder enc;
    std::vector<uint32_t> acc;
    std::vector<uint8_t> pic;
    int n = 0, w = 0, h = 0, cur = -1, written = 0;
    float fade = 1;
    bool bad = false;
    auto flush = [&] {
        if (cur < 0 || n == 0 || bad) return;
        finish(acc, n, fade, w, h, pic);
        if (!enc.write(pic.data(), pic.size())) { bad = true; fail("FFmpeg stopped: " + ffmpegSays()); return; }
        written++;
        std::lock_guard<std::mutex> l(g_m);
        g_prog.frame = written;
    };
    for (;;) {
        Job j;
        {
            std::unique_lock<std::mutex> l(g_m);
            g_cv.wait(l, [] { return g_cancel || (!g_jobs.empty() && (g_jobs.front().end || g_jobs.front().tag.no < g_sure)); });
            if (g_cancel) break;
            j = std::move(g_jobs.front());
            g_jobs.pop_front();
        }
        g_cv.notify_all();
        if (j.end) { flush(); break; }
        if (!w) {
            w = j.w;
            h = j.h;
            std::wstring cmd = arguments(w, h, j.fmt == 87 || j.fmt == 91);
            logf("export: %dx%d format %d; %s", w, h, j.fmt, utf8(cmd).c_str());
            if (!enc.open(cmd)) { fail("FFmpeg could not be started"); break; }
        }
        if (j.w != w || j.h != h) { fail("The game's resolution changed while rendering"); break; }
        if (j.tag.frame != cur) {
            flush();
            cur = j.tag.frame;
            n = 0;
            acc.assign(size_t(w) * h * 3, 0);
        }
        addPicture(acc, j);
        n++;
        fade = j.tag.fade;
        std::lock_guard<std::mutex> l(g_m);
        if (g_spare.size() < 8) g_spare.push_back(std::move(j.px));
    }
    int code = enc.pi.hProcess ? enc.close(g_cancel) : -1;
    {
        std::lock_guard<std::mutex> l(g_m);
        if (g_prog.error.empty() && (code != 0 || written == 0)) g_prog.error = code ? "FFmpeg failed: " + ffmpegSays() : "No pictures were rendered";
        g_prog.ok = g_prog.error.empty();
        g_prog.stage = g_prog.ok ? "Done" : "Failed";
        g_prog.done = true;
        g_jobs.clear();
        g_spare.clear();
    }
    std::error_code ec;
    if (!g_prog.ok && g_s.container != 5) std::filesystem::remove(g_out, ec);
    if (!g_audioFile.empty()) std::filesystem::remove(g_audioFile, ec);
    logf("export ended: %s, %d frames of %d, exit code %d", g_prog.ok ? "ok" : g_prog.error.c_str(), written, g_prog.frames, code);
    g_workerDone = true;
}

// ---- from the present thread --------------------------------------------------------------------------------
bool wantsFrame(uint64_t p) {
    int s = g_stage;
    if (s == kCalibrate || g_probe) return true;
    if (s != kRender && s != kDrain && s != kWarm) return false;
    std::lock_guard<std::mutex> l(g_m);
    return g_tags.count(p) != 0;
}
void onFrame(const uint8_t* px, uint32_t pitch, int w, int h, int fmt, uint64_t present) {
    if (g_stage == kCalibrate || g_probe) {
        std::vector<uint8_t> sig(64 * 36);
        for (int y = 0; y < 36; y++)
            for (int x = 0; x < 64; x++) {
                uint32_t p;
                memcpy(&p, px + size_t((2 * y + 1) * h / 72) * pitch + size_t((2 * x + 1) * w / 128) * 4, 4);
                sig[y * 64 + x] = fmt == 24 ? uint8_t(p >> 12) : uint8_t(p >> 8);
            }
        float d = 0;
        std::lock_guard<std::mutex> l(g_m);
        if (g_lastSig.size() == sig.size()) for (size_t i = 0; i < sig.size(); i++) d += std::abs(int(sig[i]) - g_lastSig[i]);
        g_change[present] = d / sig.size();
        g_lastSig = std::move(sig);
        return;
    }
    Job j;
    {
        std::unique_lock<std::mutex> l(g_m);
        auto t = g_tags.find(present);
        if (t == g_tags.end() || g_cancel) return;
        j.tag = t->second;
        g_tags.erase(t);
        if (j.tag.no != g_got) return;  // one before it is missing: both come again
        if (!g_spare.empty()) { j.px = std::move(g_spare.back()); g_spare.pop_back(); }
    }
    j.w = w;
    j.h = h;
    j.fmt = fmt;
    j.px.resize(size_t(w) * h * 4);
    if (pitch == uint32_t(w) * 4) memcpy(j.px.data(), px, j.px.size());
    else for (int y = 0; y < h; y++) memcpy(&j.px[size_t(y) * w * 4], px + size_t(y) * pitch, size_t(w) * 4);
    {
        std::lock_guard<std::mutex> l(g_m);
        if (j.tag.no != g_got || g_jobs.size() >= 32) return;
        g_got++;
        g_jobs.push_back(std::move(j));
    }
    g_cv.notify_all();
}

// ---- from the game tick ---------------------------------------------------------------------------------------
void start(const Project& p) {
    if (active() || !g_workerDone) return;
    Progress pr;
    pr.started = nowSec();
    g_p = p;
    g_s = cfg;
    if (!codecFits(g_s.container, g_s.codec)) for (int i = 0; i < 9; i++) if (codecFits(g_s.container, i)) { g_s.codec = i; break; }
    pr.frames = (int)std::floor(p.length() * kFps[g_s.fps] + 0.001f);
    if (findFfmpeg().empty()) pr.error = "FFmpeg was not found. Put ffmpeg.exe in the mod's RockstarEditor folder.";
    else if (pr.frames < 1) pr.error = "The project is empty";
    if (!pr.error.empty()) { pr.done = true; std::lock_guard<std::mutex> l(g_m); g_prog = pr; return; }
    std::string name = safeName(g_s.name.empty() ? p.name : g_s.name);
    std::error_code ec;
    g_out = videosDir() / (wide(name) + kExt[g_s.container]);
    for (int i = 2; std::filesystem::exists(g_out, ec); i++) g_out = videosDir() / (wide(name + " " + std::to_string(i)) + kExt[g_s.container]);
    if (g_s.container == 5) std::filesystem::create_directories(g_out, ec);
    pr.file = utf8(g_out.wstring());
    {
        std::lock_guard<std::mutex> l(g_m);
        g_prog = pr;
        g_tags.clear();
        g_jobs.clear();
        g_change.clear();
        g_lastSig.clear();
        g_issued.clear();
        g_got = g_sure = 0;
    }
    g_again = g_stuck = 0;
    g_cancel = false;
    g_hasSound = false;
    g_mixed = false;
    g_audioFile.clear();
    std::thread([pr = g_p, want = g_s.audio] {
        auto f = dataDir() / L"mix.wav";
        g_hasSound = want && audio::mixProject(pr, f);
        if (g_hasSound) g_audioFile = f.wstring();
        g_mixed = true;
    }).detach();
    g_frame = g_sub = g_wait = g_drift = g_steady = g_tries = g_fast = g_stalls = g_rest = g_unsure = 0;
    g_probe = false;
    g_hold = false;
    g_entry = -1;
    g_lastV = 0;
    g_since = nowSec();
    audio::stop();
    stage(kPrepare, "Preparing");
    logf("export of \"%s\": %d frames at %d fps, %d samples, shutter %.0f%%", p.name.c_str(), pr.frames, kFps[g_s.fps], g_s.samples, g_s.shutter * 100);
}

static bool sceneAt(float v, float scale, CamPose* out = nullptr, bool flash = false, float* fade = nullptr) {
    int e;
    float in;
    if (!g_p.find(v, e, in)) return false;
    bool failed = false;
    auto c = ed::clip(g_p.entries[e].clip, &failed);
    if (failed) { fail("A clip of the project is missing: " + g_p.entries[e].name); return false; }
    if (!c) { scene::idle(); return false; }
    float t = g_p.entries[e].clipTime(in);
    CamPose cam = evalCamera(g_p.entries[e], *c, t, v);
    // little enough that the game has nothing new to load for it: that would make it stand still
    if (flash) { cam.rot = mul(cam.rot, quatFromEuler({0.1f, 0, 0.2f})); cam.fov *= 0.9f; }
    scene::show(c, t, cam, scale);
    if (out) *out = cam;
    if (fade) *fade = g_p.entries[e].fadeAt(in);
    g_entry = e;
    return true;
}

// The camera was turned at tick g_t0 + turn for "held" ticks: the present that shows it, counted from g_p0.
static bool shownAt(int turn, int held, int64_t& at0) {
    int64_t at[2] = {};
    float most[2] = {}, usual = 0;
    {
        std::lock_guard<std::mutex> l(g_m);
        for (auto& c : g_change) {
            int64_t d = (int64_t)c.first - (int64_t)g_p0;
            int i = d < turn - 2 ? -1 : d < turn + held ? 0 : d < turn + 2 * held ? 1 : -1;
            if (i < 0) { if (d > 3 && d < turn - 2) usual = std::max(usual, c.second); }
            else if (c.second > most[i]) { most[i] = c.second; at[i] = d; }
        }
    }
    at0 = at[0];
    bool sure = most[0] > 0.3f && most[0] > usual * 2 && at[1] - at[0] == held;
    if (!sure || g_stage == kCalibrate) logf("export: a tick shows %lld presents later, back %lld (change %.1f and %.1f, usual %.1f)%s", (long long)at[0] - turn, (long long)at[1] - turn - held, most[0], most[1], usual, sure ? "" : ": not sure");
    return sure;
}

std::atomic<bool> alertKey{false};
bool tick(float dt) {
    int s = g_stage;
    alertKey = s >= kPrepare && s <= kRender && std::fmod(nowSec(), 0.5) < 0.15;
    if (s == kIdle) return false;
    g_tick++;
    // Presents against ticks. The game's logic can stand still for a while (loading) as pictures go on being presented, so
    // this jumps now and then; pictures are only matched while it is steady.
    int64_t lag = (int64_t)render::presents.load() - g_tick;
    if (std::abs(lag - g_lagWas) <= 1) g_steady++;
    else { g_steady = 0; g_lagWas = lag; }
    if (g_cancel) {
        if (g_workerDone) {  // the worker was never started
            std::lock_guard<std::mutex> l(g_m);
            g_prog.done = true;
            g_prog.stage = "Failed";
            g_stage = kIdle;
        }
        g_cv.notify_all();
        render::setCapture(false);
        if (g_workerDone) g_stage = kIdle;
        scene::idle();
        return true;
    }
    const float fps = (float)kFps[g_s.fps];
    switch (s) {
    case kPrepare:  // clips loaded, the first picture's world in place
        if (++g_wait % 60 == 0) {  // frame generation: more presents than ticks all the time
            int64_t now = render::presents;
            double ratio = double(now - (int64_t)g_p0) / 60;
            g_p0 = now;
            g_fast = g_wait > 60 && ratio > 1.6 ? g_fast + 1 : 0;
            if (g_fast >= 4) { fail("Frame generation is on: turn it off in vodka's settings (F10) while exporting"); break; }
        }
        if (sceneAt(0, 0.001f) && g_mixed && scene::settled() && nowSec() - g_since > 4 && g_steady > 15) {
            g_wait = 0;
            g_t0 = g_tick;
            g_p0 = render::presents;
            { std::lock_guard<std::mutex> l(g_m); g_change.clear(); g_lastSig.clear(); }
            render::setCapture(true);
            stage(kCalibrate, "Measuring");
        } else if (nowSec() - g_since > kPrepareTime) fail(g_stalls > 3 ? "The game stutters too much to export: try a lower resolution or graphics setting" : "The clips could not be put on stage");
        break;
    case kCalibrate: {  // turn the camera for a moment and see in which present that shows
        g_wait++;
        sceneAt(0, 0.001f, nullptr, g_wait >= kTurn && g_wait < kTurn + kHeld);
        auto again = [&] { g_tries++; g_wait = 0; g_p0 = render::presents; render::setCapture(false); stage(kPrepare, "Preparing"); };
        if (g_steady < g_wait) { logf("export: the game stood still while measuring (tick %d), again", g_wait); g_tries--; g_stalls++; again(); break; }
        if (g_wait < kTurn + 2 * kHeld + 2) break;
        int64_t at = 0;
        bool sure = shownAt(kTurn, kHeld, at);
        if (!sure && g_tries < 4) { again(); break; }
        g_offset = sure ? (int64_t)g_p0 + at - (g_t0 + kTurn) : lag + 2;
        g_late = sure ? std::clamp(int(at - kTurn), 0, 16) : 4;
        g_base = lag;
        g_wait = 0;
        g_since = nowSec();
        g_workerDone = false;
        std::thread(worker).detach();
        g_entry = 0;
        stage(kWarm, "Rendering");
        break;
    }
    case kWarm:  // a clip begins: let the world, the streaming and the upscaler's history settle on its first picture
        g_wait++;
        if (sceneAt(g_lastV = g_frame / fps, 0.001f) && scene::settled() && scene::complete() && g_wait > 45 && g_steady > 30 && nowSec() - g_since > 1.5) { g_hold = true; g_rest = g_drift = 0; stage(kRender, "Rendering"); }
        else if (nowSec() - g_since > 120) fail("A clip could not be put on stage");
        break;
    case kRender: {
        if (std::abs(lag - g_base) > 1) g_hold = true;
        if (lag != g_base) g_drift++;
        else g_drift = 0;
        size_t behind;
        {
            std::lock_guard<std::mutex> l(g_m);
            int sure = g_sure;
            if (lag == g_base && !g_hold) {  // in step: what was presented until now is what it was meant to be
                sure = g_tags.empty() ? (int)g_issued.size() : g_tags.begin()->second.no;
                sure = std::max(g_sure, std::min(sure, g_got));
            }
            g_again = sure > g_sure || g_issued.size() == (size_t)g_sure ? 0 : g_again + 1;
            if (sure > g_sure) g_stuck = 0;
            g_sure = sure;
            behind = g_jobs.size();
        }
        g_cv.notify_all();
        if (g_hold || g_drift >= 8 || g_again > 90) {  // out of step: stand still until it is steady, then go on from the first picture that isn't sure
            g_hold = true;
            g_again = 0;
            // Back to the moment it will go on from, and a while there: the game still shows the later one, and its upscaler
            // remembers it.
            std::pair<int, int> next{g_frame, g_sub};
            { std::lock_guard<std::mutex> l(g_m); if ((size_t)g_sure < g_issued.size()) next = {g_issued[g_sure].first, g_issued[g_sure].second}; }
            if (next.first < progress().frames) g_lastV = (next.first + (g_s.samples > 1 ? g_s.shutter * next.second / g_s.samples : 0)) / fps;
            // Which present shows which tick is measured anew, by turning the camera a little: presents against ticks don't
            // tell, as more pictures may be waiting in line than before.
            const int turn = 8, held = std::max(6, g_late + 4), all = turn + held + std::max(12, g_late + 4);
            if (g_rest && g_steady < g_rest) { g_rest = 0; g_probe = false; }
            if (!g_rest) {
                sceneAt(g_lastV, 0.001f);
                if (g_steady < 5) break;
                g_rest = 1;
                g_t0 = g_tick;
                g_p0 = render::presents;
                { std::lock_guard<std::mutex> l(g_m); g_change.clear(); g_lastSig.clear(); g_tags.clear(); }
                g_probe = true;
                break;
            }
            sceneAt(g_lastV, 0.001f, nullptr, g_rest >= turn && g_rest < turn + held);
            if (g_rest++ < all) break;
            g_rest = 0;
            g_probe = false;
            int64_t at = 0;
            if (shownAt(turn, held, at)) {
                g_offset = (int64_t)g_p0 + at - (g_t0 + turn);
                g_late = std::clamp(int(at - turn), 0, 16);
                g_unsure = 0;
            } else if (++g_unsure < 4) break;
            else { g_offset += lag - g_base; g_unsure = 0; }  // nothing to see there: the best guess
            g_base = lag;
            g_drift = 0;
            g_hold = false;
            std::lock_guard<std::mutex> l(g_m);
            int lost = (int)g_issued.size() - g_sure;
            if (lost) { g_frame = g_issued[g_sure].first; g_sub = g_issued[g_sure].second; g_issued.resize(g_sure); }
            g_tags.clear();
            while (!g_jobs.empty() && g_jobs.back().tag.no >= g_sure) g_jobs.pop_back();
            g_got = g_sure;
            if (lost) logf("export: the game stood still; in step again at frame %d, %d pictures taken anew", g_frame, lost);
            if (++g_stuck > 100) fail("The game keeps standing still: no picture can be taken");
            break;
        }
        if (behind >= 5) { sceneAt(g_lastV, 0.001f); break; }  // the encoder is behind: the scene waits for it
        Progress p = progress();
        bool all = (size_t)g_sure == g_issued.size();
        if (g_frame >= p.frames) {
            sceneAt(g_lastV, 0.001f);
            if (all) { g_since = nowSec(); stage(kDrain, "Finishing"); }
            break;
        }
        float v = (g_frame + (g_s.samples > 1 ? g_s.shutter * g_sub / g_s.samples : 0)) / fps;
        int e;
        float in;
        if (g_p.find(v, e, in) && e != g_entry) {
            if (g_sub) { g_frame++; g_sub = 0; break; }  // no blur across a cut
            if (!all) { sceneAt(g_lastV, 0.001f); break; }  // nothing of the clip before needs to come again
            g_entry = e;
            g_wait = 0;
            g_since = nowSec();
            stage(kWarm, "Rendering");
            sceneAt(v, 0.001f);
            break;
        }
        // whatever is about to be in the picture must be there, dressed and in full detail
        if (!scene::complete()) { sceneAt(g_lastV, 0.001f); break; }
        float fade = 1;
        float scale = dt > 0 ? std::max(0.f, v - g_lastV) / dt : 0;
        if (!sceneAt(v, scale, nullptr, false, &fade)) break;
        g_lastV = v;
        {
            std::lock_guard<std::mutex> l(g_m);
            g_tags[uint64_t(g_tick + g_offset)] = {g_frame, g_sub, fade, (int)g_issued.size()};
            g_issued.push_back({g_frame, g_sub});
        }
        if (++g_sub >= g_s.samples) { g_sub = 0; g_frame++; }
        break;
    }
    case kDrain:
        sceneAt(g_lastV, 0.001f);
        render::setCapture(false);
        { std::lock_guard<std::mutex> l(g_m); Job j; j.end = true; g_jobs.push_back(std::move(j)); }
        g_cv.notify_all();
        stage(kClosing, "Finishing");
        break;
    case kClosing:
        scene::idle();
        if (g_workerDone) g_stage = kIdle;
        break;
    }
    return true;
}
}  // namespace exporter
