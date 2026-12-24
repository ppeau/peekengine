// Keeps what an app put in the room (Zonepeek's zones, Handpeek's room calibration) where it was, whatever SteamVR does
// with its tracking space (which moves when SteamVR restarts, and whose room id changes even when nothing moved): the
// room is recognised by the headset's lower cameras (room/room_finder.h), from a fingerprint learned once. Works
// anywhere; no point to touch.
//
// The rooms are shared by the apps, in ~/.config/peekengine: room.map (the one used last) and room-<id>.map (the
// others). Learned by one app, known by all; an app sees within 2 s that another one learned or found a room.
//
// One low-priority thread. The cameras' pictures come from the shared tracker (tracker/frames_shm.h), which is asked for
// only while learning or checking. A check: at start, when SteamVR's room id changes, when the tracking
// jumps or comes back, and every 2 minutes while a zone can open (only if that takes the cameras from no one).
#pragma once
#include <dirent.h>
#include <stdarg.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <openvr.h>

#include "room/room_finder.h"
#include "tracker/frames_shm.h"

namespace peek {

class RoomKeeper {
public:
    enum class State { NoMap, Checking, LookAround, Found, NotFound, HandpeekBusy, NoCamera };
    struct Status {
        State state = State::NoMap;
        unsigned long long room = 0;  // the fingerprint's id (0: none)
        peek::Rigid map_from_room;    // SteamVR's raw space now -> the fingerprint's space (state Found)
        peek::RoomSides sides;        // what of the room is learned
        bool learning = false;
        bool cameras = true;          // false: wanted, but Handpeek 1 has them
        bool pictures = true;         // false: wanted, but none came for a while
        int change = 0;               // counts up when the state, the room or the move changes
        bool usable() const { return state == State::Found; }
    };

    // app: its name (it asks for the pictures under it). old_map: where the app kept its fingerprint before the rooms were
    // shared: taken over if there is no shared one yet. dir: for tests.
    void start(const std::string& app, const std::string& old_map, std::function<void(const std::string&)> log,
               const std::string& dir = "") {
        client_ = "frames." + app, log_ = std::move(log);
        const char* h = getenv("HOME");
        dir_ = !dir.empty() ? dir : std::string(h ? h : ".") + "/.config/peekengine";
        if (dir.empty()) mkdir(dir_.substr(0, dir_.rfind('/')).c_str(), 0755), mkdir(dir_.c_str(), 0755);
        path_ = dir_ + "/room.map";
        if (!old_map.empty() && access(path_.c_str(), F_OK) != 0) take_over(old_map);
        th_ = std::thread([this] { run(); });
    }
    void stop() {
        stop_ = true;
        if (th_.joinable()) th_.join();
    }
    ~RoomKeeper() { stop(); }

    Status status() const {
        std::lock_guard<std::mutex> l(m_);
        return st_;
    }
    // The room matters right now: it is checked every 2 minutes.
    void in_use(bool b) { in_use_ = b; }
    // The app shows nothing now: no more checks or new tries (they use the cameras). A search under way ends as usual.
    void paused(bool b) { paused_ = b; }
    // There is something to put in place. Without it, the room isn't looked for (no cameras, nothing on the panel).
    void needed(bool b) { needed_ = b; }
    // The editor opens. fresh: learn this room from nothing (the saved fingerprint stays on disk until keep_learned).
    // Returns when it is done: status() is up to date. (May wait for the picture being looked at: under a second.)
    void learn(bool fresh) { command(fresh ? Cmd::LearnFresh : Cmd::LearnMore); }
    // Looks for the room now, among all the known ones, unless it is found already: before learning a "new" one, so the
    // same place never gets a second fingerprint. When it returns, status() is Found, NoMap (none known) or Checking;
    // NotFound comes only from this search.
    void search() { command(Cmd::Search); }
    // The editor closed with "Done": the fingerprint is saved, and learned further for a while if it is thin.
    void keep_learned() { command(Cmd::Keep); }
    // "Cancel": back to the saved fingerprint.
    void forget_learned() { command(Cmd::Forget); }

private:
    enum class Cmd { None, Search, LearnFresh, LearnMore, Keep, Forget };
    static constexpr int64_t kSec = 1000000000LL;

