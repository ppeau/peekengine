#include "room/room_finder.h"

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <opencv2/calib3d.hpp>
#include <opencv2/features2d.hpp>
#include <opencv2/flann.hpp>
#include <opencv2/imgproc.hpp>

namespace peek {
namespace {
constexpr double kFocal = 325;       // pixels, to give errors in normalized coordinates a size
constexpr int kMaxPoints = 30000;    // about 4 MB
constexpr int kMaxPerView = 1500;
constexpr double kViewTurn = 0.05, kViewMove = 0.05;  // 3 degrees, 5 cm: a new viewpoint
constexpr int kSidePoints = 400, kSideViews = 2, kSideViewsThin = 5;  // a side is learned: 400 points from 2 views, or 5 views
constexpr double kBareAfter = 5;  // seconds
constexpr uint32_t kMagic1 = 0x314d4f52, kMagic = 0x324d4f52;  // "ROM1" (without the sides), "ROM2"
constexpr uint32_t kMagicCells = 0x4c4c4543;  // "CELL": the 15 parts, after the points (an older version doesn't read that far)

struct Feats {
    std::vector<cv::Point2d> uv;  // normalized (undistorted)
    cv::Mat des;                  // CV_32F, one row each
};

Feats features(const RoomView& v) {
    Feats f;
    if (v.width <= 0 || v.height <= 0 || v.luma.size() < size_t(v.width) * v.height) return f;
    const cv::Mat im(v.height, v.width, CV_8U, const_cast<uint8_t*>(v.luma.data()));
    if (cv::mean(im)[0] < 25) return f;  // a dark exposure (the controllers' lights), or a dark room
    cv::Mat mask = cv::Mat::zeros(im.size(), CV_8U), soft, bright, eq;
    cv::circle(mask, {v.width / 2, v.height / 2}, int(v.height * 0.47), 255, -1);
    cv::blur(im, soft, {15, 15});
    cv::dilate(soft > 200, bright, cv::Mat::ones(25, 25, CV_8U));
    mask.setTo(0, bright);
    cv::createCLAHE(3.0, {8, 8})->apply(im, eq);
    std::vector<cv::KeyPoint> kp;
    cv::SIFT::create(4000, 3, 0.01)->detectAndCompute(eq, mask, kp, f.des);
    if (kp.empty()) return f;
    std::vector<cv::Point2d> px;
    px.reserve(kp.size());
    for (const auto& k : kp) px.emplace_back(k.pt);
    const cv::Matx33d K(v.fx, 0, v.cx, 0, v.fy, v.cy, 0, 0, 1);
    cv::fisheye::undistortPoints(px, f.uv, K, cv::Vec4d(v.k[0], v.k[1], v.k[2], v.k[3]));
    return f;
}
cv::Matx34d proj(const Rigid& camera_from_room) {
    cv::Matx34d m;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) m(i, j) = camera_from_room.r[i][j];
        m(i, 3) = camera_from_room.t[i];
    }
    return m;
}
// Turn between two rotations, in radians.
double angle(const Rigid& a, const Rigid& b) {
    double tr = 0;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) tr += a.r[i][j] * b.r[i][j];
    return std::acos(std::clamp((tr - 1) / 2, -1.0, 1.0));
}
double dist(const std::array<double, 3>& a, const std::array<double, 3>& b) {
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}
double median(std::vector<double> v) {
    if (v.empty()) return 0;
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    return v[v.size() / 2];
}
}  // namespace

Rigid Rigid::inverse() const {
    Rigid o;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) o.r[i][j] = r[j][i];
        o.t[i] = -(r[0][i] * t[0] + r[1][i] * t[1] + r[2][i] * t[2]);
    }
    return o;
}
Rigid Rigid::operator*(const Rigid& b) const {
    Rigid o;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) o.r[i][j] = r[i][0] * b.r[0][j] + r[i][1] * b.r[1][j] + r[i][2] * b.r[2][j];
    const auto p = apply(b.t[0], b.t[1], b.t[2]);
    for (int i = 0; i < 3; ++i) o.t[i] = p[i];
    return o;
}

