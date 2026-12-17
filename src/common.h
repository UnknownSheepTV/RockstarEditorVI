// Rockstar Editor VI - shared types, logging, paths, settings.
#pragma once
#include <functional>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct V3 { float x = 0, y = 0, z = 0; };
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(V3 a) { return std::sqrt(dot(a, a)); }
inline V3 normalize(V3 a) { float l = length(a); return l > 1e-8f ? a * (1.f / l) : V3{0, 1, 0}; }
inline V3 lerp(V3 a, V3 b, float t) { return a + (b - a) * t; }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline bool finite3(V3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }

struct Quat { float x = 0, y = 0, z = 0, w = 1; };
Quat slerp(Quat a, Quat b, float t);
Quat mul(Quat a, Quat b);
Quat conj(Quat a);
V3 rotate(Quat q, V3 v);
Quat normalize(Quat q);
Quat quatFromBasis(V3 right, V3 fwd, V3 up);
void basisFromQuat(Quat q, V3& right, V3& fwd, V3& up);
// Game camera rotation, radians: x pitch, y roll, z yaw (yaw about Z, then pitch about X, then roll about Y).
Quat quatFromEuler(V3 r);
V3 eulerFromQuat(Quat q);

constexpr float kPi = 3.14159265358979f;

void logf(const char* fmt, ...);
std::filesystem::path dataDir();  // <mods>\RockstarEditor
std::filesystem::path clipsDir();
std::filesystem::path projectsDir();
std::filesystem::path videosDir();
std::string utf8(const std::wstring& w);
std::wstring wide(const std::string& s);

struct Config {
    int keyRecord = VK_F1, keyCancel = VK_F3, keyEditor = VK_F2;
    float poseRate = 30;  // body poses per second
    int maxPeds = 24;     // peds whose body is recorded, nearest first
    int maxVehicles = 100;
    float radius = 120;   // metres around the camera
    int maxSeconds = 180;
    int maxMemoryMB = 3000;
    bool recordAudio = false;
    float camSpeed = 6, camSens = 1;
    std::string ffmpeg;    // empty: looked for
    std::string videoDir;  // empty: <mods>\RockstarEditor\Videos
    bool devCommands = false;  // reads commands from dev.txt (testing)
};
extern Config g_cfg;
void loadConfig();
void saveConfig();

extern HMODULE g_self;
// One lock for the editor's state: taken by the game tick and by the UI (present) thread, never across a wait.
extern std::recursive_mutex g_lock;
using Lock = std::lock_guard<std::recursive_mutex>;

double nowSec();  // steady clock
