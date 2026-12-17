// Recorded clips, and projects made of them (camera markers, timeline).
#pragma once
#include "common.h"
#include "pose.h"
#include "car.h"

// ---- clips ------------------------------------------------------------------------------------------------
struct XKey { float t; V3 p; Quat q; };
struct Track {
    uint8_t type = 0;  // 0 ped, 1 vehicle
    bool player = false;
    uint64_t model = 0;
    uintptr_t ptr = 0;  // the entity in the session it was recorded in
    uint32_t slot = 0;
    std::vector<XKey> x;
    car::Look look;  // vehicles
    std::vector<car::LightKey> lights;
    pose::Track pose;
    uint32_t lightsAt(float t) const;
    bool at(float t, V3& p, Quat& q) const;  // false outside the time it was there
    float first() const { return x.empty() ? 0 : x.front().t; }
    float last() const { return x.empty() ? 0 : x.back().t; }
    // Vehicles come into a recording late and leave it early. Where that can be told they are there before and after it:
    // parked ones where they stand, others going on as they went (extendTracks).
    float from = 1e9f, to = -1e9f;
    V3 vIn, vOut;
    float begin() const { return std::min(from, first()); }
    float end() const { return std::max(to, last()); }
};
struct CamPose { V3 pos; Quat rot; float fov = 50, focus = 0; };
struct CamKey { float t; V3 p; Quat q; float fov; };

constexpr int kThumbW = 320, kThumbH = 180;
struct ClipInfo {
    std::string id, name;  // id = file name without extension
    float duration = 0;
    SYSTEMTIME made{};
    int peds = 0, vehicles = 0;
    uint64_t fileSize = 0;
    std::vector<uint32_t> thumb;  // kThumbW x kThumbH RGBA, or empty
    bool audio = false;
};
struct Clip : ClipInfo {
    uint64_t session = 0;  // which run of the game it was recorded in
    int h = 12, m = 0, s = 0;
    uint32_t w1 = 0, w2 = 0;
    float wp = 0;
    uint32_t version = 0;
    std::vector<CamKey> cam;
    std::vector<Track> tracks;
    CamPose gameCam(float t) const;
    size_t bytes() const;
};
uint64_t sessionId();
void steadyTimes(Clip& c);   // the game's own frame times, from how everything in the clip moved
void extendTracks(Clip& c);
bool saveClip(Clip& c);
std::shared_ptr<Clip> loadClip(const std::string& id);
std::vector<ClipInfo> listClips();
bool renameClip(const std::string& id, const std::string& name);
void deleteClip(const std::string& id);

// ---- projects ---------------------------------------------------------------------------------------------
enum Blend { kCut, kLinear, kSmooth, kEase, kBlends };
enum Shake { kNoShake, kHandheld, kVehicleShake, kExplosionShake, kDrunkShake, kShakes };
extern const char* const kBlendNames[kBlends];
extern const char* const kShakeNames[kShakes];
struct Marker {
    float t = 0;       // clip time
    bool free = false; // free camera, else the camera as recorded
    V3 pos, rot;       // world (or offset from `attach`), radians pitch / roll / yaw
    float fov = 50;
    int blend = kSmooth;  // how the camera goes on to the next marker
    float speed = 1;
    int attach = -1, lookAt = -1;  // track index
    int shake = kNoShake;
    float shakeAmount = 0.5f;
    float focus = 0;   // metres, 0 = the game's own
};
struct Entry {
    std::string clip, name;
    float in = 0, out = 0;  // clip time
    float fadeIn = 0, fadeOut = 0;
    float volume = 1;
    std::vector<Marker> marks;  // sorted by time
    float speedAt(float t) const;
    float length() const;             // seconds of video
    float clipTime(float v) const;    // video second of this entry -> clip time
    float videoTime(float t) const;   // and back
    float fadeAt(float v) const;      // 0 black .. 1
};
struct Project {
    std::string file, name;
    std::vector<Entry> entries;
    float length() const;
    bool find(float v, int& entry, float& inEntry) const;
};
CamPose evalCamera(const Entry& e, const Clip& c, float t, float shakeTime);
Quat lookRotation(V3 dir);
bool trackTarget(const Clip& c, int track, float t, V3& p, Quat& yawOnly);

struct ProjectInfo { std::string file, name; int clips = 0; float length = 0; std::string firstClip; };
std::vector<ProjectInfo> listProjects();
bool loadProject(const std::string& file, Project& p);
bool saveProject(Project& p);
void deleteProject(const std::string& file);
std::string fmtTime(float s);  // 00:12.34
std::string safeName(std::string s);
