// The room calibration's steps, without the headset: what to show and what to do next, from what the app sees.
//  1. Hands hidden, look around: what the tracker finds now is not a hand. The room has 15 parts (RoomSides: five directions,
//     and up, straight ahead, down); each counts once the head really looked there and the tracker searched all of what the
//     cameras see meanwhile (its own count, not a timer). Nothing passes by itself: what can't be reached is skipped by
//     the user, and stays grey.
//     The room is looked for, or learned if it is new, at the same time: the wheel never waits for that to begin.
//  2. Hands in view, on what you play with: counts the time a hand is really seen.
// A card only says what to do now, and waits, so there is all the time to read: until A is held for a second (the hands
// hidden behind the user, with the controller), or, before the hands are measured, until the controller is put down (no
// finger touches it), then 3, 2, 1. Holding B for two seconds abandons. While SteamVR's menu is open the controller's
// buttons don't reach the app: everything waits, and the panel has the button to abandon.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "calib/calib_card.h"
#include "room/room_finder.h"

namespace peek {

class Calibration {
public:
    enum class Step { Off, Menu, Ready, Hide, Look, PutDown, Down, Show, Wait, Done, Failed, Abandoned };
    enum class Room { Searching, Known, Unknown, NoPicture, CamerasTaken };  // Known: found (or being learned)
    enum class Do { None, Search, Begin, UseRoom, LearnNew, LearnMore, Finish, GiveUp, Abandon, Close };  // for the app, once each
    enum class Measure { None, Hidden, Visible };
    struct In {
        int64_t now = 0;
        Room room = Room::Searching;
        RoomSides sides;                    // what of the room is learned
        std::array<double, 3> right{};      // the head's right side
        double pitch = 0;                   // ... and how much it looks up (radians)
        int runs = -1;                      // how many times the tracker searched a piece of the pictures so far (-1: it doesn't say)
        std::vector<std::array<double, 3>> things;  // the directions of what looks like a hand and isn't
        int found = 0;                      // ... and how many things that is (one can be seen from several places)
        bool head = false;                  // ... and the head is where the tracking says
        bool hands = false;                 // a hand is seen now
        bool sure_hands = false;            // ... that the tracker is sure of
        bool menu = false;                  // SteamVR's menu is open
        bool a = false, b = false;          // the buttons are down
        bool held = false;                  // fingers touch the controller
    };
    static constexpr int64_t kSec = 1000000000LL;
    static constexpr int64_t kPart = 2 * kSec, kLook = 30 * kSec, kDown = 1 * kSec, kCount = 3 * kSec, kHands = 15 * kSec,
                             kHold = 2 * kSec, kNext = 1 * kSec, kNote = 15 * kSec,
                             kThing = 3 * kSec, kHint = 3 * kSec, kSkip = 8 * kSec;
    static constexpr int kRuns = 36;              // a part: this many searches, all the zones of both cameras once
    static constexpr int kCells = RoomSides::kCells;

    // draw: it runs in Zonepeek's editor, which goes on by itself afterwards (else the menu is to be opened again).
    void start(int64_t now, bool draw = false) { *this = Calibration{}, step_ = Step::Menu, last_ = now, in_.menu = true, draw_ = draw; }
    void stop() { step_ = Step::Off; }
    // The app has the tracker's report (or none came).
    void finished(bool ok, const std::string& note) { note_ = note, go(ok ? Step::Done : Step::Failed); }
    void fail(const std::string& note) { finished(false, note); }

    Step step() const { return step_; }
    bool running() const { return step_ != Step::Off && step_ != Step::Done && step_ != Step::Failed && step_ != Step::Abandoned; }
    bool paused() const { return in_.menu && running() && step_ != Step::Menu && step_ != Step::Wait; }
    bool new_room() const { return fresh_; }
    // What the tracker should measure now.
    Measure measuring() const {
        if (paused()) return Measure::None;
        return step_ == Step::Look ? Measure::Hidden : step_ == Step::Show ? Measure::Visible : Measure::None;
    }
    static const char* name(Step s) {
        static const char* n[] = {"off", "close the menu", "hold A to start", "hide your hands", "look around",
                                  "put the controller down", "controller is down", "hold your controls", "finishing", "done", "failed", "abandoned"};
        return n[static_cast<int>(s)];
    }
    // How far the step really is, 0..1.
    float progress() const {
        if (step_ == Step::Show) return std::min(1.0f, float(double(hands_ns_) / kHands));
        if (step_ != Step::Look && step_ != Step::Hide) return 0;
        float sum = 0;
        for (int i = 0; i < kCells; ++i) sum += part(i) / kCells;
        return sum;
    }
    const RoomSides& parts() const { return parts_; }  // what was looked at
    // The direction d (raw space) among the parts, -1: none.
    int cell_of(const std::array<double, 3>& d) const {
        return RoomSides::cell(parts_.look({-d[2], 0, d[0]}), std::asin(std::clamp(d[1], -1.0, 1.0)));
    }

