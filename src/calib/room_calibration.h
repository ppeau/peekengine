// The room calibration, for every app built on peekengine: one procedure, one result, shared. Runs the steps
// (calib/calibration.h), tells the shared tracker what to measure, collects what it finds, has the room learned or found
// again (room/room_keeper.h), saves it all (calib/room_data.h) and puts it in place for the app's HandJudge whenever the room
// is recognised. The app draws card() and gives the controller's buttons.
//
// Files: ~/.config/peekengine/rooms/<id>.conf, the tracker's command file ~/.config/peekengine/calibrate (.live: what it
// sees while it measures, .result: its report), ~/.config/peekengine/stopped.<app> (false hands stopped today).
#pragma once
#include <openvr.h>
#include <sys/stat.h>
#include <time.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

#include "calib/calibration.h"
#include "calib/hand_judge.h"
#include "calib/room_card.h"
#include "calib/room_data.h"
#include "room/room_keeper.h"

namespace peek {

class RoomCalibration {
public:
    using C = Calibration;
    using Log = std::function<void(const std::string&)>;
    struct Buttons {
        bool menu = false;            // SteamVR's menu is open
        bool a = false, b = false;    // down
        bool held = false;            // fingers touch the controller
    };
    std::function<void()> restart_tracker = [] {
        if (std::system("systemctl --user restart --no-block peek-tracker.service >/dev/null 2>&1") != 0) {}
    };

    // conf: for tests (else ~/.config).
    RoomCalibration(const std::string& app, RoomKeeper& room, HandJudge& judge, Log log, const std::string& conf = "")
        : room_(room), judge_(judge), log_(std::move(log)) {
        const char* h = getenv("HOME");
        const std::string c = !conf.empty() ? conf : std::string(h ? h : ".") + "/.config";
        rooms_ = c + "/peekengine/rooms", old_rooms_ = c + "/handpeek/rooms";
        tracker_conf_ = c + "/peekengine/tracker.user.conf", command_ = c + "/peekengine/calibrate", count_ = c + "/peekengine/stopped." + app;
        judge_.log = log_;
        judge_.on_stopped = [this] { save_count(), changed_ = true; };
        load_count();
    }

    bool any() const { return any_room_data(rooms_) || any_room_data(old_rooms_); }
    // This room (its fingerprint's id) was calibrated.
    bool known(unsigned long long room) const {
        RoomData d;
        return read(room, d);
    }
    void start(int64_t now, bool draw = false) {
        command("idle");  // (whatever a run that was cut short left there)
        measure_ = C::Measure::None, measured_[1] = measured_[2] = false, lost_calib_ = false;
        calib_.start(now, draw), changed_ = true;
    }
    // From the app: the panel's button, or it quits.
    void cancel(const char* why) {
        if (!active()) return;
        const bool run = calib_.running();
        calib_.stop();
        if (run) undo(why);
        changed_ = true;
    }
    bool active() const { return calib_.step() != C::Step::Off; }  // it has a card to show, or waits for the menu to close
    bool running() const { return calib_.running(); }
    bool new_room() const { return calib_.new_room(); }
    bool in_place() const { return judge_.in_place; }
    const C& steps() const { return calib_; }
    CalibCard card() const { return calib_.card(); }
    std::string key() const { return calib_.key(); }               // changes when the card must be drawn again; empty: none
    bool changed() { const bool c = changed_; return changed_ = false, c; }  // since the last call: the panel must be drawn again
    HandJudge::Mode mode() const {
        const bool ok = st_.usable() || !run_room_;
        return calib_.measuring() == C::Measure::Hidden && ok ? HandJudge::Mode::Hidden
               : calib_.measuring() == C::Measure::Visible && st_.usable() ? HandJudge::Mode::Visible : HandJudge::Mode::Play;
    }
    RoomCard panel() const {
        using K = RoomKeeper::State;
        RoomCard p;
        p.things = judge_.things(), p.stopped = judge_.stopped_today;
        p.parts = parts_.empty() ? -1 : RoomData{{}, {}, 0, true, parts_, {}}.parts_seen();
        if (running()) p.state = RoomCard::State::Calibrating, p.running = calib_.step() == C::Step::Menu ? "Close the menu" : "Paused: close the menu to go on";
        else if (judge_.in_place) p.state = RoomCard::State::Here;
        else if (st_.state == K::NoCamera) p.state = RoomCard::State::NoPicture;
        else if (st_.state == K::Checking || st_.state == K::LookAround) p.state = RoomCard::State::Finding;
        return p;
    }

