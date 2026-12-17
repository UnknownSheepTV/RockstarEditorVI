// GTA VI (Xbox Series 1.0.2.1 under vodka): the title image, its script natives, entities, pools, spawning.
#pragma once
#include "common.h"

struct Site;
namespace game {
bool siteOk(const Site& s);  // the expected bytes are there
extern uint8_t* base;  // the title image, null until found
extern bool known;     // this is build 1.0.2.1 and every function used starts with the expected bytes

struct Ent {  // a script entity reference (two cells)
    uint64_t a = 0, b = 0;
    explicit operator bool() const { return a != 0; }
    bool operator==(const Ent& o) const { return a == o.a && b == o.b; }
};
struct NativeContext { uint64_t* args; uint64_t* ret; int32_t argc; int32_t retc; };
using Handler = void (*)(NativeContext*);

bool waitForImage();  // worker thread: finds the image, binds natives, checks functions
void* nativeHandler(uint64_t hash);
void replaceNative(uint64_t hash, void* h);
bool callNative(uint64_t hash, const uint64_t* cells, int n, uint64_t* ret);

struct Cells {
    alignas(16) uint64_t c[32];
    int n = 0;
    void p(uint64_t v) { c[n++] = v; }
    void add(bool v) { p(v ? 1 : 0); }
    void add(int v) { p((uint32_t)v); }
    void add(uint32_t v) { p(v); }
    void add(uint64_t v) { p(v); }
    void add(float v) { uint32_t u; memcpy(&u, &v, 4); p(u); }
    void add(V3 v) { uint64_t t[2] = {}; memcpy(t, &v, 12); p(t[0]); p(t[1]); }
    void add(Ent e) { p(e.a); p(e.b); }
    void add(void* q) { p((uint64_t)q); }
};
template <class R = void, class... A> R call(uint64_t hash, A... a) {
    Cells c;
    (c.add(a), ...);
    alignas(16) uint64_t ret[16] = {};
    callNative(hash, c.c, c.n, ret);
    if constexpr (std::is_same_v<R, bool>) return (ret[0] & 0xFF) != 0;
    else if constexpr (!std::is_void_v<R>) { R r; memcpy(&r, ret, sizeof(R)); return r; }
}

template <class F> F fn(uint32_t rva) { return reinterpret_cast<F>(base + rva); }
template <class T> T rd(uintptr_t p) { return *reinterpret_cast<T*>(p); }  // callers hold a live object
bool safeRead(const void* p, void* out, size_t n);

enum class Pool { Ped, Vehicle, Object };
struct PoolView { uintptr_t storage = 0, flags = 0; uint32_t stride = 0, cap = 0, mask = 0; };
PoolView pool(Pool p);
std::vector<uintptr_t> live(Pool p);
bool slotOf(Pool p, uintptr_t ptr, uint32_t* out);  // index | generation; false if it isn't a live slot
Ent handleOf(uintptr_t ent);

uintptr_t localPed();
uint64_t modelOf(uintptr_t ent);
void transformOf(uintptr_t ent, V3& pos, Quat& q);
bool setTransform(uintptr_t ent, V3 pos, Quat q, bool warp);
uintptr_t skeletonOf(uintptr_t ent);

// models and spawning (tick thread)
struct Model { uint32_t id = 0; bool ok = false; };
Model findModel(uint64_t hash);
uint16_t requestModel(uint32_t id);
bool modelReady(uint32_t id, uint16_t req);
void releaseModel(uint16_t req);
int beginSpawn(Pool p, uint64_t model, V3 at, float heading);  // 0: refused
int pollSpawn(int id, uintptr_t* out);  // 0 not yet, 1 there, -1 failed
void dropSpawn(int id);                 // not wanted any more: deleted once it is there
void serviceSpawns();                   // in the owner's pass

// Cameras, focus, mission entities and create tasks belong to the script thread that made them and go when it ends. The
// mod's frame runs in whichever thread calls first; what must belong to somebody is handed to the owner, a lasting one.
void own(std::function<void()> f);      // done in the owner thread, in order, this frame or soon
void ownerPass();                       // from the owner thread
void deleteEntity(uintptr_t ent, Pool p);
void noPopulationNow();   // no new ambient peds and vehicles this frame
}  // namespace game