double RoomSides::look(const std::array<double, 3>& r) const {
    return std::remainder(std::atan2(r[2], r[0]) - front, 2 * M_PI) / (kSideTurn * kSides / 2);
}
int RoomSides::side(double look) {
    if (std::fabs(look) > 1.3) return -1;  // over 80 degrees away
    return std::clamp(static_cast<int>(std::floor((look + 1) / 2 * kSides)), 0, kSides - 1);
}

int RoomSides::row(double pitch) { return pitch > kUp ? 0 : pitch < kDown ? 2 : 1; }
int RoomSides::cell(double look, double pitch) {
    const int s = side(look);
    return s < 0 ? -1 : row(pitch) * kSides + s;
}

struct RoomMap::Impl {
    RoomSides sides;
    int32_t side_views[RoomSides::kCells] = {}, side_points[RoomSides::kCells] = {};
    double side_poor[RoomSides::kCells] = {};  // seconds looked at with too little to recognise
    std::chrono::steady_clock::time_point poor_at;
    void too_little(int side) {
        const auto now = std::chrono::steady_clock::now();
        const double dt = std::chrono::duration<double>(now - poor_at).count();
        if (sides.poor && side >= 0) side_poor[side] += std::min(dt, 1.0);
        sides.poor = true, poor_at = now;
        if (side >= 0 && side_poor[side] >= kBareAfter && sides.state[side] == RoomSides::ToSee) sides.state[side] = RoomSides::Bare;
    }
    static bool enough(int views, int points) { return (views >= kSideViews && points >= kSidePoints) || views >= kSideViewsThin; }
    void count_side(int s) {  // up, ahead and down together: that is what finds the room again
        int v = 0, p = 0;
        for (int i = s; i < RoomSides::kCells; i += RoomSides::kSides) v += side_views[i], p += side_points[i];
        sides.turned[s] = enough(v, p);
    }
    uint64_t id = 0;
    std::vector<cv::Point3f> pts;
    cv::Mat des;                 // CV_32F
    std::vector<Rigid> seen;     // the viewpoints learned from (left camera, fingerprint's space)
    mutable std::unique_ptr<cv::flann::Index> index;
};

RoomMap::RoomMap() : d_(new Impl) { cv::setNumThreads(2); }
RoomMap::~RoomMap() = default;
void RoomMap::clear() { d_.reset(new Impl); }
static uint64_t new_id() {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}
void RoomMap::start() { clear(), d_->id = new_id(); }
size_t RoomMap::points() const { return d_->pts.size(); }
int RoomMap::views() const { return static_cast<int>(d_->seen.size()); }
uint64_t RoomMap::id() const { return d_->id; }
const RoomSides& RoomMap::sides() const { return d_->sides; }