    // Once per loop. hp: the head now (raw space).
    void update(int64_t now, const vr::TrackedDevicePose_t& hp, const Buttons& b) {
        st_ = room_.status();
        new_day(now);
        if (!calib_.running() && st_.change != seen_) place(now);
        if (!active()) return;
        const bool was_running = calib_.running();
        C::In in;
        in.now = now, in.menu = b.menu, in.a = b.a, in.b = b.b, in.held = b.held;
        const int buttons = b.a + 2 * b.b + 4 * b.menu + 8 * b.held;
        if (buttons != buttons_)
            say("room calibration: menu %s%s%s%s", b.menu ? "open" : "closed", b.held ? ", controller in the hand" : "", b.a ? ", A down" : "", b.b ? ", B down" : "");
        buttons_ = buttons;
        using K = RoomKeeper::State;
        // (a room not known: no pictures are asked for until it is being learned)
        in.room = st_.state == K::NoMap || st_.state == K::NotFound ? C::Room::Unknown
                  : st_.state == K::HandpeekBusy || !st_.cameras    ? C::Room::CamerasTaken
                  : st_.state == K::NoCamera || (!st_.pictures && (st_.learning || !st_.usable())) ? C::Room::NoPicture
                  : st_.usable() ? C::Room::Known : C::Room::Searching;
        in.sides = st_.sides;
        const auto& hm = hp.mDeviceToAbsoluteTracking.m;
        for (int i = 0; i < 3; ++i) in.right[i] = hm[i][0];
        in.pitch = std::asin(std::clamp(-double(hm[1][2]), -1.0, 1.0));
        in.head = hp.bPoseIsValid && (st_.usable() || !run_room_);  // (the room is being looked for: nothing to lose yet)
        for (const Hand& hv : judge_.hands) {
            if (!hv.have || now - hv.seen_ns > 300000000) continue;
            const bool sure = hv.stats.checked() && hv.stats.presence() >= 0.9f && now - hv.run_ns > 1000000000LL;
            if (!sure && judge_.near_not_hand(hv.world)) continue;
            in.hands = in.hands || now - hv.run_ns >= 300000000LL;
            in.sure_hands = in.sure_hands || sure;
        }
        if (calib_.measuring() == C::Measure::Hidden && measure_ == C::Measure::Hidden) read_live(now, in.sure_hands);
        in.runs = runs_, in.found = judge_.things();
        for (const NotHandSpot& z : judge_.spots)
            if (z.calib) in.things.push_back({z.dir.x, z.dir.y, z.dir.z});
        const C::Step was_step = calib_.step();
        const float was_progress = calib_.progress();
        if (moved(hm)) {  // what was learned until now would be in the wrong place
            calib_.fail("The headset lost its place. Try again."), undo("the room moved");
        } else {
            act(calib_.update(in), now);
        }
        // The tracker measures only during the two steps: not while a hand holds the controller for "Next" or the menu.
        if (calib_.running() && calib_.step() != C::Step::Wait && calib_.measuring() != measure_) {
            measure_ = calib_.measuring();
            const int m = static_cast<int>(measure_);
            command(measure_ == C::Measure::None ? "pause" : measure_ == C::Measure::Hidden ? (measured_[m] ? "hidden+" : "hidden") : measured_[m] ? "visible+" : "visible");
            if (measure_ == C::Measure::Hidden && !measured_[m]) runs_ = -1, live_ = mtime(command_ + ".live");
            measured_[m] = true;
        }
        if (calib_.step() != was_step)
            say("room calibration: %s -> %s (%d things that are not hands, %zu hand places), it was at %d %%", C::name(was_step), C::name(calib_.step()),
                judge_.things(), judge_.places.size(), static_cast<int>(was_progress * 100));
        if (wait_) report(now);
        if (calib_.running() != was_running) changed_ = true;
        // It didn't end well: the calibration that was here before comes back.
        if (lost_calib_ && !calib_.running()) lost_calib_ = false, place(now);
    }

private:
    RoomKeeper& room_;
    HandJudge& judge_;
    Log log_;
    std::string rooms_, old_rooms_, tracker_conf_, command_, count_;
    C calib_;
    RoomKeeper::Status st_;
    int seen_ = -1, buttons_ = -1, runs_ = -1;
    long long live_ = 0;              // the tracker's live file, as last read
    int64_t live_ns_ = 0;
    std::string parts_;               // of the calibration in place
    bool changed_ = true, learned_ = false;  // learned_: the room keeper is learning for it
    bool lost_calib_ = false;         // it began: the one before is out of place
    int64_t wait_ = 0;                // waiting for the tracker's report since this (0: not)
    long long result_mtime_ = 0;
    unsigned long long run_room_ = 0;  // the room it runs in, and where that room was
    Rigid run_map_;
    C::Measure measure_ = C::Measure::None;  // what the tracker was told to measure
    bool measured_[3] = {};
    int day_ = 0;
    int64_t day_ns_ = 0;

