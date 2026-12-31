// The parts of the add-on, and what they tell each other.
#pragma once
#include "fork.h"
#include "setup.h"

// ---- lights.cpp: the game's own Photo Studio lights, without photo mode (game thread)
struct Placed { V3 pos, dir, right, up; bool there = true; };  // a light in the world; right/up turned by its Rotation
bool frameOf(Ride ride, int target, const fork::Clip* clip, float t, const fork::CamPose& cam, V3& at, Quat& q);
Placed place(const Light& l, const fork::Clip* clip, float t, const fork::CamPose& cam);
void moveTo(Light& l, V3 world, const fork::Clip* clip, float t, const fork::CamPose& cam);
void pointAt(Light& l, V3 dir, const fork::Clip* clip, float t, const fork::CamPose& cam);
void setRide(Light& l, Ride r, int target, const fork::Clip* clip, float t, const fork::CamPose& cam);  // stays where it is
Light newLight(const fork::CamPose& cam, V3 subject, bool haveSubject);
namespace lights {
bool install();  // hooks into the game; false: this build isn't the one known
void apply(const Setup& s, const fork::Clip* clip, float t, const fork::CamPose& cam, int lamp);  // lamp: the light shown as a lamp (-1 none)
void clear();
const char* state();  // for the page: empty when all is well
const void* holder();  // the object they hang on
}

// ---- white.cpp: the plain pixel for lights without a pattern, which the game sometimes loses
namespace white {
bool install();
void apply();
void clear();
}

// ---- effects.cpp: filters and sliders in the game's time cycle, and the lens
namespace effects {
bool install();
void apply(const Fx& x, const fork::Clip* clip, float t, const fork::CamPose& cam, int scriptCam, bool guide);
void clear(int scriptCam);
extern const char* const kFilters[11];
bool sharpRange(const Fx& x, float fov, float metres, float& near_, float& far_);
float fNumber(float aperture);
}

// ---- groups.cpp: the brightness of the game's own lights, by what they belong to
namespace groups {
enum { World, Streets, Vehicles, kCount };
bool install();
void apply(float world, float streets, float vehicles, const void* own);
void keep(const uint8_t* const* owners, int n);  // these are never dimmed
void clear();
}

// ---- sirens.cpp: the flashing lights of police cars and the like
namespace sirens {
void apply(int how, const fork::Clip* clip);  // as Fx::sirens
void clear();
#ifdef STUDIO_DEV
void devState(int act);
#endif
}

// ---- objects.cpp: the game's objects, put into a clip
namespace objects {
void makeRoom();  // at the start, before the game sets itself up
bool install();
void apply(const fork::Entry* e, const fork::Clip* clip, float t, const fork::CamPose& cam, bool choosing);  // game thread
void clear();
#ifdef STUDIO_DEV
void devCheck();          // which of the list the game knows
std::string devCount();   // how many are there, wanted, failed; milliseconds a frame
#endif
// the picture thread, under g_lock
struct Seen { bool there = false; V3 lo, hi; V3 frameAt; Quat frame; const char* state = ""; };  // its box, and what its place is told from
Seen seen(int id);
struct Look { uint64_t model = 0; std::string name; V3 at; Quat q; V3 lo, hi; };
Look inView();                // the game's own object in the middle of the picture
void choose(uint64_t model);  // shown in the middle of the picture, for as long as this is called
Seen chosen();
Prop add(uint64_t model, const std::string& name, const fork::CamPose& cam);  // where the chosen one stands
void toGround(int id);
void setRide(int id, Ride r, int target, int part);  // stays where it is; a part of a person takes it in hand
}

// ---- weapons.cpp: the recorded weapon itself, where the editor only has its bare model
namespace weapons {
void apply(const fork::Clip* clip);  // game thread, before the clip is shown
void clear();
bool waiting();  // an export had better hold on
void hold(const fork::Clip* clip, float t);  // after the editor has put everything in its place
#ifdef STUDIO_DEV
void devMake(uint32_t weapon);
void devTick();
void devAgain();
void devState(int act);
#endif
}

// ---- objectpage.cpp / page.cpp: the rows
struct Rows {  // the editor's own
    void* m;
    int act(const char* label, const std::string& value, const char* tip, uint32_t col = 0, bool enabled = true);  // 1: pressed
    bool choice(const char* label, int& v, int n, const char* const* names, const char* tip);
    bool toggle(const char* label, bool& v, const char* tip);
    bool slider(const char* label, float& v, float step, float lo, float hi, const char* fmt, const char* tip, float power = 1);
    bool who(const char* label, int& v, const fork::Clip* c, const char* tip);
    bool lit() const { return **(int**)m == ((int*)m)[6] - 1; }  // the row just made is the one the user is on
    bool near_() const { int top = (*(int**)m)[1], i = ((int*)m)[6]; return i >= top && i < top + ((int*)m)[7]; }  // the next one is on the screen
    void skip() { ((int*)m)[6]++; }
};
void objectRows(Rows r, Setup& s);
std::string objectMenu();  // the name its row and scroll are kept by
void ask(const std::string& title, const std::string& text, std::function<void(const std::string&)> done);  // the editor's text box

// ---- boards.cpp: guards the game's picture boards against pictures it has let go of
namespace boards {
bool install();
void report();
}

// ---- page.cpp / guides.cpp (picture thread)
struct Ui {
    bool studio = false;     // a tab of ours is the one shown (the editor itself is on its Export tab)
    bool objects = false;    // ... and it is Objects, not Studio
    int objPage = 0;         // place, edit, sets
    int prop = 0;            // the object being edited
    int page = 0;            // lights, camera, effects
    int sel = 0;             // the light being edited
    bool moving = false;     // flying the light or object instead of the camera
    int guides = 2;          // 0 off, 1 the chosen light, 2 all of them
    bool lamp = false;       // the game's lamp model at the chosen light
    int grid = 0, frame = 0;
    bool focusGuide = false;
};
extern Ui g_ui;
struct Now { fork::Entry* entry = nullptr; const fork::Clip* clip = nullptr; float t = 0; fork::CamPose cam; Setup* setup = nullptr; };
extern Now g_now;  // the clip on the edit screen, while it is drawn. Under g_lock
Setup* setupOf(const fork::Entry* e);  // null: not in the open project. Under g_lock
void projectShown();  // called while a menu is drawn: reads the settings of a project that was just opened
void changed();                        // the project has something new to save
bool installPage();
void drawGuides(const Now& n);
bool propFrame(const Prop& p, const Now& n, Quat& q, V3& at);  // what its place is told from, as last shown
#ifdef STUDIO_DEV
void devFrame(bool ui);
extern float g_devMouse[2];
extern bool g_devDown, g_devClick;
extern std::map<std::string, float> g_devVars;
extern std::map<int, float> g_devPotency;
extern std::map<std::string, float> g_devFx;
#endif
void flyObject(const Now& n, float dt, void (*fly)(float, void*, void*));
void flyLight(const Now& n, float dt, void (*fly)(float, void*, void*));