    void command(Cmd c) {
        std::lock_guard<std::mutex> one(cmd_one_);
        cmd_ = c;
        for (int i = 0; i < 300 && cmd_ != Cmd::None && !stop_; ++i) usleep(10000);
    }
    void say(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
        char b[400];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(b, sizeof b, fmt, ap);
        va_end(ap);
        log_(b);
    }
    template <class F>
    void set(F f) {
        std::lock_guard<std::mutex> l(m_);
        const State s = st_.state;
        const unsigned long long r = st_.room;
        f(st_);
        if (st_.state != s || st_.room != r) ++st_.change;
    }
    void state(State s) { set([&](Status& x) { x.state = s; }); }
    static bool sh(const char* c) { return system(c) == 0; }
    static bool active(const char* unit) {
        return sh((std::string("systemctl --user --quiet is-active ") + unit + ".service 2>/dev/null").c_str());
    }

    // ---- the move found last, kept while this SteamVR runs: an app opened again has its things at once (and
    // checks them); also when the cameras are taken.
    std::string session_path() const { return peek::hands_run("peek-room"); }
    static std::string session_key(unsigned long long universe, unsigned long long room) {
        char b[160];
        std::string pid;
        if (FILE* p = popen("pgrep -xo vrserver", "r")) {
            if (fgets(b, sizeof b, p)) pid = b;
            pclose(p);
        }
        std::snprintf(b, sizeof b, "%ld %llu %llu", atol(pid.c_str()), universe, room);
        return b;
    }
    void save_session() {
        const Status s = status();
        if (FILE* f = fopen(session_path().c_str(), "w")) {
            fprintf(f, "%s\n", session_key(universe_, s.room).c_str());
            const peek::Rigid& r = s.map_from_room;
            for (int i = 0; i < 3; ++i) fprintf(f, "%.9f %.9f %.9f %.6f\n", r.r[i][0], r.r[i][1], r.r[i][2], r.t[i]);
            fclose(f);
        }
    }
    bool load_session(peek::Rigid& r) {
        FILE* f = fopen(session_path().c_str(), "r");
        if (!f) return false;
        char b[160] = {};
        bool ok = fgets(b, sizeof b, f) && session_key(universe_, map_.id()) + "\n" == b;
        for (int i = 0; i < 3; ++i)
            ok = ok && fscanf(f, "%lf %lf %lf %lf", &r.r[i][0], &r.r[i][1], &r.r[i][2], &r.t[i]) == 4;
        fclose(f);
        return ok;
    }