    template <class... A>
    void say(const char* fmt, A... a) const {
        char b[500];
        std::snprintf(b, sizeof b, fmt, a...);
        log_(b);
    }
    static long long mtime(const std::string& p) {
        struct stat st {};
        return stat(p.c_str(), &st) == 0 ? st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0;
    }
    bool read(unsigned long long room, RoomData& d) const {
        return load_room_data(rooms_, room, d) || load_room_data(old_rooms_, room, d);
    }
    void command(const char* phase) {
        const std::string tmp = command_ + ".tmp";
        if (FILE* f = std::fopen(tmp.c_str(), "w")) {
            std::fprintf(f, "%s\n", phase);
            std::fclose(f);
            std::rename(tmp.c_str(), command_.c_str());
        }
    }
    // What is known of this room, in place or not.
    void place(int64_t now) {
        seen_ = st_.change;
        const bool was = judge_.in_place;
        RoomData d;
        if (st_.usable() && read(st_.room, d)) {
            judge_.use_room(d.moved(st_.map_from_room.inverse()), now), parts_ = d.parts;
            if (put_tracker_settings(tracker_conf_, d.tracker)) log_("the tracker gets this room's settings"), restart_tracker();
            say("room calibration: in place (%d things that are not hands, %zu hand places, hands shown from a check of %.2f)", judge_.things(),
                judge_.places.size(), judge_.show);
        } else {
            judge_.forget_room(), parts_.clear();
            if (was) log_("room calibration: not in place, usual rules");
        }
        changed_ = true;
    }
    bool moved(const float (&hm)[3][4]) const {
        if (!run_room_ || !calib_.running()) return false;
        const Rigid& mr = st_.map_from_room;
        const auto h = run_map_.apply(hm[0][3], hm[1][3], hm[2][3]), g = mr.apply(hm[0][3], hm[1][3], hm[2][3]);
        const double turn = std::remainder(std::atan2(mr.r[0][2], mr.r[0][0]) - std::atan2(run_map_.r[0][2], run_map_.r[0][0]), 2 * M_PI);
        return st_.state == RoomKeeper::State::NotFound || (st_.usable() && (st_.room != run_room_ || std::fabs(turn) > 0.05 ||
               std::hypot(h[0] - g[0], h[1] - g[1], h[2] - g[2]) > 0.10));
    }
    void act(C::Do d, int64_t now) {
        switch (d) {
            case C::Do::Search: room_.search(); break;
            case C::Do::Begin:
                judge_.forget_room(), judge_.spots.clear(), parts_.clear(), lost_calib_ = true;  // the last calibration's
                for (auto& hv : judge_.hands) hv.calib_low_ns = 0;
                break;
            case C::Do::LearnNew:
            case C::Do::LearnMore:
                room_.learn(d == C::Do::LearnNew), learned_ = true;
                [[fallthrough]];
            case C::Do::UseRoom:
                st_ = room_.status();
                run_room_ = st_.room, run_map_ = st_.map_from_room;
                if (!run_room_ || !st_.usable()) {
                    calib_.fail("Your room can't be learned now. Try again."), undo("no room to learn");
                    break;
                }
                say("room calibration: room %llu (%s)", run_room_, calib_.new_room() ? "new" : "known");
                break;
            case C::Do::Finish:
                result_mtime_ = mtime(command_ + ".result");
                wait_ = now, measure_ = C::Measure::None, command("done");
                break;
            case C::Do::GiveUp: undo("no hand seen"); break;
            case C::Do::Abandon: undo("abandoned with B"); break;
            case C::Do::Close: changed_ = true; break;
            default: break;
        }
    }
    void undo(const char* why) {  // stopped, or it didn't work: what was in place before comes back
        say("room calibration: %s", why);
        command("cancel");
        if (learned_) room_.forget_learned();
        learned_ = false, wait_ = 0, run_room_ = 0, measure_ = C::Measure::None;
        st_ = room_.status(), seen_ = -1;
    }
    // While the hands are hidden: how much the tracker searched, and what it takes for a hand in the room.
    void read_live(int64_t now, bool sure_hands) {
        if (now - live_ns_ < 100000000) return;
        live_ns_ = now;
        const std::string path = command_ + ".live";
        const long long t = mtime(path);
        if (t == live_) return;
        FILE* f = std::fopen(path.c_str(), "r");
        if (!f) return;
        live_ = t;
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            V3f e{}, d{};
            int hits = 0;
            float palm = 0, check = 0;
            if (std::sscanf(line, "runs %d", &runs_) == 1) continue;
            if (std::sscanf(line, "suspect %f %f %f %f %f %f %d %f %f", &e.x, &e.y, &e.z, &d.x, &d.y, &d.z, &hits, &palm, &check) != 9) continue;
            if (sure_hands || !is_thing(hits, palm, check)) continue;  // (a hand left in view is no thing)
            if (judge_.add_calib_spot(e, d, now))
                say("room calibration: something looks like a hand, seen %d times (detector %.2f, check %.2f), direction %+.2f %+.2f %+.2f", hits, palm, check, d.x, d.y, d.z);
        }
        std::fclose(f);
    }

public:
    // Found again and again in one direction by the palm detector.
    static bool is_thing(int hits, float palm, float check) {
        (void)palm, (void)check;
        return hits >= 3;
    }

private:
    // The report. false: the calibration didn't work, note says why.
    bool read_result(float& show, std::string& note) {
        note = "The hand tracker didn't answer.";
        FILE* f = std::fopen((command_ + ".result").c_str(), "r");
        if (!f) return false;
        char line[128];
        int ok = 0;
        float real25 = -1, fals = -1;
        while (std::fgets(line, sizeof line, f)) {
            std::sscanf(line, "ok = %d", &ok);
            std::sscanf(line, "real_check_p25 = %f", &real25);
            std::sscanf(line, "false_check = %f", &fals);
        }
        std::fclose(f);
        if (!ok) {
            note = "The tracker saw too little. Try again.";
            return false;
        }
        show = HandJudge::kShowPresence;
        // lower where real hands score lower here, but above what the room's false finds scored
        if (real25 > 0 && real25 < 0.7f) show = std::clamp(std::max(real25, fals > 0 ? fals + 0.1f : 0.0f), 0.4f, 0.7f);
        return true;
    }
    void report(int64_t now) {  // the tracker writes it within a second or two
        const long long rm = mtime(command_ + ".result");
        // (never saved while the room is being found again: it may have moved)
        if (!((rm != result_mtime_ && (st_.usable() || now - wait_ > 60000000000LL)) || (rm == result_mtime_ && now - wait_ > 5000000000LL))) return;
        wait_ = 0;
        std::string note = "The hand tracker didn't answer.";
        if (rm != result_mtime_ && !st_.usable()) note = "The headset lost its place. Try again.";
        if (rm == result_mtime_ || !st_.usable() || !read_result(judge_.show, note)) {
            calib_.fail(note), undo(note.c_str());
            return;
        }
        if (learned_) room_.keep_learned();
        learned_ = false;
        st_ = room_.status();
        parts_.clear();
        for (auto s : calib_.parts().state) parts_ += s == RoomSides::Thing ? '2' : s == RoomSides::ToSee ? '0' : '1';
        RoomData d;
        for (const NotHandSpot& z : judge_.spots)
            if (z.calib) d.spots.push_back(z);
        d.places = judge_.places, d.show = judge_.show, d.calibrated = true, d.parts = parts_;
        d.tracker = read_tracker_settings(tracker_conf_);
        const bool saved = save_room_data(rooms_, run_room_, d.moved(run_map_));
        run_room_ = 0, judge_.in_place = true, seen_ = st_.change, lost_calib_ = false;
        say("room calibration: done (%d of 15 parts, %d things that are not hands, %zu hand places), hands shown from a check of %.2f%s; restarting the tracker",
            d.parts_seen(), judge_.things(), d.places.size(), judge_.show, saved ? "" : ", NOT SAVED");
        command("idle");
        restart_tracker();
        calib_.finished(true, "");
    }

    // ---- false hands stopped today
    static int today() {
        const time_t t = time(nullptr);
        tm d{};
        localtime_r(&t, &d);
        return (d.tm_year + 1900) * 10000 + (d.tm_mon + 1) * 100 + d.tm_mday;
    }
    void load_count() {
        day_ = today();
        int d = 0, n = 0;
        if (FILE* f = std::fopen(count_.c_str(), "r")) {
            if (std::fscanf(f, "%d %d", &d, &n) == 2 && d == day_) judge_.stopped_today = n;
            std::fclose(f);
        }
    }
    void save_count() {
        if (FILE* f = std::fopen(count_.c_str(), "w")) std::fprintf(f, "%d %d\n", day_, judge_.stopped_today), std::fclose(f);
    }
    void new_day(int64_t now) {
        if (now - day_ns_ < 10000000000LL) return;
        day_ns_ = now;
        if (const int d = today(); d != day_) day_ = d, changed_ = changed_ || judge_.stopped_today, judge_.stopped_today = 0;
    }
};

}  // namespace peek