    Do update(const In& in) {
        const int64_t dt = std::clamp<int64_t>(in.now - last_, 0, kSec / 5);
        last_ = in.now;
        const bool was_paused = paused();
        in_ = in;
        const bool press = in.a && !a_down_;
        a_down_ = in.a;
        if (paused()) return hold_ = next_ = 0, a_ready_ = false, a_down_ = true, Do::None;  // (nothing counts, time included)
        t_ += dt;
        if (was_paused) {  // the hands were out for the menu
            if (step_ == Step::Look) go(Step::Hide);
            if (step_ == Step::Show || step_ == Step::Down) go(Step::PutDown);
        }
        if (running() && step_ != Step::Menu && step_ != Step::Wait) {
            hold_ = in.b ? hold_ + dt : std::max<int64_t>(0, hold_ - 4 * dt);
            if (hold_ >= kHold) return hold_ = 0, go(Step::Abandoned), Do::Abandon;
        }
        // A counts only if it was pressed on this card; let go too early, it empties
        if (!in.a) a_ready_ = true;
        const bool waits = step_ == Step::Ready || step_ == Step::Hide || step_ == Step::PutDown || can_skip();
        next_ = !waits ? 0 : in.a && a_ready_ ? next_ + dt : std::max<int64_t>(0, next_ - 4 * dt);
        const bool next = next_ >= kNext;
        const bool held = in.held || in.a || in.b;
        touch_works_ = touch_works_ || in.held;  // (else "not touched" says nothing)
        switch (step_) {
            case Step::Menu:
                if (!in.menu) go(Step::Ready), a_down_ = true;
                return Do::None;
            case Step::Ready:  // (the room is being looked for meanwhile)
                if (!next) return Do::None;
                go(Step::Hide);
                return in.room == Room::Unknown ? Do::Search : Do::None;  // once more, now that the head will turn
            case Step::Hide:
                if (!next || (!begun_ && !in.head)) return Do::None;
                go(Step::Look);
                if (begun_) return Do::None;
                begun_ = true, parts_.have_front = true, parts_.front = std::atan2(in.right[2], in.right[0]);
                return Do::Begin;
            case Step::Look: return look(in, dt, next);
            case Step::PutDown:  // (someone who plays with the controllers keeps it: holds A)
                down_ns_ = held || !touch_works_ ? 0 : down_ns_ + dt;
                if (next) go(Step::Show);
                else if (down_ns_ >= kDown) go(Step::Down);
                return Do::None;
            case Step::Down:
                if (held) go(Step::PutDown);
                else if (t_ - since_ >= kCount) go(Step::Show);
                return Do::None;
            case Step::Show:
                if (!in.head) return moved_ = t_, Do::None;  // the room is being found again
                if (in.hands) hands_ns_ += dt, moved_ = t_;
                if (hands_ns_ >= kHands) return go(Step::Wait), Do::Finish;
                if (t_ - moved_ > 60 * kSec) return fail("No hand was seen."), Do::GiveUp;
                return Do::None;
            case Step::Done:  // stays until the menu is opened
                if (in.menu || (draw_ && t_ - since_ > 3 * kSec)) return step_ = Step::Off, Do::Close;
                return Do::None;
            case Step::Failed:
                if (press || t_ - since_ > kNote) return step_ = Step::Off, Do::Close;
                return Do::None;
            case Step::Abandoned:
                if (in.menu || t_ - since_ > (draw_ ? 4 * kSec : kNote)) return step_ = Step::Off, Do::Close;
                return Do::None;
            default: return Do::None;
        }
    }

