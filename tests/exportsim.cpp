// The exporter against a made-up game: a "tick" sets a scene, the picture of it is presented some frames later. Runs the
// real FFmpeg. exportsim <latency> <container> <codec> <samples> <drift at tick, 0 none, from 1000 counted from when it renders, below 0: stands still every that many ticks> <ms per frame>
#include "studio.h"
#include <thread>
#include <deque>

struct Pic { float t = 0, fov = 50; };
static Pic g_now;
static std::shared_ptr<Clip> g_clip;
std::atomic<bool> scene::hideHud;
void scene::show(const std::shared_ptr<Clip>&, float t, const CamPose& c, float) { g_now = {t, c.fov}; }
void scene::idle() {}
bool scene::settled() { return true; }
bool scene::complete() { static int n; return ++n % 50 != 0; }
std::shared_ptr<Clip> ed::clip(const std::string&, bool*) { return g_clip; }
void audio::stop() {}
bool audio::mixProject(const Project& p, const std::filesystem::path& f) {  // one second of silence, one of tone
    int n = int(p.length() * 48000);
    std::vector<int16_t> s(size_t(n) * 2);
    for (int i = 48000; i < n; i++) s[i * 2] = s[i * 2 + 1] = int16_t(8000 * std::sin(i * 0.06));
    FILE* o = _wfopen(f.c_str(), L"wb");
    uint32_t b = (uint32_t)s.size() * 2, v;
    auto w4 = [&](uint32_t x) { fwrite(&x, 4, 1, o); };
    fwrite("RIFF", 1, 4, o); w4(36 + b); fwrite("WAVEfmt ", 1, 8, o); w4(16); v = 2 << 16 | 1; w4(v); w4(48000); w4(192000); w4(16 << 16 | 4); fwrite("data", 1, 4, o); w4(b);
    fwrite(s.data(), 2, s.size(), o);
    fclose(o);
    return true;
}
std::atomic<uint64_t> render::presents{1000};
std::atomic<int> render::backW{640}, render::backH{360}, render::backFormat{28};
static bool g_cap;
void render::setCapture(bool on) { g_cap = on; }

int main(int argc, char** argv) {
    auto A = [&](int i, int d) { return argc > i ? atoi(argv[i]) : d; };
    int lat = A(1, 2), drift = A(5, 0), ms = A(6, 4);
    g_clip = std::make_shared<Clip>();
    g_clip->id = "x";
    g_clip->duration = 3;
    for (int i = 0; i <= 30; i++) g_clip->cam.push_back({i * 0.1f, {}, {}, 50});
    Project p;
    p.name = "sim";
    Entry e;
    e.clip = "x";
    e.out = 2;
    p.entries = {e};
    e.in = 2;
    e.out = 3;
    p.entries.push_back(e);  // 2 s + 1 s, continuous in clip time: the picture's number is the video time
    auto& c = exporter::cfg;
    c.container = A(2, 1);
    c.codec = A(3, 8);
    c.samples = A(4, 1);
    c.fps = 2;
    c.bitrate = 20;
    c.rateMode = A(7, 0);
    c.height = A(8, 0);
    exporter::start(p);
    std::deque<Pic> hist;
    std::vector<uint8_t> px(640 * 360 * 4);
    int n = 0, began = 0;
    while (!exporter::progress().done && n < 100000) {
        n++;
        { Lock l(g_lock); exporter::tick(ms / 1000.f); }
        hist.push_back(g_now);
        if (!began && exporter::progress().stage == "Rendering") began = n;
        bool late = drift > 0 && (drift < 1000 ? n == drift : began && n == began + drift - 1000);
        if (late) lat++;  // the game gets one frame further behind: the queue is longer, each picture's number is as before
        int shows = late ? 0 : drift < 0 && n % -drift == 0 && (drift <= -60 || exporter::progress().stage == "Rendering") ? 3 + n % 23 : 1;
        while ((int)hist.size() > lat + 1) hist.pop_front();
        // the tick thread is ahead of the presenting one
        for (int k = 0; k < shows; k++) {
            if (k && hist.size() > 1) hist.pop_front();  // what was under way still comes out, then the last one again
            uint64_t num = ++render::presents;
            if (g_cap && exporter::wantsFrame(num)) {
                Pic q = hist.front();
                uint8_t v = uint8_t(std::lround(q.t * 80));  // 30 fps: 2.67 a frame
                for (int y = 0; y < 360; y++)
                    for (int x = 0; x < 640; x++) {
                        uint8_t* d = &px[(y * 640 + x) * 4];
                        d[0] = d[1] = d[2] = q.fov == 50 ? v : uint8_t((x / 20 + y / 20) % 2 * 255);
                        d[3] = 255;
                    }
                exporter::onFrame(px.data(), 640 * 4, 640, 360, 28, num);
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }
    auto r = exporter::progress();
    printf("%s | %d/%d | %s\n%s\n", r.ok ? "OK" : "FAILED", r.frame, r.frames, r.error.c_str(), r.file.c_str());
    return !r.ok;
}