int RoomMap::learn(const RoomView& left, const RoomView& right, const Rigid& map_from_room, double pitch) {
    if (static_cast<int>(d_->pts.size()) >= kMaxPoints) return 0;
    const Rigid at = map_from_room * left.room_from_camera, at_r = map_from_room * right.room_from_camera;
    // the head's right: from the left camera to the right one
    const std::array<double, 3> to_right = {at_r.t[0] - at.t[0], at_r.t[1] - at.t[1], at_r.t[2] - at.t[2]};
    RoomSides& sd = d_->sides;
    if (!sd.have_front) sd.front = std::atan2(to_right[2], to_right[0]), sd.have_front = true;
    const int side = RoomSides::cell(sd.look(to_right), pitch);
    for (const Rigid& s : d_->seen)
        if (angle(s, at) < kViewTurn && dist({s.t[0], s.t[1], s.t[2]}, {at.t[0], at.t[1], at.t[2]}) < kViewMove) return sd.poor = false, 0;
    const Feats l = features(left), r = features(right);
    if (l.des.rows < 50 || r.des.rows < 50) return d_->too_little(side), 0;
    std::vector<cv::DMatch> m;
    cv::BFMatcher(cv::NORM_L2, true).match(l.des, r.des, m);
    const Rigid lc = left.room_from_camera.inverse(), rc = right.room_from_camera.inverse();
    cv::Mat a(2, static_cast<int>(m.size()), CV_64F), b(2, static_cast<int>(m.size()), CV_64F), X;
    for (int i = 0; i < static_cast<int>(m.size()); ++i) {
        const auto &p = l.uv[m[i].queryIdx], &q = r.uv[m[i].trainIdx];
        a.at<double>(0, i) = p.x, a.at<double>(1, i) = p.y, b.at<double>(0, i) = q.x, b.at<double>(1, i) = q.y;
    }
    if (m.empty()) return d_->too_little(side), 0;
    cv::triangulatePoints(proj(lc), proj(rc), a, b, X);
    std::vector<std::pair<float, int>> good;  // match distance, match
    std::vector<cv::Point3f> pos(m.size());
    for (int i = 0; i < static_cast<int>(m.size()); ++i) {
        const double w = X.at<double>(3, i);
        if (std::fabs(w) < 1e-9) continue;
        const double x = X.at<double>(0, i) / w, y = X.at<double>(1, i) / w, z = X.at<double>(2, i) / w;
        const auto cl = lc.apply(x, y, z), cr = rc.apply(x, y, z);
        if (cl[2] < 0.2 || cl[2] > 6 || cr[2] < 0.2) continue;
        const auto &p = l.uv[m[i].queryIdx], &q = r.uv[m[i].trainIdx];
        if (std::hypot(cl[0] / cl[2] - p.x, cl[1] / cl[2] - p.y) * kFocal > 1) continue;
        if (std::hypot(cr[0] / cr[2] - q.x, cr[1] / cr[2] - q.y) * kFocal > 1) continue;
        const auto g = map_from_room.apply(x, y, z);
        pos[i] = {float(g[0]), float(g[1]), float(g[2])};
        good.push_back({m[i].distance, i});
    }
    if (good.size() < 60) return d_->too_little(side), 0;  // blurred, or nothing to hold on to: another view
    std::sort(good.begin(), good.end());
    good.resize(std::min<size_t>({good.size(), kMaxPerView, kMaxPoints - d_->pts.size()}));
    for (const auto& [d, i] : good) d_->pts.push_back(pos[i]), d_->des.push_back(l.des.row(m[i].queryIdx));
    if (!d_->id) d_->id = new_id();
    d_->seen.push_back(at);
    sd.poor = false;
    if (side >= 0) {
        const int v = ++d_->side_views[side], p = d_->side_points[side] += static_cast<int>(good.size());
        if (Impl::enough(v, p)) sd.state[side] = RoomSides::Learned;
        d_->count_side(side % RoomSides::kSides);
    }
    d_->index.reset();
    return static_cast<int>(good.size());
}

bool RoomMap::locate(const RoomView& v, Rigid& out, int& inliers) const {
    if (d_->pts.size() < 100) return false;
    const Feats f = features(v);
    if (f.des.rows < 20) return false;
    if (!d_->index) d_->index.reset(new cv::flann::Index(d_->des, cv::flann::KDTreeIndexParams(4)));
    // The same spot, learned from several viewpoints, is in the map several times: the best match must beat the best
    // one of ANOTHER spot (over 5 cm away).
    constexpr int kNear = 6;
    cv::Mat idx, d2;
    d_->index->knnSearch(f.des, idx, d2, kNear, cv::flann::SearchParams(96));
    std::vector<cv::Point3f> obj;
    std::vector<cv::Point2d> img;
    for (int i = 0; i < f.des.rows; ++i) {
        const int a = idx.at<int>(i, 0);
        if (a < 0) continue;
        double other = -1;
        for (int j = 1; j < kNear && other < 0; ++j) {
            const int b = idx.at<int>(i, j);
            if (b >= 0 && cv::norm(d_->pts[a] - d_->pts[b]) > 0.05) other = d2.at<float>(i, j);
        }
        if (other >= 0 && d2.at<float>(i, 0) > 0.64 * other) continue;  // (0.8 squared)
        obj.push_back(d_->pts[a]), img.push_back(f.uv[i]);
    }
    if (obj.size() < 20) return false;
    cv::Mat rv, tv, inl;
    if (!cv::solvePnPRansac(obj, img, cv::Matx33d::eye(), cv::noArray(), rv, tv, false, 1000, float(1.5 / kFocal), 0.99, inl,
                            cv::SOLVEPNP_SQPNP) || inl.rows < 20)
        return false;
    std::vector<cv::Point3f> o;
    std::vector<cv::Point2d> m;
    for (int i = 0; i < inl.rows; ++i) o.push_back(obj[inl.at<int>(i)]), m.push_back(img[inl.at<int>(i)]);
    cv::solvePnPRefineLM(o, m, cv::Matx33d::eye(), cv::noArray(), rv, tv);
    cv::Matx33d R;
    cv::Rodrigues(rv, R);
    Rigid c;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) c.r[i][j] = R(i, j);
        c.t[i] = tv.at<double>(i);
    }
    out = c.inverse(), inliers = inl.rows;
    return true;
}