    // The card for this step.
    CalibCard card() const {
        const Rgba violet{156, 123, 255, 255}, blue{26, 159, 255, 255}, green{89, 191, 64, 255}, amber{229, 179, 59, 255}, red{229, 83, 75, 255};
        CalibCard k;
        k.top = "Room calibration";
        k.edge = step_ == Step::Down ? green : step_ == Step::PutDown || step_ == Step::Show || step_ == Step::Wait ? blue : violet;
        k.b = running() && step_ != Step::Menu && step_ != Step::Wait;
        k.hold = float(double(hold_) / kHold), k.next = float(double(next_) / kNext);
        const bool still = t_ - moved_ > 4 * kSec;
        const std::string percent = std::to_string(int(progress() * 100)) + "%";
        if (step_ == Step::Hide || step_ == Step::Look) k.top = "Step 1 of 2";
        if (step_ == Step::PutDown || step_ == Step::Down || step_ == Step::Show) k.top = "Step 2 of 2";
        if ((step_ == Step::Look || step_ == Step::Show) && (in_.room == Room::CamerasTaken || in_.room == Room::NoPicture)) {
            k.edge = amber, k.title = "No camera picture", k.line = "Restart SteamVR, then calibrate again.";
            return k;
        }
        if ((step_ == Step::Look || step_ == Step::Show) && !in_.head) {
            k.edge = amber, k.title = "Finding your room", k.line = "The headset lost its place. Look around slowly.";
            return k;
        }
        switch (step_) {
            case Step::Menu: k.title = "Close the menu"; break;
            case Step::Ready:
                k.title = "Hold A to start", k.line = "Sit as you play. Keep your controller.", k.a = "Hold for Next";
                break;
            case Step::Hide:
                k.title = "Hide your hands", k.line = "Behind you, with the controller. Then hold A.", k.a = "Hold for Next";
                break;
            case Step::Look: {
                k.title = "Look around", k.line = "Left and right, up and down.", k.right = percent;
                k.parts = &parts_, k.look = float(look_), k.pitch = float(in_.pitch);
                const bool all = skipped_ || parts_.count(RoomSides::ToSee) == 0;
                if (thing_ns_ && t_ - thing_ns_ < kThing) k.edge = amber, k.title = "Looks like a hand", k.line = "But it is not one: remembered. Go on.";
                else if (all && !placed_) k.line = "Almost done: finding your room...";
                else if (all && looked_ > 3 * kLook) k.edge = amber, k.line = "Not enough to see: turn on a light, or look elsewhere.";
                else if (all) k.line = "Almost done: keep looking around, slowly.";
                else if (t_ - ran_ > 5 * kSec) k.edge = amber, k.line = "Waiting for the hand tracker...";
                else if (in_.sure_hands) k.edge = amber, k.line = "Your hands are in view: hide them.";
                else if (can_skip()) k.title = "Can't turn that far?", k.line = "What you skip stays grey.", k.a = "Hold to skip";
                else if (t_ - moved_ > kHint) k.edge = amber, k.title = where(), k.line = "This part was not checked yet.";
                break;
            }
            case Step::PutDown:
                k.title = "Put the controller down", k.line = "You can show your hands again.", k.a = "Hold to keep it";
                break;
            case Step::Down: {
                const int left = static_cast<int>(std::clamp<int64_t>((kCount - (t_ - since_) + kSec - 1) / kSec, 1, 3));
                k.title = "Controller is down", k.right = std::to_string(left);
                k.line = "Next step in " + k.right + (left > 1 ? " seconds." : " second.");
                break;
            }
            case Step::Show:
                k.title = "Hold your controls", k.line = "Stick, wheel or keyboard, as you play.", k.right = percent, k.share = progress();
                if (still) k.edge = amber, k.title = "No hand seen", k.line = "Hold your hands where the headset can see them.";
                break;
            case Step::Wait: k.title = "Finishing...", k.line = "Hand tracking restarts, about 3 seconds."; break;
            case Step::Done:
                k.edge = green, k.title = "Done", k.line = "Please reopen the menu.";
                if (draw_) k.title = "Room calibrated", k.line = "Now draw your zones.";
                break;
            case Step::Failed: k.edge = amber, k.title = "Not calibrated", k.line = note_, k.a = "Close"; break;
            case Step::Abandoned:
                k.edge = red, k.title = "Calibration abandoned", k.line = draw_ ? "Nothing was saved. You can still draw your zones." : "Nothing was saved. Please reopen the dashboard.";
                break;
            default: break;
        }
        return k;
    }
    // Changes when the card must be drawn again; empty: no card.
    std::string key() const {
        if (step_ == Step::Off || paused()) return "";
        const CalibCard k = card();
        return k.title + "|" + k.line + "|" + k.right + "|" + std::to_string(int(k.share * 200)) + "." + std::to_string(int(k.hold * 60)) + "." + std::to_string(int(k.next * 40)) +
               "." + std::to_string(k.edge.r) + "." + std::to_string(k.parts ? std::lround(std::clamp(look_, -1.0, 1.0) * 24) : 0) + "." +
               std::to_string(k.parts ? std::lround(in_.pitch * 30) : 0) + "." + std::to_string(parts_.count(RoomSides::Learned)) + "." +
               std::to_string(parts_.count(RoomSides::Thing));
    }

private:
    void go(Step s) { step_ = s, since_ = moved_ = t_, next_ = 0, a_ready_ = false, ran_ = t_, runs_ = -1; }