    // ---- the rooms' files
    static long long mtime(const std::string& p) {
        struct stat st {};
        return stat(p.c_str(), &st) == 0 ? st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0;
    }
    void take_over(const std::string& old) {
        FILE *in = fopen(old.c_str(), "rb"), *out = in ? fopen((path_ + ".new").c_str(), "wb") : nullptr;
        bool ok = out != nullptr;
        char b[65536];
        for (size_t n; ok && (n = fread(b, 1, sizeof b, in)) > 0;) ok = fwrite(b, 1, n, out) == n;
        if (out && fclose(out) != 0) ok = false;
        if (in) fclose(in);
        if (ok) rename((path_ + ".new").c_str(), path_.c_str());
        else unlink((path_ + ".new").c_str());
    }
    std::string other_path(uint64_t id) const { return dir_ + "/room-" + std::to_string(id) + ".map"; }
    // The room in room.map steps aside for the one now in map_ (just learned, or found among the others).
    void make_current() {
        peek::RoomMap old;
        if (old.load(path_) && old.id() != map_.id()) rename(path_.c_str(), other_path(old.id()).c_str());
    }
    // The next known room not tried in this search, into map_. false: none left.
    bool next_room() {
        std::vector<std::string> all{path_};
        if (DIR* d = opendir(dir_.c_str())) {
            while (dirent* e = readdir(d)) {
                const std::string n = e->d_name;
                if (n.size() > 9 && n.compare(0, 5, "room-") == 0 && n.compare(n.size() - 4, 4, ".map") == 0) all.push_back(dir_ + "/" + n);
            }
            closedir(d);
        }
        for (const std::string& p : all) {
            peek::RoomMap m;
            if (!m.load(p) || std::find(tried_.begin(), tried_.end(), m.id()) != tried_.end()) continue;
            tried_.push_back(m.id());
            if (m.id() == map_.id()) return true;  // the only one: again
            if (!map_.load(p)) continue;
            say("room: trying another known room (%zu points)", map_.points());
            return true;
        }
        return false;
    }
    // Another app learned this room further, or has another one: room.map changed.
    void reload_if_changed(int64_t now) {
        if (now - reload_ns_ < 2 * kSec) return;
        reload_ns_ = now;
        const long long t = mtime(path_);
        if (t == mtime_ || !t) return;
        mtime_ = t;
        peek::RoomMap m;
        if (!m.load(path_)) return;
        if (m.id() == map_.id() && m.points() <= map_.points()) return;  // nothing new
        const bool same = m.id() == map_.id();
        if (!map_.load(path_)) return;
        set([&](Status& x) { x.sides = map_.sides(); });
        if (same) return;
        say("room: another app has a new one (%zu points)", map_.points());
        peek::Rigid r;
        checking_ = hidden_ = have_move_ = false;
        if (needed_ && load_session(r)) {  // it knows where the room is: nothing to look for
            have_move_ = true, next_check_ = now + 120 * kSec;
            set([&](Status& x) { x.state = State::Found, x.room = map_.id(), x.map_from_room = r, ++x.change; });
        } else {
            set([&](Status& x) { x.state = State::NoMap, x.room = map_.id(), ++x.change; });
        }
    }

    // ---- checks
    // hide: the app's things wait for the answer (the room may have moved); else they stay where they are meanwhile.
    // retry: not found before; a short look now and then, the panel keeps saying "not found".
    void check(const char* why, bool hide, bool retry = false) {
        if (!map_.points() || !needed_) return;
        if (!retry) say("room: checking (%s)", why);
        retry_ = retry, asked_ = false;
        checking_ = true, hidden_ = hidden_ || hide || !status().usable();
        moves_.clear(), looked_ns_ = 0, last_look_ = 0;
        if (!retry) tried_ = {map_.id()};
        if (hidden_ && !retry) state(State::Checking);
    }
    void found(const peek::RoomMove& m, const std::array<double, 3>& head) {
        const Status s = status();
        const auto a = m.map_from_room.apply(head[0], head[1], head[2]), b = s.map_from_room.apply(head[0], head[1], head[2]);
        const double off = std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
        const double turn = std::fabs(std::remainder(std::atan2(m.map_from_room.r[0][2], m.map_from_room.r[0][0]) -
                                                     std::atan2(s.map_from_room.r[0][2], s.map_from_room.r[0][0]), 2 * M_PI)) * 57.29578;
        // Within what the cameras can tell (measured: up to 14 mm between two checks when nothing moved): they
        // don't move.
        const bool same = s.room == map_.id() && have_move_ && off < 0.03 && turn < 1.0;
        set([&](Status& x) {
            x.state = State::Found, x.room = map_.id();
            if (!same) x.map_from_room = m.map_from_room, ++x.change;
        });
        say("room: found, %d of %d pictures agree (%.0f mm); %.0f mm and %.2f degrees from where it was%s", m.agree, m.used,
            m.spread_m * 1000, off * 1000, turn, same ? " (left as it is)" : ": put back in place");
        have_move_ = true;
        checking_ = hidden_ = false;
        next_check_ = peek::hands_now_ns() + 120 * kSec;
        if (s.room != map_.id()) {  // another known room than the last one: now the one in use
            make_current();
            if (access(other_path(map_.id()).c_str(), F_OK) == 0) rename(other_path(map_.id()).c_str(), path_.c_str());
            mtime_ = mtime(path_);
            set([&](Status& x) { x.sides = map_.sides(); });
        }
        save_session();
    }