bool RoomMap::save(const std::string& path) const {
    const std::string tmp = path + ".new";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    const uint32_t head[4] = {kMagic, uint32_t(d_->pts.size()), uint32_t(d_->seen.size()), 128};
    bool ok = std::fwrite(head, sizeof head, 1, f) == 1 && std::fwrite(&d_->id, 8, 1, f) == 1;
    const RoomSides& sd = d_->sides;
    const double front[2] = {sd.have_front ? 1.0 : 0.0, sd.front};
    // what a version with five parts reads: each direction, whatever the row
    uint8_t old[RoomSides::kSides] = {};
    int32_t ov[RoomSides::kSides] = {}, op[RoomSides::kSides] = {};
    for (int i = 0; i < RoomSides::kCells; ++i) {
        const int s = i % RoomSides::kSides;
        ov[s] += d_->side_views[i], op[s] += d_->side_points[i];
        old[s] = sd.side_learned(s) ? RoomSides::Learned : sd.side_is(s, RoomSides::Bare) ? RoomSides::Bare : RoomSides::ToSee;
    }
    ok = ok && std::fwrite(front, sizeof front, 1, f) == 1 && std::fwrite(old, sizeof old, 1, f) == 1 &&
         std::fwrite(ov, sizeof ov, 1, f) == 1 && std::fwrite(op, sizeof op, 1, f) == 1;
    for (const Rigid& s : d_->seen) ok = ok && std::fwrite(&s, sizeof s, 1, f) == 1;
    for (size_t i = 0; i < d_->pts.size() && ok; ++i) {
        uint8_t q[128];
        const float* p = d_->des.ptr<float>(int(i));
        for (int k = 0; k < 128; ++k) q[k] = cv::saturate_cast<uint8_t>(p[k]);  // SIFT's are 0..255 already
        ok = std::fwrite(&d_->pts[i], 12, 1, f) == 1 && std::fwrite(q, 128, 1, f) == 1;
    }
    ok = ok && std::fwrite(&kMagicCells, 4, 1, f) == 1 && std::fwrite(sd.state, sizeof sd.state, 1, f) == 1 &&
         std::fwrite(d_->side_views, sizeof d_->side_views, 1, f) == 1 && std::fwrite(d_->side_points, sizeof d_->side_points, 1, f) == 1;
    ok = ok && std::fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok = std::fclose(f) == 0 && ok;
    if (!ok || std::rename(tmp.c_str(), path.c_str()) != 0) return std::remove(tmp.c_str()), false;
    return true;
}

