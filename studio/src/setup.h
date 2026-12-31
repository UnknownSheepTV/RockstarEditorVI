// What Photo Studio sets for one clip of a project: its lights, picture and lens.
#pragma once
#include "common.h"

enum class Ride { World, Attached, Camera };  // what a light's place is told from
struct Light {
    bool on = true;
    Ride ride = Ride::World;
    int target = 0;            // the recorded one it is attached to
    int aim = -1;              // the recorded one it keeps pointing at (-1: its own direction)
    V3 pos;                    // in the frame it rides in
    float pitch = 0, yaw = 0;  // degrees, in that frame
    float roll = 90;           // Photo Studio's Rotation, 0..180
    int preset = 0;
    int type = 1;              // 0 point, 1 spot, 2 area, 3 rectangle
    float inner = 20, outer = 60, w = .1f, h = .1f, rectH = 90, rectV = 0;  // half angles in degrees, metres
    float level = 50, reach = 8;                                             // 0..100, metres
    bool colour = false;       // own colour; otherwise the preset's
    float hue = 0, sat = 0, val = 1;  // degrees, 0..1, 0..1
};
struct Fx {
    int filter = 0;
    float filterAmount = 1;
    float exposure = 0, contrast = 0, saturation = 0, gamma = 0, shadows = 0, highlights = 0, temperature = 0, tint = 0;  // -1..1
    float vignette = 0, grain = 0, bloom = 0, flare = 0, chroma = 0;                                                    // 0..1
    bool mirror = false;
    bool dof = false;
    int focusOn = -1;  // the recorded one kept in focus (-1: the distance)
    float focus = 5, aperture = .2f, shutter = 0;
    float ev = 0;                    // the camera's exposure, in stops
    float sharpness = 0;             // 0..1
    float world = 1, streets = 1, vehicles = 1;  // how much of the game's own light is left
    int sirens = 0;                  // the flashing lights: 0 on those that drive, 1 on all, 2 on none
};
struct Prop {  // one of the game's objects, put into the clip
    int id = 0;                // while running only: which one it is
    uint64_t model = 0;
    std::string name;          // the model's, or 0x...
    bool on = true;
    Ride ride = Ride::World;
    int target = 0;            // the recorded one it is attached to
    int part = 0;              // of a person: 0 the whole, else kParts
    V3 pos;                    // in the frame it rides in
    float pitch = 0, roll = 0, yaw = 0;  // degrees, in that frame
    float scale = 1, opacity = 1;
    float sight = 500;         // metres it is drawn from
    bool timed = false;        // only between these times of the clip
    float from = 0, until = 0;
};
constexpr int kMaxProps = 100;
struct Part { const char* name; const char* bone; };
extern const Part kParts[9];
struct Setup {
    std::string clip;
    float in = 0, out = 0;
    std::vector<Light> lights;
    std::vector<Prop> props;
    Fx fx;
    bool empty() const;
};
constexpr int kMaxLights = 5;  // the game's own limit

struct PresetInfo { uint32_t title; const char* name; int type; float inner, outer, w, h, reach; };
extern const PresetInfo kPresets[6];
void applyPreset(Light& l, int preset);  // its shape and reach, as Photo Studio does
V3 rgbOf(const Light& l);

struct Key { std::string clip; float in = 0, out = 0; };
// The project's clips can be moved, cut, split and deleted: gives each the setup it had.
std::vector<Setup> matchSetups(const std::vector<Setup>& old, const std::vector<Key>& now);
std::string writeSetups(const std::vector<Setup>& s);
std::vector<Setup> readSetups(const std::string& text);

int newPropId();
void poseOf(const Prop& p, V3 frameAt, Quat frame, V3& at, Quat& q);  // its place in the world, from that of its frame
void setPose(Prop& p, V3 at, Quat q, V3 frameAt, Quat frame);
float lowest(Quat q, V3 lo, V3 hi, float scale, V3 up);  // how far a turned box starts from its origin, along up
bool rayBox(V3 from, V3 dir, V3 at, Quat q, V3 lo, V3 hi, float& far_);  // far_: the furthest looked for, then where it hit

V3 dirOf(float pitch, float yaw);
void anglesOf(V3 dir, float& pitch, float& yaw);

// The open project's setups, one per clip, in its order. Under g_lock.
extern std::vector<Setup> g_setups;
