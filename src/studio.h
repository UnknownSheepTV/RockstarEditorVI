// How the parts of the mod see each other.
#pragma once
#include "clip.h"
#include "game.h"
#include <functional>

void notify(const std::string& text);  // a line at the top left of the screen for a few seconds

namespace rec {  // tick thread; start / stop / getters under g_lock
void start();
void stop(bool save);
void tick();
bool active();
bool saving();
float elapsed();
size_t memory();
}

namespace scene {  // tick thread
void readWeather(uint32_t& w1, uint32_t& w2, float& pct);
bool isOpen();
void enter();   // takes the world over
void leave();   // gives it back
void show(const std::shared_ptr<Clip>& c, float t, const CamPose& cam, float timeScale);
void idle();    // open, no clip on screen: the world stands still
bool complete();  // what is in the picture now is there, dressed and in full detail (or never will be)
struct Mine { uint64_t model = 0; car::Look look; };
const Mine& myCar();  // the car the player was in, or the nearest, when the editor was opened
std::string spent(int ticks);
extern bool testNoPose, testNoSettle;
void logStrays();  // tests
void dumpWheels(const std::string& name);
void logCars();    // tests
void restage();   // the clip has changed: put it up anew
bool settled(); // everything of the shown clip is in the world
std::string status();
void afterTick();  // also while closed: the player's landing after leave()
extern std::atomic<bool> hideHud;
}

namespace audio {
struct Cut { double from, to; };  // nowSec() times
struct Pcm { int rate = 48000; double start = 0; std::vector<int16_t> samples; };  // stereo
void startCapture();
Pcm stopCapture();
void removeCuts(Pcm& p, const std::vector<Cut>& cuts);
bool saveWav(const std::filesystem::path& f, const Pcm& p);
bool loadWav(const std::filesystem::path& f, Pcm& p);
bool mixProject(const Project& p, const std::filesystem::path& out);  // the project's sound as one WAV; false if silent
void play(const std::string& clip, float from, float speed, float volume);
void stop();
}

namespace render {
bool installHooks();          // from DllMain, before the game's window exists
void requestThumbnail();
std::vector<uint32_t> takeThumbnail();
extern std::atomic<uint64_t> presents;
extern std::atomic<int> backW, backH, backFormat;
extern HWND window;
float uiScale();              // back buffer pixels per 1080p pixel
// thumbnails as textures (present thread)
uint64_t texture(const std::string& key, const std::vector<uint32_t>& rgba, int w, int h);
// export: copies the picture of this present before the UI goes over it
void setCapture(bool on);
}

namespace input {
void install();
void attach(HWND w);
void opened();                        // the editor is there: other mods' menus go away
void feed(float scaleX, float scaleY, float dt);  // present thread: keyboard and mouse to ImGui
bool pressed(int vk);                 // went down since the last feed, the game window in front
bool down(int vk);
extern std::atomic<bool> block;       // the game gets no input
bool mouseLook(bool on, float& dx, float& dy);  // relative mouse while on
void virtualKey(int vk, double seconds);        // tests only
void virtualMouse(int x, int y, bool relative);
void virtualWheel(int n);
void otherKey(int vk, double seconds);            // for another mod alone (Menyoo), as if the game were in front
void postKey(int vk);
}

namespace scene { void newOwner(); }

namespace exporter {
struct Settings {
    int container = 0, codec = 0, fps = 2, height = 0, rateMode = 0, preset = 1;
    int bitrate = 40;         // Mbit/s
    int quality = 18;         // CRF / CQ
    int samples = 8;          // pictures blended into one video frame (1 = no motion blur)
    float shutter = 0.5f;     // part of the frame time the shutter is open
    bool audio = false;
    int audioCodec = 0, audioRate = 2;
    std::string name;
};
extern Settings cfg;
extern const char *const kContainers[6], *const kCodecs[9], *const kHeights[6], *const kPresets[3], *const kAudioCodecs[4];
extern const int kFps[8], kAudioRates[4];
bool codecFits(int container, int codec);
void load();
void save();
bool active();
void start(const Project& p);   // under g_lock
void cancel();
struct Progress { int frame = 0, frames = 0; double started = 0; std::string stage, file, error; bool done = false, ok = false; };
Progress progress();
bool tick(float dt);            // tick thread; true while it drives the scene
extern std::atomic<bool> alertKey;  // vodka is to see F11 pressed: that dismisses a performance alert, which would be in the video
void onFrame(const uint8_t* px, uint32_t pitch, int w, int h, int format, uint64_t present);  // one captured picture
bool wantsFrame(uint64_t present);
std::string findFfmpeg();
double estimateMB(const Project& p);
}

namespace ed {  // the editor
enum Screen { kMain, kClips, kProjects, kProject, kEdit, kPreview, kExport, kExporting, kSettings, kVideos };
struct State {
    bool open = false, wantOpen = false, wantClose = false;
    Screen screen = kMain;
    Project project;
    bool dirty = false;
    int entry = 0;              // the clip being edited
    float t = 0;                // playhead, clip time (edit) or video time (preview)
    bool playing = false;
    float scrub = 1;            // preview speed
    bool flying = false;        // the free camera is in the user's hands
    CamPose fly;
    int marker = -1;            // selected
    CamPose cam;                // as shown now
    std::vector<ClipInfo> clips;
    std::vector<ProjectInfo> projects;
    bool clipsStale = true, projectsStale = true;
};
extern State s;
std::shared_ptr<Clip> clip(const std::string& id, bool* failed = nullptr);  // from the cache, null while it loads
void dropCache();
void clipSaved(const std::shared_ptr<Clip>& c);
void tick(float dt);            // tick thread, under g_lock
void draw();                    // present thread, under g_lock
void toggle();
}