bool RoomMap::load(const std::string& path) {
    clear();
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    uint32_t head[4] = {};
    uint64_t id = 0;
    bool ok = std::fread(head, sizeof head, 1, f) == 1 && std::fread(&id, 8, 1, f) == 1 && (head[0] == kMagic || head[0] == kMagic1) &&
              head[1] <= uint32_t(kMaxPoints) && head[2] <= 10000 && head[3] == 128;
    RoomSides& sd = d_->sides;
    if (ok && head[0] == kMagic) {
        double front[2] = {};
        uint8_t old[RoomSides::kSides] = {};
        int32_t v[2 * RoomSides::kSides] = {};
        ok = std::fread(front, sizeof front, 1, f) == 1 && std::fread(old, sizeof old, 1, f) == 1 && std::fread(v, sizeof v, 1, f) == 1;
        sd.have_front = front[0] != 0, sd.front = front[1];
        for (int i = 0; i < RoomSides::kSides; ++i)  // (learned with five parts: straight ahead; the 15 are read below)
            if (old[i] <= RoomSides::Bare) sd.state[RoomSides::kSides + i] = RoomSides::State(old[i]);
    } else if (ok && head[1] >= 2500 && head[2] >= 12) {  // learned before the sides were counted, and enough
        std::fill(sd.state + RoomSides::kSides, sd.state + 2 * RoomSides::kSides, RoomSides::Learned);
    }
    if (ok) {
        d_->seen.resize(head[2]), d_->pts.resize(head[1]);
        d_->des.create(int(head[1]), 128, CV_32F);
        for (Rigid& s : d_->seen) ok = ok && std::fread(&s, sizeof s, 1, f) == 1;
        for (size_t i = 0; i < d_->pts.size() && ok; ++i) {
            uint8_t q[128];
            ok = std::fread(&d_->pts[i], 12, 1, f) == 1 && std::fread(q, 128, 1, f) == 1;
            float* p = d_->des.ptr<float>(int(i));
            for (int k = 0; k < 128; ++k) p[k] = q[k];
        }
        d_->id = id;
        uint32_t magic = 0;
        RoomSides::State st[RoomSides::kCells];
        if (ok && std::fread(&magic, 4, 1, f) == 1 && magic == kMagicCells && std::fread(st, sizeof st, 1, f) == 1 &&
            std::fread(d_->side_views, sizeof d_->side_views, 1, f) == 1 && std::fread(d_->side_points, sizeof d_->side_points, 1, f) == 1)
            for (int i = 0; i < RoomSides::kCells; ++i) sd.state[i] = st[i] <= RoomSides::Bare ? st[i] : RoomSides::ToSee;
        for (int i = 0; i < RoomSides::kSides; ++i) d_->count_side(i);
    }
    std::fclose(f);
    if (!ok) clear();
    return ok;
}

bool combine_moves(const std::vector<Rigid>& moves, const std::array<double, 3>& near, int min_agree, RoomMove& out) {
    // Each picture's move, kept to its turn around the vertical; they are compared by where they put `near`.
    struct M { double yaw, tilt; std::array<double, 3> p; };
    std::vector<M> v;
    for (const Rigid& m : moves) {
        const double yaw = std::atan2(m.r[0][2] - m.r[2][0], m.r[0][0] + m.r[2][2]);
        Rigid y;
        y.r[0][0] = y.r[2][2] = std::cos(yaw), y.r[0][2] = std::sin(yaw), y.r[2][0] = -std::sin(yaw);
        v.push_back({yaw, angle(y, m) * 57.29578, m.apply(near[0], near[1], near[2])});
    }
    out = RoomMove{};
    out.used = static_cast<int>(v.size());
    if (v.empty()) return false;
    // the picture most of the others agree with, then the middle of those (3 cm, 2 degrees)
    auto turn = [](double a, double b) { return std::remainder(a - b, 2 * M_PI); };
    std::vector<int> best;
    for (const M& c : v) {
        std::vector<int> in;
        for (int i = 0; i < static_cast<int>(v.size()); ++i)
            if (dist(v[i].p, c.p) < 0.03 && std::fabs(turn(v[i].yaw, c.yaw)) < 0.035) in.push_back(i);
        if (in.size() > best.size()) best = in;
    }
    out.agree = static_cast<int>(best.size());
    std::vector<double> c[3], y, tl, sp;
    const double y0 = v[best[0]].yaw;
    for (int i : best) {
        for (int k = 0; k < 3; ++k) c[k].push_back(v[i].p[k]);
        y.push_back(turn(v[i].yaw, y0)), tl.push_back(v[i].tilt);
    }
    const std::array<double, 3> p = {median(c[0]), median(c[1]), median(c[2])};
    const double yaw = y0 + median(y);
    for (int i : best) sp.push_back(dist(v[i].p, p));
    out.spread_m = median(sp), out.tilt_deg = median(tl);
    Rigid& r = out.map_from_room;
    r.r[0][0] = r.r[2][2] = std::cos(yaw), r.r[0][2] = std::sin(yaw), r.r[2][0] = -std::sin(yaw);
    const auto q = r.apply(near[0], near[1], near[2]);
    for (int k = 0; k < 3; ++k) r.t[k] = p[k] - q[k];
    return out.agree >= min_agree && out.agree * 2 >= out.used && out.tilt_deg < 3;
}

}  // namespace peek
