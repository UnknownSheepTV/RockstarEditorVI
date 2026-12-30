// Photo Studio's filters and sliders are values of the game's time cycle. They are written over the game's own after its
// update each frame, so the frame after we stop, the game's are back. The variables and ranges come from ViceEditor, the
// place to write them from VISE (both MIT, see THIRD_PARTY.md).
#include "studio.h"
#include "game.h"
#include <MinHook.h>
#include <unordered_map>
using namespace game;

namespace effects {
constexpr uint32_t kUpdate = 0x052A9590, kFrame = 0x0AB48D40, kNames = 0x0764B2C8, kNameCount = 0x0764B2D0;
constexpr uint8_t kUpdateBytes[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x48, 0xC5, 0xF8, 0x29};
constexpr unsigned kMaxVars = 4096;

enum How { Blend, Warm, Add, Scale, Most };
struct Op { uint32_t at; float v, k; How how; };  // Blend: game value -> v by k; Warm: v is -1..1 around the game's colour temperature; Scale: times v; Most: no more than v
static std::mutex g_m;
static std::vector<Op> g_ops;
static Op g_reset;          // the game's eye adaptation starts afresh, or a new exposure would creep in over many seconds
static int g_resetFor;      // frames left
static float g_evNow, g_lightNow = 3;
static std::unordered_map<uint32_t, uint32_t>* g_index;
static uint64_t (*g_update)(uint64_t, uint64_t, uint64_t, uint64_t);
static bool g_ok, g_dofOn, g_blurOn, g_guideOn;

static uint32_t joaat(const char* s) {  // of the name in lower case, as the game does
    uint32_t h = 0;
    for (; *s; s++) { h += (uint8_t)(*s >= 'A' && *s <= 'Z' ? *s + 32 : *s); h += h << 10; h ^= h >> 6; }
    h += h << 3; h ^= h >> 11; h += h << 15;
    return h;
}
static void write(const Op* o, size_t n) {
    __try {
        auto f = (float*)(base + kFrame);
        for (size_t i = 0; i < n; i++) {
            float g = f[o[i].at];
            if (o[i].how == Add) {
                f[o[i].at] = g + o[i].v;
            } else if (o[i].how == Most) {
                if (g > o[i].v) f[o[i].at] = o[i].v;
            } else if (o[i].how == Scale) {
                f[o[i].at] = g * o[i].v;
            } else if (o[i].how == Warm) {
                if (!(g >= 1000)) g = 6500;
                f[o[i].at] = o[i].v < 0 ? g + (2500 - g) * -o[i].v : g + (8000 - g) * o[i].v;
            } else {
                f[o[i].at] = g + (o[i].v - g) * o[i].k;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static uint64_t hkUpdate(uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    uint64_t r = g_update(a, b, c, d);
    std::lock_guard<std::mutex> l(g_m);
    if (!g_ops.empty()) write(g_ops.data(), g_ops.size());
    if (g_resetFor > 0) { g_resetFor--; write(&g_reset, 1); }
    return r;
}
static void exposureIs(float ev, float light) {  // under g_m; light: how much of the game's own there is
    if ((std::abs(ev - g_evNow) < 1e-4f && std::abs(light - g_lightNow) < 1e-4f) || !g_ok) return;
    g_evNow = ev; g_lightNow = light;
    if (auto i = g_index->find(joaat("postfx_exposure_adaptation_reset")); i != g_index->end()) { g_reset = {i->second, 1, 1, Blend}; g_resetFor = 10; }
}
bool install() {
    uint8_t b[16];
    const uint8_t* names = nullptr;
    uint16_t n = 0;
    if (!safeRead(base + kUpdate, b, 16) || memcmp(b, kUpdateBytes, 16)) { logf("picture: the time cycle's update is not the one known"); return false; }
    for (int i = 0; i < 600 && (!names || !n); i++) {  // filled in while the game loads
        safeRead(base + kNames, &names, 8);
        safeRead(base + kNameCount, &n, 2);
        if (!names || !n) Sleep(200);
    }
    std::vector<uint32_t> t(size_t(n) * 2);
    if (!n || !safeRead(names, t.data(), t.size() * 4)) { logf("picture: the time cycle's names can't be read"); return false; }
    g_index = new std::unordered_map<uint32_t, uint32_t>;
    for (size_t i = 0; i < n; i++)
        if (t[i * 2 + 1] < kMaxVars) (*g_index)[t[i * 2]] = t[i * 2 + 1];
    g_ok = MH_CreateHook(base + kUpdate, &hkUpdate, (void**)&g_update) == MH_OK && MH_EnableHook(base + kUpdate) == MH_OK;
    logf("picture: %u values known, %s", n, g_ok ? "ready" : "the update can't be hooked");
    return g_ok;
}

struct Var { const char* name; float v; };
const char* const kFilters[11] = {"None", "Local Contrast", "Local Contrast Bright", "Fisheye", "Detail", "Detail Bright", "Crisp", "Crisp Bright", "Soft", "Soft Bright", "Flat"};
#define SH "postfx_local_exposure_sh_contrast"
#define HL "postfx_local_exposure_hl_contrast"
#define DT "postfx_local_exposure_dt_contrast"
#define BL "postfx_local_exposure_blur_lum_amount"
#define EX "postfx_exposure"
static const std::vector<Var> kFilterVars[11] = {
    {}, {{SH, .25f}, {HL, .75f}, {DT, 2}, {BL, 1}}, {{EX, 2}, {DT, 2}, {BL, .6f}, {HL, .75f}, {SH, .25f}},
    {{"lens_dist_coeff", .75f}, {"lens_dist_use_auto_scaling", 1}, {SH, .5f}, {HL, .75f}}, {{BL, .75f}, {DT, 2}, {SH, .5f}, {EX, 1}},
    {{EX, 2}, {BL, .75f}, {SH, .5f}, {DT, 2}}, {{HL, .75f}, {BL, .75f}, {SH, .5f}, {DT, 2}}, {{EX, 1}, {HL, .75f}, {SH, .25f}, {DT, 2}, {BL, .75f}},
    {{SH, .75f}, {HL, .75f}}, {{SH, .25f}, {HL, .75f}, {EX, 1}}, {{SH, .75f}, {HL, .75f}, {"postfx_desaturation", 1.1f}}};

// What lights the world besides its lamps: sun, moon and sky, what they light, and everything that glows.
static const char* const kWorld[] = {
    "light_dir_mult", "galaxy_light_dir_mult", "ambient_sky_intensity", "ambient_bounce_intensity",
    "indirect_light_sky_global_multiplier", "indirect_light_pollution_multiplier", "indirect_light_pollution_bounce_multiplier", "indirect_light_pollution_rt_bounce_multiplier",
    "indirect_light_near_light_luminance_r", "indirect_light_near_light_luminance_g", "indirect_light_near_light_luminance_b",
    "indirect_light_emissive_multiplier",  // what glowing things throw on their surroundings: not part of the glow itself
    "global_emissive_scale", "window_emissive_intensity_multiplier", "coronas_intensity_scale", "local_atmosphere_sky_intensity", "local_atmosphere_direct_light_intensity",
    "local_atmosphere_fill_ambient_light_intensity", "local_atmosphere_light_pollution_intensity",
    "sky_new_intensity_sky", "sky_new_intensity_aerial", "sky_new_intensity_multiscattering", "sky_new_intensity_multiscattering_volume",
    "sky_moon_iten", "sky_stars_iten", "sky_air_glow_intensity", "sky_air_glow_base_intensity"};

// ---- the lens, by the game's own arithmetic (24 mm high sensor)
float fNumber(float a) { return 1.4f * std::pow(22.f / 1.4f, std::clamp(a, 0.f, 1.f)); }
static float focalOf(float fov) { return 12 / std::tan(std::clamp(fov, 1.f, 130.f) * kPi / 360); }
bool sharpRange(const Fx& x, float fov, float m, float& n, float& f) {
    float fl = focalOf(fov), H = fl * fl / (fNumber(x.aperture) * .0286667f) + fl, mm = m * 1000;
    n = m * (H - fl) / (H + mm - 2 * fl);
    f = mm >= H ? -1 : m * (H - fl) / (H - mm);
    return true;
}
#pragma pack(push, 1)
struct CamDof { float fnum, lo = .5f, hi = 256, focal, focalLo = 35, focalHi = 50; uint8_t useFnum = 1, z[7] = {}; };
#pragma pack(pop)
static_assert(sizeof(CamDof) == 0x20);
enum : uint64_t { CAM_DOF = 0x0B0E404D1B486BA1, CAM_DOF_CLEAR = 0x2CF00221E03938D8, FOCUS_DISTANCE = 0xE48A98CDEE0CD449, MOTION_BLUR = 0x9BE7E061BA0276EC,
                  GUIDE = 0x644F42ECD6C19481, GUIDE_STYLE = 0x120682EEA28614CE,
                  FX_PLAY = 0x4750A74C6472A2B3, FX_STOP = 0x0A91EC79125A3413, FX_PLAYING = 0x651F95D81107C58A, FX_STRENGTH = 0xA4D48DB9354B22D2,
                  FX_POTENCY = 0xE923AD9F068D0F54 };

// Photo Studio's Sharpness is an effect of its own, started by name. (Its Color Isolation starts too, but the three presets
// it is made of are not in the game's data, so it draws nothing.)
struct Effect { const char* name; bool on; int wait; };
static Effect g_sharp{"PhotoMode_Sharpness"};
static void run(Effect& e, float strength) {
    uint32_t h = joaat(e.name);
    if (strength <= 0) {
        if (e.on) call(FX_STOP, h);
        e.on = false; e.wait = 0;
        return;
    }
    if (e.wait > 0) e.wait--;
    else if (!e.on || !(call<int>(FX_PLAYING, h) & 0xFF)) { call(FX_PLAY, h); e.wait = 30; }  // it starts some frames later
    e.on = true;
    call(FX_STRENGTH, h, strength);
}
static void guideOn(bool on) {
    if (on == g_guideOn) return;
    if (on) {
        alignas(16) float s[12] = {1, 1, 1, .2f, 1, 1, 1, .4f, .02f, 0, 0, 0};
        call(GUIDE_STYLE, (const void*)s);
    }
    call(GUIDE, on);
    g_guideOn = on;
}
void apply(const Fx& x, const fork::Clip* clip, float t, const fork::CamPose& cam, int c, bool guide) {
    std::vector<Op> ops;
    auto put = [&](const char* n, float v, float k = 1, How how = Blend) {
        if (!g_ok) return;
        auto i = g_index->find(joaat(n));
        if (i != g_index->end()) { ops.push_back({i->second, v, k, how}); return; }
        static std::map<std::string, bool> told;
        if (!told[n]) { told[n] = true; logf("picture: this game has no %s", n); }
    };
    auto two = [](float s, float lo, float mid, float hi) { return s < 0 ? mid + (lo - mid) * -s : mid + (hi - mid) * s; };
    if (x.exposure || x.saturation || x.gamma || x.shadows || x.highlights || x.contrast) {
        float sh = std::clamp(x.shadows - x.contrast, -1.f, 1.f), hl = std::clamp(x.highlights + x.contrast, -1.f, 1.f);
        put("postfx_color_grading_alt_enabled", 1);
        put("postfx_color_grading_alt_global_gain_a", two(x.exposure, 0, 1, 2));
        put("postfx_color_grading_alt_global_saturation_a", two(x.saturation, 0, 1, 2));
        put("postfx_color_grading_alt_global_gamma_a", two(x.gamma, .5f, 1, 2));
        put("postfx_color_grading_alt_shadows_offset_a", sh * .1f);
        put("postfx_color_grading_alt_shadows_gain_a", two(sh, 0, 1, 2));
        put("postfx_color_grading_alt_highlights_offset_a", hl * .1f);
        put("postfx_color_grading_alt_highlights_gain_a", two(hl, 0, 1, 2));
    }
    if (x.temperature || x.tint) {  // the game's automatic white balance would undo both
        put("postfx_white_balance_auto_mode_enabled", 0);
        put("postfx_white_balance_auto_mode_blend_enabled", 0);
    }
    if (x.temperature) put("postfx_white_balance_dst_color_temp", x.temperature, 1, Warm);
    if (x.tint) put("postfx_white_balance_src_color_tint", x.tint);
    if (x.vignette > 0) put("postfx_vignette_intensity", x.vignette);
    if (x.grain > 0) put("postfx_noise", x.grain);
    if (x.bloom > 0) put("postfx_intensity_bloom", x.bloom);
    if (x.flare > 0) put("postfx_lens_flares_intensity", x.flare * .1f);
    if (x.chroma > 0) { put("chrom_aberration_coeff", -.1f * x.chroma); put("chrom_aberration_coeff2", -.05f * x.chroma); }
    if (x.mirror) put("postfx_uv_transform_flip_x", 1);
    if (x.filter > 0 && x.filter < 11)
        for (auto& v : kFilterVars[x.filter]) put(v.name, v.v, x.filterAmount);
    if (x.world != 1) {
        for (auto n : kWorld) put(n, x.world, 1, Scale);
        // The windows lit inside have no strength of their own to set; below 1 this turns them off, near 0 it makes the ground sparkle.
        if (x.world < .25f) put("brdf_glints_global_microfacet_density", .5f, 1, Most);
        put("postfx_exposure_max", 1 + 5 * x.world, 1, Most);  // or the game's eye gets used to the dark, and what little is left shows
    }
    if (x.ev) put(EX, x.ev, 1, Add);  // after the filters, some of which set it too
#ifdef STUDIO_DEV
    for (auto& [n, v] : g_devVars) put(n.c_str(), v);
#endif
    float ev = x.ev;
    if (x.filter > 0 && x.filter < 11)
        for (auto& v : kFilterVars[x.filter]) if (!strcmp(v.name, EX)) ev += v.v * x.filterAmount;
    { std::lock_guard<std::mutex> l(g_m); g_ops.swap(ops); exposureIs(ev, x.world + x.streets + x.vehicles); }

    if (c >= 0) {
        if (x.dof) {
            float d = x.focus;
            V3 p; Quat q;
            if (x.focusOn >= 0 && fork::track(clip, x.focusOn, t, p, q)) d = std::max(.2f, dot(p - cam.pos, rotate(cam.q, {0, 1, 0})));
            alignas(16) CamDof o;
            o.fnum = fNumber(x.aperture);
            o.focal = focalOf(cam.fov);
            call(FOCUS_DISTANCE, c, d);
            call(CAM_DOF, c, (const void*)&o);
        } else if (g_dofOn) {
            call(CAM_DOF_CLEAR, c);
            if (cam.focus <= 0) call(FOCUS_DISTANCE, c, 1000.f);
        }
        g_dofOn = x.dof;
        if (x.shutter > 0 || g_blurOn) call(MOTION_BLUR, c, x.shutter);
        g_blurOn = x.shutter > 0;
    }
    run(g_sharp, x.sharpness);
#ifdef STUDIO_DEV
    for (auto& [n, v] : g_devFx) {
        uint32_t h = joaat(n.c_str());
        static int tick; static std::map<std::string, int> st;
        int& s = st[n];
        if (v <= 0) { if (s) call(FX_STOP, h); s = 0; continue; }
        if (!s) { call(0xD4042B270C1FC6CDull, h); call(FX_PLAY, h); s = 1; }
        call(FX_STRENGTH, h, v);
        if (++tick % 30 == 0) logf("fx %s %08x playing %d preloading %d", n.c_str(), h, call<int>(FX_PLAYING, h) & 255, call<int>(0x64792738A6157FF8ull, h) & 255);
    }
    for (auto& [n, v] : g_devPotency) for (auto& [f, s] : g_devFx) if (s > 0) call(FX_POTENCY, joaat(f.c_str()), n, v);
#endif
    guideOn(guide && x.dof);
}
void clear(int c) {
    { std::lock_guard<std::mutex> l(g_m); g_ops.clear(); exposureIs(0, 3); }
    if (c >= 0 && g_dofOn) call(CAM_DOF_CLEAR, c);
    if (c >= 0 && g_blurOn) call(MOTION_BLUR, c, 0.f);
    g_dofOn = g_blurOn = false;
    run(g_sharp, 0);
    guideOn(false);
}
}  // namespace effects
