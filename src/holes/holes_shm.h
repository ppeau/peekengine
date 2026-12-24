// Shared between the apps (writers) and the compositor layer (reader): where the passthrough holes are.
// One layer for every app built on the engine (handpeek: the hands, zonepeek: the zones), so the names here are not
// the app's own: the layer (lib/libpeek_holes_layer.so, ~/.local/share/peekengine) reads both apps' files.
#pragma once
#include <unistd.h>

#include <cstdint>
#include <cstring>
#include <string>

namespace peek {

// Handpeek's file: the hands (the layout of the shader's first 80 bytes, kept from handpeek 1.3).
struct HolesPush {
    float hand[4][4];  // [eye*2 + k]: centre u, centre v (0..1 of the eye's picture, v down), 1/radius u, 1/radius v
    float params[4];   // x: soft edge starts at this share of the radius; y: hole opacity 0..1
};
static_assert(sizeof(HolesPush) == 80, "push constant size");

// Zonepeek's file: up to 4 zones, for each eye: the homography from the eye's uv to the zone's plane (metres from its
// centre) and its size (tools/holes/gen_holes_spv.py).
constexpr int kZones = 4;
struct ZonesPush {
    float zone[2][kZones * 2][4];  // [eye][2i], [eye][2i+1]: h00 h01 h02 h10, h11 h12 h20 h21 (W > 0 in front)
    float size[2][2][4];           // [eye] zone i: [i/2] xy or zw: half width, half height; circle: radius, -1
    float h22[2][4];               // [eye][i]
    float feather_m;               // soft edge outside each zone, metres (> 0)
    float opacity;                 // 0..1
    float pad[2];
};
constexpr uint32_t kZonesMagic = 0x5a4f4e31;  // "ZON1"
struct ZonesShm {
    uint32_t magic;
    uint32_t seq;        // odd while being written
    int64_t written_ns;  // CLOCK_MONOTONIC
    ZonesPush zones;
};

// No zone open: each zone's size -1, -1 and W = 1 (never a division by 0 in the shader).
inline void zones_off(ZonesPush& z) {
    std::memset(&z, 0, sizeof z);
    for (auto& e : z.size)
        for (auto& p : e)
            for (float& v : p) v = -1;
    for (auto& e : z.h22)
        for (float& v : e) v = 1;
    z.feather_m = 0.01f;
}

// What the layer pushes for one eye's draw: exactly the shader's push constants. 256 bytes: the most the Frame's GPU
// takes (maxPushConstantsSize; the layer checks it and stays out of the way on a GPU that takes less).
struct LayerPush {
    float hand[4][4];   // this eye's 2 ellipses in [0], [1]
    float params[4];    // x, y: hands' soft edge and opacity; z: zones' soft edge (m); w: zones' opacity
    float zone[kZones * 2][4];
    float size[2][4];
    float h22[4];
};
static_assert(sizeof(LayerPush) == 256, "push constant size");

constexpr uint32_t kHolesMagic = 0x484f4c31;  // "HOL1"

struct HolesShm {
    uint32_t magic;
    uint32_t seq;        // odd while being written
    int64_t written_ns;  // CLOCK_MONOTONIC
    HolesPush push;
};

inline void holes_off(HolesPush& h) {
    for (auto& e : h.hand) e[0] = -10, e[1] = -10, e[2] = 1, e[3] = 1;
    h.params[0] = 0.7f, h.params[1] = 0, h.params[2] = 0, h.params[3] = 0;
}

inline std::string run_path(const char* name) { return "/run/user/" + std::to_string(getuid()) + "/" + name; }
inline std::string holes_shm_path() { return run_path("handpeek-holes"); }  // the hands (handpeek)
inline std::string zones_shm_path() { return run_path("zonepeek-zones"); }  // the zones (zonepeek)

// Written by the compositor layer (the other way round): when it last drew the PC stream with the app's shader.
// The app reads it to tell whether the PC stream is there right now.
constexpr uint32_t kBeatMagic = 0x42454154;  // "BEAT"
struct HolesBeat {
    uint32_t magic;
    uint32_t pad;
    int64_t stream_ns;  // CLOCK_MONOTONIC
};
inline std::string holes_beat_path() { return run_path("peek-holes-beat"); }

// Capture of what the headset shows, for troubleshooting (<app>-capture). While the file holes_capture_on_path()
// exists (its content: frames per second, default 5), the layer copies the picture vrcompositor presents, at half
// size, into a ring in holes_capture_path(): this header, then `slots` frames of w*h*4 bytes (RGBA).
constexpr uint32_t kCaptureMagic = 0x56435048;  // "HPCV"
constexpr uint32_t kCaptureSlots = 4;
struct CaptureHeader {
    uint32_t magic;
    uint32_t w, h, slots;
    uint64_t seq;                  // frames written so far; frame n is in slot n % slots (release-stored after it)
    int64_t ns[kCaptureSlots];     // CLOCK_MONOTONIC time each slot's frame was presented
};
inline std::string holes_capture_path() { return run_path("peek-capture"); }
inline std::string holes_capture_on_path() { return run_path("peek-capture-on"); }

// The layer's own place, shared by the apps: ~/.local/share/peekengine (its library and the shader variants), and
// its off switch ~/.config/peekengine/holes-off (handpeek's old one, ~/.config/handpeek/holes-off, still works).
constexpr const char* kSharedDir = "/.local/share/peekengine";
constexpr const char* kVariantSub = "/holes/v3";

}  // namespace peek