    void do_command() {
        const Cmd c = cmd_;
        if (c == Cmd::None) return;
        const int64_t now = peek::hands_now_ns();
        if (c == Cmd::LearnMore) reload_ns_ = 0, reload_if_changed(now);
        if (c == Cmd::Search) {
            if (!status().usable()) check("asked for", true), asked_ = checking_;
            cmd_ = Cmd::None;
            return;
        }
        if (c == Cmd::LearnFresh) {
            map_.start();
            checking_ = hidden_ = false, have_move_ = true, learn_until_ = INT64_MAX;
            set([&](Status& x) { x.state = State::Found, x.room = map_.id(), x.map_from_room = peek::Rigid{}, x.sides = map_.sides(), ++x.change; });
            say("room: learning it from nothing");
        } else if (c == Cmd::LearnMore) {
            learn_until_ = INT64_MAX;
        } else if (c == Cmd::Keep) {
            save_map();
            learn_until_ = !map_.sides().done() ? now + 120 * kSec : 0;
            save_session();
        } else {
            learn_until_ = 0, checking_ = hidden_ = false;
            const unsigned long long was = map_.id();
            if (map_.load(path_) && map_.id() == was) {
                // the same room: only what was added goes
            } else {
                have_move_ = false;
                set([&](Status& x) { x.state = map_.points() ? State::Checking : State::NoMap, x.room = map_.id(); });
                check("the editor was cancelled", true);
            }
        }
        set([&](Status& x) { x.learning = learn_until_ != 0, x.sides = map_.sides(); });
        cmd_ = Cmd::None;
    }
    void save_map() {
        if (!map_.points()) return;
        make_current();
        if (!map_.save(path_)) say("room: can't save %s", path_.c_str());
        else say("room: saved, %zu points from %d views", map_.points(), map_.views());
        mtime_ = mtime(path_);
    }

    void run() {
        setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);  // after the game and the tracking
        universe_ = universe();
        mtime_ = mtime(path_);
        if (map_.load(path_)) {
            say("room: fingerprint of %zu points", map_.points());
            peek::Rigid r;
            if (!needed_) {
                set([&](Status& x) { x.sides = map_.sides(); });
            } else if (load_session(r)) {
                have_move_ = true;
                set([&](Status& x) { x.state = State::Found, x.room = map_.id(), x.map_from_room = r, x.sides = map_.sides(), ++x.change; });
                check("start, this SteamVR's last place in use meanwhile", false);
            } else {
                set([&](Status& x) { x.room = map_.id(), x.sides = map_.sides(); });
                check("start", true);
            }
        }
        peek::FramesReader reader;
        std::vector<peek::RoomView> v(2);
        while (!stop_) {
            do_command();
            const int64_t now = peek::hands_now_ns();
            watch(now);
            if (!learn_until_) reload_if_changed(now);
            if (!needed_ && !learn_until_) {
                if (status().state != State::NoMap) checking_ = hidden_ = false, have_move_ = false, state(State::NoMap);
            } else if (needed_ && !learn_until_ && !checking_ && map_.points() && status().state == State::NoMap) {
                check("there is something to put in place", true);
            }
            if (!checking_ && !paused_ && status().state == State::NotFound && now > next_check_) check("again", true, true);
            if (!checking_ && !learn_until_ && status().usable() && in_use_ && !paused_ && worn_ && now > next_check_) {
                // not if that would take the cameras from UmeFrame or Handpeek
                next_check_ = now + 120 * kSec;
                if (active("peek-tracker") || (!active("fht-trackerd") && !active("handpeek-tracker"))) check("every 2 minutes", false);
            }
            if (learn_until_ && now > learn_until_) stop_learning();
            const bool want = worn_ && (checking_ || learn_until_);
            if (!want) {
                if (beat_ns_) peek::tracker_client_leave(client_.c_str()), beat_ns_ = 0, reader.close();
                usleep(100000);
                continue;
            }
            ask(now);
            bool got = reader.read([&](const peek::FrameSetShm& f) {
                for (int i = 0; i < 2; ++i) copy(f.cam[i], v[i]);
            });
            if (!got) {
                give_up(now);
                usleep(20000);
                continue;
            }
            last_picture_ = now;
            if (!status().pictures) set([&](Status& x) { x.pictures = true; });
            const int64_t t = peek::hands_now_ns();
            if (checking_) look(v, t);
            else if (learn_until_) learn_from(v, t);
        }
        if (learn_until_ && learn_until_ != INT64_MAX) save_map();
        peek::tracker_client_leave(client_.c_str());
    }

