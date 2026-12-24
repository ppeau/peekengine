// Offline check of room/room_finder on recordings made on the Frame (zonepeek's tools/reloc_capture).
//   room_test learn <capture> <map>          learns the room, saves the fingerprint
//   room_test find <map> <capture> [every]   finds the room in another recording: the move, picture by picture and all
//                                            together, then in short bursts as the app does; how long each takes
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "room/room_finder.h"

using namespace peek;
static double now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

struct Rec {
    struct Shot { std::string file; int cam; int64_t t; };
    std::string dir;
    RoomView cam[2];      // the calibration
    Rigid head_cam[2];
    std::vector<int64_t> pt;
    std::vector<Rigid> pose;
    std::vector<Shot> shots;

    static Rigid quat(double w, double x, double y, double z, double px, double py, double pz) {
        Rigid o;
        const double m[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y)},
                                {2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)},
                                {2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y)}};
        std::memcpy(o.r, m, sizeof m), o.t[0] = px, o.t[1] = py, o.t[2] = pz;
        return o;
    }
    explicit Rec(const std::string& d) : dir(d) {
        std::string line;
        std::ifstream c(d + "/calib.txt");
        while (std::getline(c, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream s(line);
            std::string n;
            double v[18];
            s >> n;
            for (double& x : v) s >> x;
            const int k = n == "slam_left" ? 0 : n == "slam_right" ? 1 : -1;
            if (k < 0) continue;
            cam[k].width = int(v[0]), cam[k].height = int(v[1]), cam[k].fx = v[2], cam[k].fy = v[3], cam[k].cx = v[4], cam[k].cy = v[5];
            for (int i = 0; i < 4; ++i) cam[k].k[i] = v[6 + i];
            head_cam[k] = quat(v[13], v[14], v[15], v[16], v[10], v[11], v[12]);
        }
        std::ifstream p(d + "/poses.txt");
        while (std::getline(p, line)) {
            std::istringstream s(line);
            int64_t t;
            Rigid h;
            s >> t;
            for (int i = 0; i < 3; ++i) s >> h.r[i][0] >> h.r[i][1] >> h.r[i][2] >> h.t[i];
            if (s) pt.push_back(t), pose.push_back(h);
        }
        std::ifstream f(d + "/frames.txt");
        std::string n, role;
        int64_t t;
        while (f >> n >> role >> t) shots.push_back({n, role == "slam_left" ? 0 : 1, t});
    }
    bool view(const Shot& s, RoomView& v) const {
        const size_t i = std::lower_bound(pt.begin(), pt.end(), s.t) - pt.begin();  // (500 poses a second: the nearest)
        if (i == 0 || i >= pt.size()) return false;
        v = cam[s.cam];
        v.room_from_camera = pose[s.t - pt[i - 1] < pt[i] - s.t ? i - 1 : i] * head_cam[s.cam];
        FILE* f = std::fopen((dir + "/" + s.file).c_str(), "rb");
        int w = 0, h = 0;
        if (!f || std::fscanf(f, "P5 %d %d 255", &w, &h) != 2) return false;
        std::fgetc(f);
        v.luma.resize(size_t(w) * h);
        const bool ok = w == v.width && h == v.height && std::fread(v.luma.data(), v.luma.size(), 1, f) == 1;
        std::fclose(f);
        double sum = 0;
        for (size_t k = 0; k < v.luma.size(); k += 97) sum += v.luma[k];
        return ok && sum * 97 / v.luma.size() >= 25;  // not a dark exposure
    }
};

int main(int argc, char** argv) {
    if (argc < 4) return std::fprintf(stderr, "usage: see the top of room_test.cpp\n"), 2;
    RoomMap map;
    if (std::string(argv[1]) == "learn") {
        const Rec rec(argv[2]);
        for (const auto& s : rec.shots) {
            if (s.cam != 0) continue;
            const Rec::Shot* r = nullptr;
            for (const auto& q : rec.shots)
                if (q.cam == 1 && (!r || std::llabs(q.t - s.t) < std::llabs(r->t - s.t))) r = &q;
            RoomView a, b;
            if (!r || std::llabs(r->t - s.t) > 150000000 || !rec.view(s, a) || !rec.view(*r, b)) continue;
            const double t0 = now_ms();
            const int n = map.learn(a, b, Rigid{});
            if (n) std::printf("view %d: +%d points, %zu in all, progress %.0f %%, %.0f ms\n", map.views(), n, map.points(),
                               map.sides().progress() * 100, now_ms() - t0);
        }
        if (!map.save(argv[3])) return std::fprintf(stderr, "can't save %s\n", argv[3]), 1;
        std::printf("room %llu: %zu points, %d views\n", (unsigned long long)map.id(), map.points(), map.views());
        return 0;
    }
    if (!map.load(argv[2])) return std::fprintf(stderr, "can't load %s\n", argv[2]), 1;
    const Rec rec(argv[3]);
    const int every = argc > 4 ? std::atoi(argv[4]) : 1;
    std::vector<Rigid> all;
    std::vector<double> ms;
    std::vector<std::vector<Rigid>> bursts;
    std::array<double, 3> head{};
    int tried = 0, k = 0;
    for (const auto& s : rec.shots) {
        RoomView v;
        if (k++ % every || !rec.view(s, v)) continue;
        if (tried++ % 8 == 0) bursts.emplace_back();
        Rigid at;
        int n = 0;
        const double t0 = now_ms();
        const bool ok = map.locate(v, at, n);
        ms.push_back(now_ms() - t0);
        if (!ok) continue;
        all.push_back(at * v.room_from_camera.inverse());
        bursts.back().push_back(all.back());
        head = {v.room_from_camera.t[0], v.room_from_camera.t[1], v.room_from_camera.t[2]};
    }
    RoomMove m;
    const bool ok = combine_moves(all, head, 5, m);
    const Rigid& r = m.map_from_room;
    std::printf("%s: %zu of %d pictures placed, %d agree, spread %.1f mm, tilt %.2f deg\n", ok ? "FOUND" : "NOT FOUND", all.size(),
                tried, m.agree, m.spread_m * 1000, m.tilt_deg);
    std::printf("move: %.4f %.4f %.4f m, turn %.2f deg\n", r.t[0], r.t[1], r.t[2], std::atan2(r.r[0][2], r.r[0][0]) * 57.29578);
    int found = 0;
    double worst = 0;
    for (const auto& b : bursts) {
        RoomMove q;
        if (!combine_moves(b, head, 4, q)) continue;
        ++found;
        const auto x = q.map_from_room.apply(head[0], head[1], head[2]), y = r.apply(head[0], head[1], head[2]);
        worst = std::max(worst, std::hypot(x[0] - y[0], x[1] - y[1], x[2] - y[2]));
    }
    std::printf("bursts of 8 pictures: %d of %zu find the room, worst %.1f mm from the whole recording's answer\n", found, bursts.size(),
                worst * 1000);
    if (!ms.empty()) {
        const double first = ms[0];
        std::sort(ms.begin(), ms.end());
        std::printf("time per picture: median %.0f ms, first (with the index) %.0f ms\n", ms[ms.size() / 2], first);
    }
    return ok ? 0 : 1;
}
