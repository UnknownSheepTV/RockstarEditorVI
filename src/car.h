// What a vehicle looks like: its parts (the paint is one too), number plate, lights, and how detailed it is drawn.
#pragma once
#include "common.h"

namespace car {
struct Look {
    std::vector<uint32_t> parts;  // ids in the game's part catalogue; empty: not known
    uint32_t kit = 0, preset = 0; // the mod kit, and a preset that brings it (police versions)
    char plate[8] = {};
    bool operator==(const Look& o) const { return parts == o.parts && kit == o.kit && !memcmp(plate, o.plate, 8); }
};
struct LightKey { float t; uint32_t on; };  // from t on; a bit for each of the light groups below

// All from the tick thread, with the vehicle alive.
bool ready();                                // this build's part functions were recognised
bool read(uintptr_t veh, Look& out);
int dress(uintptr_t veh, const Look& l);     // some steps towards the look: how many parts still differ, -1 cannot
void setPlate(uintptr_t veh, const Look& l);  // if it has another: the game makes its own when it builds the plate
uint32_t lights(uintptr_t veh);
void setLights(uintptr_t veh, uint32_t on, uint32_t before);
void freeLights(uintptr_t veh);              // back to the game's own control
int detail(uintptr_t veh);                   // 0 full, higher is coarser, -1 unknown
}  // namespace car