    void ask(int64_t now) {
        if (now - beat_ns_ < kSec) return;
        if (!beat_ns_) last_picture_ = now;
        beat_ns_ = now;
        peek::tracker_client_beat(client_.c_str());
        if (now - started_ns_ < 5 * kSec) return;
        started_ns_ = now;
        handpeek_ = active("handpeek-tracker");
        set([&](Status& x) { x.cameras = !handpeek_; });
        if (!handpeek_ && !active("peek-tracker")) sh("systemctl --user start --no-block peek-tracker.service >/dev/null 2>&1");
    }
    // Too long without an answer.
    void give_up(int64_t now) {
        if (now - last_picture_ > 10 * kSec && status().pictures) set([&](Status& x) { x.pictures = false; });
        if (!checking_) return;
        const bool no_pictures = now - last_picture_ > 15 * kSec;
        if (handpeek_ || no_pictures) {
            if (hidden_ && !retry_) state(handpeek_ ? State::HandpeekBusy : State::NoCamera);  // and goes on asking
            else if (no_pictures) checking_ = false, next_check_ = now + 120 * kSec;
            return;
        }
    }
    void look(const std::vector<peek::RoomView>& v, int64_t now) {
        const State s = status().state;
        if (s == State::HandpeekBusy || s == State::NoCamera) state(State::Checking), looked_ns_ = 0;
        std::array<double, 3> head{};
        for (const auto& c : v) {
            peek::Rigid at;
            int n = 0;
            for (int k = 0; k < 3; ++k) head[k] = c.room_from_camera.t[k];
            if (map_.locate(c, at, n)) moves_.push_back(at * c.room_from_camera.inverse());
        }
        while (moves_.size() > 16) moves_.pop_front();
        const int64_t end = peek::hands_now_ns();
        looked_ns_ += last_look_ && now - last_look_ < 2 * kSec ? end - last_look_ : end - now;  // time really spent looking
        last_look_ = end;
        peek::RoomMove m;
        if (peek::combine_moves({moves_.begin(), moves_.end()}, head, 6, m)) return found(m, head);
        if (!hidden_) {
            if (looked_ns_ > 12 * kSec) checking_ = false, next_check_ = end + 120 * kSec, say("room: not seen well enough, left as it is");
        } else if (retry_ && looked_ns_ > 5 * kSec) {
            checking_ = false, next_check_ = end + 20 * kSec;
            if (!next_room()) tried_.clear(), next_room();  // the next try is with the next known room, round and round
        } else if (looked_ns_ > (tried_.size() > 1 ? 10 : asked_ ? 12 : 30) * kSec && next_room()) {
            moves_.clear(), looked_ns_ = 0, last_look_ = 0;
        } else if (looked_ns_ > (tried_.size() > 1 ? 10 : asked_ ? 12 : 30) * kSec) {
            say("room: not found (%zu pictures placed)", moves_.size());
            checking_ = false, next_check_ = end + 20 * kSec;
            state(State::NotFound);
        } else if (looked_ns_ > 6 * kSec && !retry_) {
            state(State::LookAround);
        }
    }
    void learn_from(const std::vector<peek::RoomView>& v, int64_t now) {
        const Status s = status();
        if (!s.usable()) return;
        vr::TrackedDevicePose_t p{};  // (the pictures are a few hundredths of a second old: near enough for its part)
        vr::VRSystem()->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseRawAndUncalibrated, 0, &p, 1);
        const double pitch = p.bPoseIsValid ? std::asin(std::clamp(-double(p.mDeviceToAbsoluteTracking.m[1][2]), -1.0, 1.0)) : 0;
        const int n = map_.learn(v[0], v[1], s.map_from_room, pitch);
        set([&](Status& x) { x.sides = map_.sides(); });
        if (!n) { usleep(150000); return; }
        if (learn_until_ != INT64_MAX && (map_.sides().done() || now > learn_until_)) stop_learning();
    }
    void stop_learning() {
        learn_until_ = 0;
        save_map();
        set([&](Status& x) { x.learning = false; });
        next_check_ = peek::hands_now_ns() + 120 * kSec;
    }

    static void copy(const peek::CameraFrame& c, peek::RoomView& o) {
        o.width = std::clamp(c.width, 0, peek::kFrameMaxW), o.height = std::clamp(c.height, 0, peek::kFrameMaxH);
        o.fx = c.fx, o.fy = c.fy, o.cx = c.cx, o.cy = c.cy;
        for (int i = 0; i < 4; ++i) o.k[i] = c.k[i];
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) o.room_from_camera.r[i][j] = c.room_from_camera[i][j];
            o.room_from_camera.t[i] = c.room_from_camera[i][3];
        }
        o.luma.assign(c.luma, c.luma + size_t(o.width) * o.height);
    }
    static unsigned long long universe() {
        return vr::VRSystem()->GetUint64TrackedDeviceProperty(vr::k_unTrackedDeviceIndex_Hmd, vr::Prop_CurrentUniverseId_Uint64);
    }
    // The reasons to check again: SteamVR's room id, a jump of the head, the tracking lost for a moment.
    void watch(int64_t now) {
        if (now - watched_ < 80000000) return;
        const int64_t gap = watched_ ? now - watched_ : 0;
        watched_ = now;
        const char* why = nullptr;
        vr::TrackedDevicePose_t p{};
        vr::VRSystem()->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseRawAndUncalibrated, 0, &p, 1);
        const bool ok = p.bPoseIsValid && p.eTrackingResult == vr::TrackingResult_Running_OK;
        const auto& m = p.mDeviceToAbsoluteTracking.m;
        const std::array<double, 3> h = {m[0][3], m[1][3], m[2][3]};
        if (!ok) {
            if (!lost_ns_) lost_ns_ = now;
        } else {
            if (lost_ns_ && now - lost_ns_ > kSec) why = "the tracking came back";
            else if (!lost_ns_ && gap && gap < 300000000 &&
                     std::hypot(h[0] - head_[0], h[1] - head_[1], h[2] - head_[2]) > 0.4) why = "the tracking jumped";
            lost_ns_ = 0, head_ = h;
        }
        worn_ = ok && vr::VRSystem()->GetTrackedDeviceActivityLevel(vr::k_unTrackedDeviceIndex_Hmd) != vr::k_EDeviceActivityLevel_Standby;
        const unsigned long long u = universe();
        if (u && u != universe_) say("room: SteamVR's room id is now %llu", u), universe_ = u, why = "SteamVR's room id changed";
        if (!why) return;
        if (learn_until_) {  // what is learned after this would be in another space
            say("room: %s while learning", why);
            if (learn_until_ != INT64_MAX) stop_learning();
        }
        check(why, true);
    }

    mutable std::mutex m_;
    std::mutex cmd_one_;
    Status st_;
    std::atomic<Cmd> cmd_{Cmd::None};
    std::atomic<bool> stop_{false}, in_use_{false}, needed_{true}, paused_{false};
    std::string path_, dir_, client_;
    std::function<void(const std::string&)> log_;
    std::thread th_;
    // the thread's own
    peek::RoomMap map_;
    std::deque<peek::Rigid> moves_;
    std::vector<uint64_t> tried_;  // the rooms tried in this search
    long long mtime_ = 0;          // room.map as this app last read or wrote it
    int64_t reload_ns_ = 0;
    unsigned long long universe_ = 0;
    std::array<double, 3> head_{};
    bool checking_ = false, hidden_ = false, have_move_ = false, worn_ = false, handpeek_ = false, retry_ = false, asked_ = false;
    int64_t looked_ns_ = 0, last_look_ = 0, next_check_ = 0, learn_until_ = 0, beat_ns_ = 0, started_ns_ = 0,
            last_picture_ = 0, watched_ = 0, lost_ns_ = 0;
};

}  // namespace peek