// natives used, by 64-bit id
namespace N {
constexpr uint64_t PLAYER_PED_ID = 0x6471F11FF69D8A77, GET_FRAME_COUNT = 0x030EFF3E882056A7, THIS_THREAD = 0x9410969FAAADA3CB,
    CREATE_CAMERA = 0x15B993B9A8320786, SET_CAM_ACTIVE = 0x9EC7FF3778D6A435, SET_CAM_COORD = 0x611B6219061182BE,
    SET_CAM_ROT = 0xF52878E69C20597E, SET_CAM_FOV = 0x77262BD6D89991A6, SET_CAM_NEAR_CLIP = 0x8D59EC9B56DBFD7D,
    SET_CAM_MOTION_BLUR = 0x9BE7E061BA0276EC, SET_CAM_FOCUS_DISTANCE = 0xE48A98CDEE0CD449, RENDER_SCRIPT_CAMS = 0x1B6BD1B0CCD7EE98,
    DESTROY_CAM = 0x2802AEBAB1981F49, IS_CAM_RENDERING = 0x3AC92C60BBEA0759,
    FINAL_CAM_COORD = 0x13D4BE90ACAD1FDA, FINAL_CAM_ROT = 0x7A22D9359FD97A42, FINAL_CAM_FOV = 0xE1AF7095FB508868,
    SET_FOCUS = 0x99BABF1DDA091077, CLEAR_FOCUS = 0x1B6C104179335083, SET_TIME_SCALE = 0xAF7AB7A9697D509F,
    GET_FRAME_TIME = 0xEB31C3C7A18DFDD6, GET_GAME_TIMER = 0x582C0998B0981713, CLOCK_H = 0x3D4E6E6637D30DF7, CLOCK_M = 0x47DC2440B1E9DDCE, CLOCK_S = 0x9D4A0F7F49EFE541,
    SET_CLOCK_TIME = 0x04D21127C5AD3A60, PAUSE_CLOCK = 0x6D40C881B2E5A6F3, GET_WEATHER = 0xCBD0EB0DF539864D, SET_WEATHER = 0x5E2192A205C1C357,
    DENSITY_PED = 0x20E10293D13ADD21, DENSITY_SCENARIO = 0x5E3FC76785AA9EBC, DENSITY_AMBIENT = 0x1DF591DA54F2AAC0,
    DENSITY_VEH = 0x03D84ECC9F9C8B14, DENSITY_RANDOM_VEH = 0x6F1E15F3E06E2BBB, DENSITY_PARKED = 0xC729E2B501205689,
    SET_ENTITY_VISIBLE = 0x37B27ED0E86B4B03, IS_ENTITY_VISIBLE = 0x805BFB3500369134, SET_ENTITY_ALPHA = 0xE2618458F20896D4,
    SET_ENTITY_COLLISION = 0xF6BAC47309907DF6, FREEZE_ENTITY = 0x294E68AB82610485, SET_ENTITY_INVINCIBLE = 0x3BD903475A3C78C9,
    AS_MISSION_ENTITY = 0xF7D1A79123E63D77, NO_LONGER_NEEDED = 0xE9D4698BB68E2D07,
    ENTITY_EXISTS = 0xD1F0E9882BD42914, DELETE_PED = 0x066C9A3A33F10EBF, DELETE_VEHICLE = 0x73B58F071DF56F62,
    CLEAR_TASKS_NOW = 0x834CDF67555CB075, BLOCK_EVENTS = 0x9268240B607556B2, CAN_RAGDOLL = 0xA95AB1D54ED7C88F,
    DISABLE_CONTROL = 0xF863094301664992, EVERYONE_IGNORE = 0x76DA47ADCB9CF589, POLICE_IGNORE = 0x3CDC5451252F7504,
    NO_ROAD_POPULATION = 0x577DA37A39233D5C, ROAD_POPULATION = 0x1ADD715E436F420B,
    IS_IN_VEHICLE = 0xE2DA35F466854298, IS_SCREEN_FADED_OUT = 0x20D007B80AB8D37F,
    MINIMAP_OVERRIDE = 0xA1EA197B49682366, IS_ENTITY_DEAD = 0x18AFB44582A4E077;
}
