// What the apps know about the place you play in (the room calibration, calib/calibration.h): the parts of the room really
// looked at, the things the tracker takes for a hand, the places your hands go, and how sure the tracker must be here.
// One calibration for all the apps built on peekengine. Kept per room, in the space of the room's fingerprint
// (room/room_keeper.h), so it is still in place after SteamVR restarts, which moves its own space.
// ~/.config/peekengine/rooms/<room id>.conf (read from ~/.config/handpeek/rooms too, where Handpeek kept it before)
#pragma once
#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "room/room_finder.h"

namespace peek {

struct V3f {
    float x, y, z;
};
// A direction seen from where the head was, where the tracker finds a hand that isn't one. calib: found by the room
// calibration (kept); else learned while playing (forgotten a while after it last fired).
struct NotHandSpot {
    V3f eye, dir;
    int64_t ns;
    bool calib;
};

struct RoomData {
    std::vector<NotHandSpot> spots;  // the calibration's only
    std::vector<V3f> places;
    float show = 0.7f;               // the hand check a find needs to be shown here
    bool calibrated = false;
    std::string parts;               // the parts of the room, in RoomSides' order: 0 skipped, 1 looked at, 2 with something like a
                                     // hand in it. Empty: calibrated before the 15 parts
    std::vector<std::string> tracker;  // the hand tracker's own settings for this room (its tracker.user.conf)

    int parts_seen() const { return static_cast<int>(std::count_if(parts.begin(), parts.end(), [](char c) { return c != '0'; })); }
    RoomData moved(const Rigid& m) const {
        RoomData o = *this;
        auto at = [&](V3f& p) { const auto q = m.apply(p.x, p.y, p.z); p = {float(q[0]), float(q[1]), float(q[2])}; };
        for (V3f& p : o.places) at(p);
        for (NotHandSpot& s : o.spots) {
            at(s.eye);
            const V3f d = s.dir;
            s.dir = {float(m.r[0][0] * d.x + m.r[0][1] * d.y + m.r[0][2] * d.z), float(m.r[1][0] * d.x + m.r[1][1] * d.y + m.r[1][2] * d.z),
                     float(m.r[2][0] * d.x + m.r[2][1] * d.y + m.r[2][2] * d.z)};
        }
        return o;
    }
};

inline std::string room_data_path(const std::string& dir, unsigned long long room) { return dir + "/" + std::to_string(room) + ".conf"; }

inline bool save_room_data(const std::string& dir, unsigned long long room, const RoomData& r) {
    mkdir(dir.substr(0, dir.rfind('/')).c_str(), 0755), mkdir(dir.c_str(), 0755);
    const std::string path = room_data_path(dir, room), tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "w");
    if (!f) return false;
    std::fprintf(f, "# the room calibration, in the space of the room's fingerprint (~/.config/peekengine)\n");
    std::fprintf(f, "calibrated %d\nshow %.3f\n", r.calibrated ? 1 : 0, r.show);
    if (!r.parts.empty()) std::fprintf(f, "parts %s\n", r.parts.c_str());
    for (const V3f& p : r.places) std::fprintf(f, "place %.4f %.4f %.4f\n", p.x, p.y, p.z);
    for (const NotHandSpot& z : r.spots)
        std::fprintf(f, "spot %.4f %.4f %.4f %.5f %.5f %.5f\n", z.eye.x, z.eye.y, z.eye.z, z.dir.x, z.dir.y, z.dir.z);
    for (const std::string& s : r.tracker) std::fprintf(f, "tracker %s\n", s.c_str());
    const bool ok = std::ferror(f) == 0;
    return (std::fclose(f) == 0) && ok && std::rename(tmp.c_str(), path.c_str()) == 0;
}
inline bool load_room_data(const std::string& dir, unsigned long long room, RoomData& r) {
    r = RoomData{};
    FILE* f = std::fopen(room_data_path(dir, room).c_str(), "r");
    if (!f) return false;
    char line[2048];
    while (std::fgets(line, sizeof line, f)) {
        V3f p{}, d{};
        int c = 0;
        float s = 0;
        char parts[64] = {};
        if (std::sscanf(line, "calibrated %d", &c) == 1) r.calibrated = c != 0;
        else if (std::sscanf(line, "show %f", &s) == 1) r.show = s >= 0.4f && s <= 0.7f ? s : 0.7f;
        else if (std::sscanf(line, "parts %63[012]", parts) == 1) r.parts = parts;
        else if (std::string(line).compare(0, 8, "tracker ") == 0) {
            std::string t = line + 8;
            while (!t.empty() && t.back() == '\n') t.pop_back();
            r.tracker.push_back(t);
        } else if (std::sscanf(line, "place %f %f %f", &p.x, &p.y, &p.z) == 3 && r.places.size() < 400) r.places.push_back(p);
        else if (std::sscanf(line, "spot %f %f %f %f %f %f", &p.x, &p.y, &p.z, &d.x, &d.y, &d.z) == 6 && r.spots.size() < 32)
            r.spots.push_back({p, d, 0, true});
    }
    std::fclose(f);
    if (r.parts.size() != RoomSides::kCells) r.parts.clear();
    return r.calibrated;
}
// The settings in the tracker's file (without its comments), and back. put: true if the file changed.
inline std::vector<std::string> read_tracker_settings(const std::string& path) {
    std::vector<std::string> v;
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return v;
    char line[2000];
    while (std::fgets(line, sizeof line, f)) {
        std::string s = line;
        while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();
        if (!s.empty() && s[0] != '#') v.push_back(s);
    }
    std::fclose(f);
    return v;
}
inline bool put_tracker_settings(const std::string& path, const std::vector<std::string>& v) {
    if (v.empty() || read_tracker_settings(path) == v) return false;
    const std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "w");
    if (!f) return false;
    std::fprintf(f, "# written by the room calibration: the settings for the room you are in\n");
    for (const std::string& s : v) std::fprintf(f, "%s\n", s.c_str());
    return std::fclose(f) == 0 && std::rename(tmp.c_str(), path.c_str()) == 0;
}
// Is any room calibrated? Without one there is nothing to put back in place, and the room isn't looked for.
inline bool any_room_data(const std::string& dir) {
    DIR* d = opendir(dir.c_str());
    if (!d) return false;
    bool any = false;
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        any = any || (n.size() > 5 && n.compare(n.size() - 5, 5, ".conf") == 0);
    }
    closedir(d);
    return any;
}

}  // namespace peek
