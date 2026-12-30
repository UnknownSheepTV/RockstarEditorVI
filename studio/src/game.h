// GTA VI (Xbox Series 1.0.2.1 under vodka): the title image and its script natives.
#pragma once
#include "common.h"

namespace game {
extern uint8_t* base;  // the title image, null until found
struct Ent { uint64_t a = 0, b = 0; };  // a script entity reference (two cells)
struct NativeContext { uint64_t* args; uint64_t* ret; int32_t argc; int32_t retc; };
using Handler = void (*)(NativeContext*);

bool waitForImage();  // worker thread: finds the image, binds natives
void* nativeHandler(uint64_t hash);
bool callNative(uint64_t hash, const uint64_t* cells, int n, uint64_t* ret);
bool safeRead(const void* p, void* out, size_t n);

struct Cells {
    alignas(16) uint64_t c[32];
    int n = 0;
    void p(uint64_t v) { c[n++] = v; }
    void add(bool v) { p(v ? 1 : 0); }
    void add(int v) { p((uint32_t)v); }
    void add(uint32_t v) { p(v); }
    void add(float v) { uint32_t u; memcpy(&u, &v, 4); p(u); }
    void add(V3 v) { uint64_t t[2] = {}; memcpy(t, &v, 12); p(t[0]); p(t[1]); }
    void add(Ent e) { p(e.a); p(e.b); }
    void add(const void* q) { p((uint64_t)q); }
};
template <class R = void, class... A> R call(uint64_t hash, A... a) {
    Cells c;
    (c.add(a), ...);
    alignas(16) uint64_t ret[16] = {};
    callNative(hash, c.c, c.n, ret);
    if constexpr (std::is_same_v<R, bool>) return (ret[0] & 0xFF) != 0;
    else if constexpr (!std::is_void_v<R>) { R r; memcpy(&r, ret, sizeof(R)); return r; }
}
}  // namespace game
