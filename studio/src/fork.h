// The editor this adds to: ROCKSTAR EDITOR VI (DominoGTA's fork), found by address in one exact build.
#pragma once
#include "common.h"

namespace fork {
extern uint8_t* mod;  // RockstarEditor.dll
constexpr DWORD kStamp = 0x6B336A02, kImage = 0x293000;

template <class T> T& at(uint32_t rva) { return *reinterpret_cast<T*>(mod + rva); }
template <class F> F fn(uint32_t rva) { return reinterpret_cast<F>(mod + rva); }

// what the editor keeps
constexpr uint32_t kScreen = 0x24B784, kProject = 0x24B788, kEntries = 0x24B7C8, kDirty = 0x24B7E0, kEntry = 0x24B7E4, kPlayhead = 0x24B7E8,
    kFlying = 0x24B7F4, kFlyCam = 0x24B7F8, kCam = 0x24B820, kOpen = 0x24B750, kScale = 0x24B8E0, kWidth = 0x24B8E4, kPopup = 0x24B8F0,
    kExportEntries = 0x24B670, kScriptCam = 0x263FCC, kMoving = 0x278EA4, kHideUi = 0x278EA7, kDrawList = 0x278ED8, kTab = 0x278EE0,
    kSliderHeld = 0x278F60, kWasFlying = 0x278F6C;
// its functions
constexpr uint32_t kShow = 0xA4020, kTick = 0xCB350, kFly = 0xDC230, kTabBar = 0xEBA80, kSetTab = 0xE90B0, kMenu = 0xCDA80, kRow = 0xE7F00,
    kChoice = 0xD1BA0, kSlider = 0xE20B0, kExportRows = 0xD92C0, kSaveProject = 0x7DB30, kText = 0xE1450, kTextWidth = 0xE18B0, kBox = 0xD19B0,
    kGradient = 0xD0010, kOver = 0xE2910, kClicked = 0xFD9D0, kMouseDown = 0xFDB00, kIo = 0xFBA70, kPad = 0xB36A0, kKeycap = 0xDD490,
    kTrack = 0x82E80, kTrackName = 0xED7C0, kAsk = 0xD0EE0;
constexpr uint32_t kF11 = 0xB467C;  // while exporting, the editor makes this key look pressed

struct CamPose { V3 pos; Quat q; float fov = 50, focus = 0; };
static_assert(sizeof(CamPose) == 0x24);
struct Entry {  // a clip in the project
    std::string clip, name;
    float in, out;
    uint8_t rest[0xC0 - 0x48];
};
static_assert(sizeof(std::string) == 0x20 && sizeof(Entry) == 0xC0);
struct Clip;
struct Entries { Entry *begin, *end; int size() const { return begin && end > begin ? int(end - begin) : 0; } };

int trackCount(const Clip* c);
bool trackIsVehicle(const Clip* c, int i);
bool track(const Clip* c, int i, float t, V3& pos, Quat& q);  // where a recorded person or vehicle is
std::string trackName(const Clip* c, int i);

inline float scale() { return at<float>(kScale); }
constexpr uint32_t kAccent = 0xFFB48AFF, kWhite = 0xFFFFFFFF, kSoft = 0xFFF3EBEE, kPanel = 0xEE2F2023;
}  // namespace fork
