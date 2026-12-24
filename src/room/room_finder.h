// Finding a room again from what the headset's lower cameras see, wherever SteamVR now puts its raw tracking space.
//
// RoomMap: the room's fingerprint: 3D points of things that don't change (corners, textures, edges), each with a SIFT
// descriptor. No picture is kept. Learned from pairs of pictures (left + right camera, same moment, known poses).
// locate(): one picture against the fingerprint: where the camera is in the fingerprint's space (PnP, RANSAC).
// combine(): several of those into one move, turned around the vertical only (both spaces have gravity right).
//
// Bright areas (lit screens, lamps) are left out: what a screen shows changes.
// Measured on a real SteamVR restart (raw space moved 1.2 m and turned 150 degrees): about 1 cm.
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace peek {

// A rigid move or a camera's pose: p_out = r * p_in + t.
struct Rigid {
    double r[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    double t[3] = {0, 0, 0};
    std::array<double, 3> apply(double x, double y, double z) const {
        return {r[0][0] * x + r[0][1] * y + r[0][2] * z + t[0], r[1][0] * x + r[1][1] * y + r[1][2] * z + t[1],
                r[2][0] * x + r[2][1] * y + r[2][2] * z + t[2]};
    }
    Rigid inverse() const;
    Rigid operator*(const Rigid& b) const;  // b first, then this
};

// One 8-bit picture and its camera.
struct RoomView {
    int width = 0, height = 0;
    double fx = 0, fy = 0, cx = 0, cy = 0, k[4] = {};  // Kannala-Brandt fisheye
    Rigid room_from_camera;  // raw tracking space now; camera: x right, y down, z forward
    std::vector<uint8_t> luma;
};

// The parts of a room, by where the head looks: five directions of 25 degrees each around where it looked at first, and
// for each of them up, straight ahead and down. They don't move: a part counts only when the head really looked there.
struct RoomSides {
    static constexpr int kSides = 5, kRows = 3, kCells = kSides * kRows;  // cell = row (0 up, 1 middle, 2 down) * kSides + side
    static constexpr double kSideTurn = 25 / 57.29578;
    static constexpr double kUp = 12 / 57.29578, kDown = -18 / 57.29578;  // the middle row's ends (a head at rest looks a little down)
    // Bare: looked at for 5 s, nothing to recognise there. Thing: looked at, and something there looks like a hand.
    enum State : uint8_t { ToSee, Learned, Bare, Thing };
    State state[kCells] = {};
    bool turned[kSides] = {};  // a direction with enough of the room in it, its three rows together
    bool have_front = false;
    double front = 0;     // the middle's heading, in the fingerprint's space
    bool poor = false;    // the last picture had too little to recognise
    int count(State s) const {
        int n = 0;
        for (State x : state) n += x == s;
        return n;
    }
    int seen() const { return count(Learned) + count(Thing); }
    bool side_is(int side, State s) const {  // in one of its three rows
        for (int r = 0; r < kRows; ++r)
            if (state[r * kSides + side] == s) return true;
        return false;
    }
    bool side_learned(int side) const { return turned[side] || side_is(side, Learned); }
    int sides_learned() const {
        int n = 0;
        for (int i = 0; i < kSides; ++i) n += side_learned(i);
        return n;
    }
    float progress() const { return float(seen()) / kCells; }  // 1: all of them
    bool enough() const { return sides_learned() >= 3; }       // to find the room again
    bool done() const {                                        // ... from anywhere the head can turn
        for (int i = 0; i < kSides; ++i)
            if (!side_learned(i) && !side_is(i, Bare)) return false;
        return enough();
    }
    // Where a head turned this way looks: -1 the left end, 0 the middle, 1 the right end (further: beyond).
    // right: the head's right hand side, in the fingerprint's space.
    double look(const std::array<double, 3>& right) const;
    static int side(double look);                // 0 left .. 4 right, -1: further than the parts go
    static int row(double pitch);                // the head's pitch, up positive (radians)
    static int cell(double look, double pitch);  // -1: none
};

class RoomMap {
public:
    RoomMap();
    ~RoomMap();
    RoomMap(const RoomMap&) = delete;
    RoomMap& operator=(const RoomMap&) = delete;

    void clear();
    void start();  // empty, with a new id: a room about to be learned
    size_t points() const;
    int views() const;       // the viewpoints learned from
    uint64_t id() const;     // from start() (or the first view learned); 0: empty
    // Which parts of the room are learned; done(): enough to find it again.
    const RoomSides& sides() const;

    // Learns from a pair of pictures. map_from_room: the raw space now -> the fingerprint's space (identity while it is
    // first learned). A view too close to one already learned adds nothing. Returns how many points were added.
    // pitch: the head's, up positive (radians): which part of the room this is.
    int learn(const RoomView& left, const RoomView& right, const Rigid& map_from_room, double pitch = 0);

    // Where the camera of this picture is in the fingerprint's space. false if not found.
    bool locate(const RoomView& v, Rigid& map_from_camera, int& inliers) const;

    bool save(const std::string& path) const;  // written whole or not at all
    bool load(const std::string& path);

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

// Moves (raw space -> fingerprint) measured by several pictures, into one. `near`: a point (raw space) around which
// they must agree: the head. false if fewer than min_agree of them (and half) agree within 3 cm there.
struct RoomMove {
    Rigid map_from_room;
    int used = 0, agree = 0;
    double spread_m = 0;   // median distance to the result, at `near`
    double tilt_deg = 0;   // what was dropped to keep only the turn around the vertical: large means wrong
};
bool combine_moves(const std::vector<Rigid>& moves, const std::array<double, 3>& near, int min_agree, RoomMove& out);

}  // namespace peek
