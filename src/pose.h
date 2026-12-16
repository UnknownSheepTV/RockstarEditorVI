// Body poses: read from and written into the animation frame the game poses a skeleton from.
#pragma once
#include "common.h"

namespace pose {
enum : uint8_t { kNone = 0, kDefault = 1, kValue = 2 };  // what a bone's channel holds
struct Bone { Quat q; V3 p; uint8_t qs = 0, ps = 0; };
struct Layout {  // bones per group: how bone indexes of one skeleton map to another
    std::vector<uint16_t> groups;
    uint32_t bones = 0;
    bool operator==(const Layout& o) const { return groups == o.groups; }
};
struct Frame { Layout layout; std::vector<Bone> bones; };

// A recorded pose track: a reference pose, then per key only the bones that differ from it.
struct Track {
    Layout layout;
    std::vector<Bone> ref;
    std::vector<float> times;
    std::vector<uint64_t> offsets;
    std::vector<uint8_t> data;
    void add(float t, const Frame& f);
    bool sample(float t, std::vector<Bone>& out) const;  // interpolated
    size_t bytes() const { return data.size() + ref.size() * sizeof(Bone) + times.size() * 12; }
private:
    void decode(size_t i, std::vector<Bone>& out) const;
};

bool install();  // hooks the pose routine and the cloth job
extern std::atomic<uint32_t> calls, captured, replayed;  // counters for the log

// Slots, by tick thread. A slot follows one skeleton.
int acquire();
void release(int slot);
void setSkeleton(int slot, uintptr_t state);
void requestCapture(int slot);
bool takeCapture(int slot, Frame& out);               // true once the requested pose has come
void setReplay(int slot, const Layout& layout, std::vector<Bone>& bones);  // swaps bones in
void clearReplay(int slot);
}  // namespace pose
