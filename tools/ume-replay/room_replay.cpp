// What the room calibration changes, measured on real recordings (zonepeek's tools/reloc_capture: camera pictures and head
// poses): the tracker runs as on the Frame, and calib/hand_judge.h decides, with and without the calibration.
//   room_replay --config tracker.conf [--set k=v]... --learn CAPTURE [--from A --to B] --suspects OUT
//        the calibration's hidden phase on a recording: what the tracker takes for a hand
//   room_replay --config tracker.conf [--set k=v]... --play CAPTURE --packets OUT
//        records the hands the tracker finds, with the head's poses ("HPRC", as handpeek --record)
//   room_replay --judge PACKETS [--room room.conf-directory/id]  what opens
// The pictures (5 a second, every other one dark) are each shown for as long as they lasted, 30 times a second.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

#define main room_test_main
#include "../room/room_test.cpp"
#undef main

#include "backends/backend.h"
#include "calib/hand_judge.h"
#include "common/config.h"
#include "common/room_calib.h"
#include "output/packet.h"

namespace {
fht::Quat quat_of(const Rigid& m) {  // rotation matrix -> quaternion, by the largest term
    const auto& r = m.r;
    double q[4] = {r[0][0] + r[1][1] + r[2][2], r[0][0] - r[1][1] - r[2][2], r[1][1] - r[0][0] - r[2][2], r[2][2] - r[0][0] - r[1][1]};
    const int k = static_cast<int>(std::max_element(q, q + 4) - q);
    const double s = std::sqrt(q[k] + 1) * 2;
    double w, x, y, z;
    if (k == 0) w = s / 4, x = (r[2][1] - r[1][2]) / s, y = (r[0][2] - r[2][0]) / s, z = (r[1][0] - r[0][1]) / s;
    else if (k == 1) w = (r[2][1] - r[1][2]) / s, x = s / 4, y = (r[0][1] + r[1][0]) / s, z = (r[0][2] + r[2][0]) / s;
    else if (k == 2) w = (r[0][2] - r[2][0]) / s, x = (r[0][1] + r[1][0]) / s, y = s / 4, z = (r[1][2] + r[2][1]) / s;
    else w = (r[1][0] - r[0][1]) / s, x = (r[0][2] + r[2][0]) / s, y = (r[1][2] + r[2][1]) / s, z = s / 4;
    fht::Quat o;
    o.w = float(w), o.x = float(x), o.y = float(y), o.z = float(z);
    return o;
}
fht::Pose pose_of(const Rigid& m) {
    fht::Pose p;
    p.position = {float(m.t[0]), float(m.t[1]), float(m.t[2])}, p.orientation = quat_of(m);
    return p;
}

int judge(const char* path, const char* room, const char* track) {
    HandJudge j;
    if (room) {
        const std::string r = room;
        const size_t s = r.rfind('/');
        RoomData d;
        if (!load_room_data(r.substr(0, s), std::strtoull(r.c_str() + s + 1, nullptr, 10), d)) return std::fprintf(stderr, "no room\n"), 1;
        j.use_room(d, 1);
    }
    FILE* f = std::fopen(path, "rb");
    FILE* tr = track ? std::fopen(track, "w") : nullptr;
    if (!f) return 1;
    int64_t t0 = 0, now = 0, last = 0;
    double shown[2] = {};
    j.log = [&](const std::string& s) { std::printf("%6.2f s  %s\n", double(now - t0) / 1e9, s.c_str()); };
    char m[4];
    std::vector<uint8_t> b;
    while (std::fread(m, 1, 4, f) == 4 && !std::memcmp(m, "HPRC", 4)) {
        uint8_t ok[4];
        vr::HmdMatrix34_t head;
        uint32_t n = 0;
        if (std::fread(&now, 8, 1, f) != 1 || std::fread(ok, 4, 1, f) != 1 || std::fread(&head, 48, 1, f) != 1 || std::fread(&n, 4, 1, f) != 1 || n > 65536) break;
        b.resize(n);
        if (std::fread(b.data(), 1, n, f) != n) break;
        if (!t0) t0 = now;
        fht::wire::Packet p;
        if (!fht::read_packet(b.data(), int(n), p) || (p.flags & fht::wire::kAhead)) continue;
        j.packet(p, head, ok[0], now, HandJudge::Mode::Play, 100);
        j.tick(now);
        for (int k = 0; k < 2; ++k)
            if (last && j.hands[k].confirmed && now - j.hands[k].seen_ns < 200000000) shown[k] += double(now - last) / 1e9;
        last = now;
        for (int k = 0; tr && k < 2; ++k)
            if (const Hand& h = j.hands[k]; h.have && h.seen_ns == now)
                std::fprintf(tr, "%lld %d %d %.3f %.4f %.4f %.4f %c\n", (long long)now, k, h.confirmed, h.stats.presence(), h.world.x, h.world.y, h.world.z, h.by ? h.by : '-');
    }
    if (tr) std::fclose(tr);
    std::fclose(f);
    std::printf("shown: left %.1f s, right %.1f s of %.1f s; stopped by the calibration: %d\n", shown[0], shown[1], double(now - t0) / 1e9, j.stopped_today);
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    std::string conf, learn, play, suspects, packets, packets_in, room, track;
    double from = 0, to = 1e9;
    std::vector<std::pair<std::string, std::string>> sets;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string a = argv[i], v = argv[i + 1];
        if (a == "--config") conf = v;
        else if (a == "--learn") learn = v;
        else if (a == "--play") play = v;
        else if (a == "--suspects") suspects = v;
        else if (a == "--packets") packets = v;
        else if (a == "--judge") packets_in = v;
        else if (a == "--room") room = v;
        else if (a == "--track") track = v;  // where each find is, packet by packet
        else if (a == "--from") from = std::stod(v);
        else if (a == "--to") to = std::stod(v);
        else if (a == "--set") sets.push_back({v.substr(0, v.find('=')), v.substr(v.find('=') + 1)});
        else return std::fprintf(stderr, "unknown argument %s\n", a.c_str()), 2;
    }
    if (!packets_in.empty()) return judge(packets_in.c_str(), room.empty() ? nullptr : room.c_str(), track.empty() ? nullptr : track.c_str());
    fht::Config cfg;
    if (!cfg.load(conf)) return std::fprintf(stderr, "no config\n"), 1;
    for (const auto& s : sets) cfg.set(s.first, s.second);
    const Rec rec(learn.empty() ? play : learn);
    fht::CameraRig rig;
    for (int k = 0; k < 2; ++k) {
        fht::CameraCalibration c;
        const RoomView& v = rec.cam[k];
        c.name = k ? "slam_right" : "slam_left", c.calibrated = true, c.width = v.width, c.height = v.height;
        c.kb4.fx = v.fx, c.kb4.fy = v.fy, c.kb4.cx = v.cx, c.kb4.cy = v.cy;
        for (int i = 0; i < 4; ++i) c.kb4.k[i] = v.k[i];
        c.head_from_camera = pose_of(rec.head_cam[k]);
        rig.cameras.push_back(c);
    }
    std::string note, e;
    const std::string name = fht::resolve_backend("umetrack", cfg, note);
    auto backend = fht::make_backend(name);
    if (!backend || !backend->init(rig, cfg, e)) return std::fprintf(stderr, "backend %s: %s\n", name.c_str(), e.c_str()), 1;
    // the pairs with a picture (not a dark exposure)
    struct Pair { RoomView v[2]; Rigid head; int64_t t; };
    std::vector<Pair> pairs;
    for (const auto& s : rec.shots) {
        if (s.cam != 0) continue;
        const Rec::Shot* r = nullptr;
        for (const auto& q : rec.shots)
            if (q.cam == 1 && (!r || std::llabs(q.t - s.t) < std::llabs(r->t - s.t))) r = &q;
        Pair p;
        if (!r || std::llabs(r->t - s.t) > 150000000 || !rec.view(s, p.v[0]) || !rec.view(*r, p.v[1])) continue;
        p.head = p.v[0].room_from_camera * rec.head_cam[0].inverse(), p.t = s.t;
        pairs.push_back(std::move(p));
    }
    std::fprintf(stderr, "%s: %zu pairs of pictures over %.0f s, backend %s\n", rec.dir.c_str(), pairs.size(), double(pairs.back().t - pairs[0].t) / 1e9, name.c_str());
    if (!learn.empty()) fht::calib::set_phase(fht::calib::kHidden);
    FILE* out = packets.empty() ? nullptr : std::fopen(packets.c_str(), "wb");
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    const int64_t t0 = pairs[0].t;
    size_t k = 0;
    uint32_t seq = 0;
    for (int n = 0;; ++n) {
        const int64_t dt = int64_t(n) * 33333333LL;
        std::this_thread::sleep_until(start + std::chrono::nanoseconds(dt));
        while (k + 1 < pairs.size() && pairs[k + 1].t - t0 <= dt) ++k;
        if (dt > pairs.back().t - t0 + 200000000) break;
        const double at = double(dt) / 1e9;
        if (at < from || at > to) continue;
        const Pair& p = pairs[k];
        fht::BackendInput in;
        for (int c = 0; c < 2; ++c) {
            fht::CameraFrame f;
            f.camera_index = c, f.width = f.stride = p.v[c].width, f.height = p.v[c].height, f.data = p.v[c].luma.data(), f.timestamp_ns = t0 + dt;
            in.frames.push_back(f);
        }
        in.head = pose_of(p.head), in.head_valid = true;
        const fht::BackendOutput o = backend->process(in);
        if (!out) continue;
        fht::HandFrame h[2];
        for (int s = 0; s < 2; ++s) {
            h[s].hand = o.hands[s], h[s].hand.side = s ? fht::Side::Right : fht::Side::Left;
            for (auto& j : h[s].hand.joints) j.pose = in.head * j.pose;  // to the room
        }
        fht::wire::Packet w = fht::make_packet(h[0], h[1], seq++, t0 + dt);
        w.flags |= fht::wire::kRoomSpace;
        uint8_t b[fht::kWireBytes];
        const uint32_t len = static_cast<uint32_t>(fht::encode_packet(w, b));
        const int64_t now = t0 + dt;
        const uint8_t ok[4] = {1, 0, 0, 0};
        float m[12];
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) m[4 * i + j] = float(p.head.r[i][j]);
            m[4 * i + 3] = float(p.head.t[i]);
        }
        std::fwrite("HPRC", 1, 4, out), std::fwrite(&now, 8, 1, out), std::fwrite(ok, 1, 4, out), std::fwrite(m, 4, 12, out);
        std::fwrite(&len, 4, 1, out), std::fwrite(b, 1, len, out);
    }
    if (out) std::fclose(out);
    if (!suspects.empty())
        if (FILE* f = std::fopen(suspects.c_str(), "w")) {
            std::fprintf(f, "runs %d\n", fht::calib::runs());
            for (const auto& s : fht::calib::suspects())
                std::fprintf(f, "suspect %.4f %.4f %.4f %.5f %.5f %.5f %d %.3f %.3f\n", s.eye[0], s.eye[1], s.eye[2], s.dir[0], s.dir[1], s.dir[2], s.hits, s.palm, s.check);
            std::fclose(f);
        }
    return 0;
}