    // How far a part is, 0..1: looked at for long enough, and really searched.
    float part(int i) const { return std::min({1.0f, float(double(dwell_[i]) / kPart), float(searched_[i]) / kRuns}); }
    // Nothing new for a while: the rest may be out of reach. Only the user can tell.
    // (Once offered, it stays until another part is done: a head that moves a little doesn't take the button away.)
    bool can_skip() const {
        return step_ == Step::Look && !skipped_ && offered_ && t_ - ran_ <= 5 * kSec && !in_.sure_hands && parts_.count(RoomSides::ToSee) > 0;
    }
    // Which way to the nearest part still to see, from where the head looks now.
    std::string where() const {
        const int here = std::clamp(static_cast<int>(std::floor((look_ + 1) / 2 * RoomSides::kSides)), -9, 9), row = RoomSides::row(in_.pitch);
        int best = -1;
        double far = 1e9;
        for (int i = 0; i < kCells; ++i) {
            const double d = std::hypot((i % RoomSides::kSides + 0.5) / RoomSides::kSides * 2 - 1 - look_, 0.4 * (i / RoomSides::kSides - row));
            if (parts_.state[i] == RoomSides::ToSee && d < far) far = d, best = i;
        }
        const int side = best % RoomSides::kSides - here, down = best / RoomSides::kSides - row;
        std::string t = down < 0 ? "Look up" : down > 0 ? "Look down" : "Look";
        if (side) t += side < 0 ? " to the left" : " to the right";
        return side || down ? t : "Keep looking here";
    }
    Do look(const In& in, int64_t dt, bool skip) {
        const int searches = in.runs >= 0 && runs_ >= 0 && in.runs > runs_ ? in.runs - runs_ : 0;
        if (in.runs >= 0) runs_ = in.runs;
        if (searches) ran_ = t_;
        if (!in.head) return moved_ = ran_ = t_, Do::None;
        looked_ += dt;
        look_ = parts_.look(in.right);
        const int here = RoomSides::cell(look_, in.pitch);
        if (here >= 0) {
            const float was = part(here);
            dwell_[here] += dt, searched_[here] += searches;
            if (part(here) > was) moved_ = t_;
            if (part(here) >= 1 && was < 1 && !in.a) offered_ = false;  // (never from under a finger that holds A)
        }
        bool thing[kCells] = {};
        for (const auto& d : in.things)
            if (const int c = cell_of(d); c >= 0) thing[c] = true;
        for (int i = 0; i < kCells; ++i)
            if (part(i) >= 1) parts_.state[i] = thing[i] ? RoomSides::Thing : RoomSides::Learned;
        if (in.found > things_) thing_ns_ = t_, moved_ = t_;
        things_ = in.found;
        const int n = learned();
        if (n != learned_was_) learned_was_ = n, moved_ = t_;
        // The room, meanwhile: found, or a new one, learned from now until the calibration's end.
        if (!placed_ && (in.room == Room::Known || in.room == Room::Unknown)) {
            placed_ = true, fresh_ = in.room == Room::Unknown, moved_ = t_;
            return fresh_ ? Do::LearnNew : in.sides.done() ? Do::UseRoom : Do::LearnMore;
        }
        offered_ = offered_ || t_ - moved_ > kSkip;
        skipped_ = skipped_ || skip;
        const bool all = skipped_ || parts_.count(RoomSides::ToSee) == 0;
        if (all && placed_ && !(thing_ns_ && t_ - thing_ns_ < kThing) && (!fresh_ || in.sides.enough())) go(Step::PutDown), down_ns_ = 0;
        return Do::None;
    }
    int learned() const { return fresh_ ? in_.sides.count(RoomSides::Learned) : 0; }

    Step step_ = Step::Off;
    In in_;
    bool fresh_ = false, begun_ = false, placed_ = false, a_down_ = true, a_ready_ = false, touch_works_ = false;
    int64_t t_ = 0, last_ = 0;  // the time that counts (none while the menu is open)
    int64_t since_ = 0, moved_ = 0, looked_ = 0, hands_ns_ = 0, hold_ = 0, next_ = 0, down_ns_ = 0, dwell_[kCells] = {};
    int64_t thing_ns_ = 0, ran_ = 0;  // when a thing was found last, when the tracker last searched
    int searched_[kCells] = {}, runs_ = -1, things_ = 0, learned_was_ = 0;
    bool skipped_ = false, offered_ = false, draw_ = false;
    double look_ = 0;
    RoomSides parts_;
    std::string note_;
};

}  // namespace peek
