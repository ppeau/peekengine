// Is what the tracker found a hand? The shared tracker (tracker/hands_client.h) also finds hands in a tissue, a lamp, a
// knee. This decides, the same way for every app, from the tracker's own check, from how the find moves, and from what
// the room calibration knows of the room (calib/room_data.h). It also learns for the calibration.
#pragma once
#include <openvr.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "calib/room_data.h"
#include "fht/protocol.h"
#include "holes/hand_stats.h"

namespace peek {

inline V3f to_head(const vr::HmdMatrix34_t& m, V3f p) { const HsV q = m_inv_apply(m, {p.x, p.y, p.z}); return {q.x, q.y, q.z}; }
inline V3f to_room(const vr::HmdMatrix34_t& m, V3f p) { const HsV q = m_apply(m, {p.x, p.y, p.z}); return {q.x, q.y, q.z}; }
inline V3f dir_from(const V3f& eye, const V3f& w) {
    const V3f d{w.x - eye.x, w.y - eye.y, w.z - eye.z};
    const float n = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (n < 1e-4f) return {0, 0, 0};
    return {d.x / n, d.y / n, d.z / n};
}

struct Hand {
    bool have = false;
    V3f world{};
    int64_t seen_ns = 0;
    int64_t run_ns = 0;      // start of the current run of packets with this hand (no break over kRunGapNs)
    bool confirmed = false;  // it is a hand: its hole is shown (and held for a while when lost): see "False hands" below
    float dist = 0;               // last distance from the head
    V3f hole{};                   // where its hole is: the last place this hand was seen while confirmed
    int64_t hole_ns = 0;          // ... and when; held from there
    bool hole_on = false;
    char by = 0;                  // what showed it: 'c' a high check, 'k' found again where it was, 's' stays put
    int64_t low_ns = 0;           // since when the tracker's check says "surely not a hand" (0: it doesn't)
    V3f low_eye{}, low_dir{};     // ...and where it was then: it counts only while the find stays there
    int64_t good_ns = 0;          // since when it says "a hand" (0: it doesn't)
    int64_t calib_low_ns = 0;     // room calibration: since when the check says "not a hand"
    V3f calib_eye{}, calib_dir{};  // ...and where it was then
    RunStats stats;               // for the log: to tell false finds from real hands
    int64_t place_ns = 0;         // calibration: when this hand last gave a place
    bool refused_logged = false;  // this run was refused far from the hands' places (logged once)
    bool stopped = false;         // this run would have been shown without the calibration
    const char* name = "";        // "left" / "right", for the log
};

class HandJudge {
public:
    // Play: decides. Hidden, Visible: the calibration's two parts, which learn.
    enum class Mode { Play, Hidden, Visible };

    Hand hands[2];                // [0] left, [1] right
    // Not-a-hand spots, learned while running (no setup): a lamp, a window's light or a reflection that the tracker
    // keeps finding as a hand stays in the same direction from the head (the tracker puts it at varying depths
    // along that line: one lamp gave finds 40-70 cm away, 25-50 cm apart). Where a find's check has said "surely not a hand"
    // (smoothed < kNotHand) for kNotHandNs, that spot is remembered for kSpotKeepNs (renewed while it happens again):
    // a find within 10 degrees of that direction (seen from where the head was) is shown only on a high check, not on the weaker proofs (found again where a hand
    // was, stays put), and a hole shown there on those proofs is taken away. A real hand there still gets its hole
    // on its check, and once it has checked high for kSpotClearNs it clears the spot. A hole shown on a high check
    // that then says "surely not a hand" for kNotHandCheckedNs is taken away too.
    // Tried offline: in a game, 12 of 13 such cases were one lamp-lit spot (about 66 s of false holes, down to about
    // 1 s each); on two room recordings, real hands kept their holes (0.2 s lost in 100 s; none with directions).
    // Room calibration: the user keeps the hands out of view and looks around the room; what the tracker takes for a hand
    // meanwhile is a thing (suspects() below, and every find its check says is not a hand). Those spots are saved with the
    // room and kept until the next calibration, and a find there needs a very clear check (kSpotShow): a thing that looks
    // like a hand can pass the usual one. Spots learned while playing are not saved, and go kSpotKeepNs after they last fired.
    std::vector<NotHandSpot> spots;
    // Where the user's hands are when they play (the calibration's second part), in the room: on the stick, the wheel,
    // the mouse, the armrests. Near these places a hand is shown on a lower check (a hand gripping something scores low);
    // far from them (beside the seat, close to the face) it needs a high check, and "it stays put" is no proof there
    // (what stays put far from the hands is a thing). None: the usual rules.
    std::vector<V3f> places;
    float show = kShowPresence;   // the check a find needs. The calibration lowers it where real hands score lower (a darker room)
    bool in_place = false;        // a calibration is in place
    int stopped_today = 0;        // finds the calibration kept from being shown as hands (they would have been without it)
    std::function<void(const std::string&)> log = [](const std::string&) {};
    std::function<void()> on_stopped = [] {};
    bool verbose = false;

    static constexpr float kShowPresence = 0.7f;  // smoothed hand check needed to show a hand
    static constexpr float kNotHand = 0.15f, kCalibNotHand = 0.5f;
    static constexpr float kSpotShow = 0.85f;     // check needed at a thing the calibration remembers
    static constexpr float kSpotCos = 0.98481f;   // 10 degrees
    static constexpr size_t kMaxSpots = 32, kMaxPlaces = 400;
    static constexpr float kPlaceStepM = 0.05f;   // places closer than this are one
    static constexpr float kPlaceNearM = 0.25f;   // a hand this close to a place is "where the hands go"
    static constexpr float kPlaceFarM = 0.40f;    // and this far from all of them is not
    static constexpr float kPlaceShow = 0.5f;     // check needed near the places
    static constexpr float kFarShow = 0.85f;      // ... and far from them
    static constexpr int64_t kNotHandNs = 1000000000LL, kNotHandCheckedNs = 1500000000LL, kSpotKeepNs = 300000000000LL,
                             kSpotClearNs = 2000000000LL, kCalibLowNs = 1000000000LL;
    static constexpr int64_t kRunGapNs = 120000000;    // a hand missing longer than this starts a new run
    static constexpr int64_t kKeepRunNs = 500000000;   // a break shorter than this, at the same place, keeps the run going
    static constexpr float kRefindM = 0.2f;            // a held hand found again this close to its hole keeps it
    static constexpr float kMaxJitterM = 0.005f;       // recent fingertip jitter (wrist frame) above this: not a steady hand
    // A confirmed hand is remembered where it was last seen for this long after the tracker loses it (well past the
    // time its hole stays drawn): found again within kRefindM of there, it is the same hand and gets its hole
    // at once. This is what keeps a resting hand's hole in poor light, where the tracker drops the hand and finds it
    // again with a low check score every few seconds. A false find has no such past: it was never confirmed.
    static constexpr int64_t kKnownNs = 60000000000LL;

    static bool spot_has(const NotHandSpot& z, const V3f& world) {
        const V3f d = dir_from(z.eye, world);
        return z.dir.x * d.x + z.dir.y * d.y + z.dir.z * d.z > kSpotCos;
    }
    bool near_not_hand(const V3f& world) const {
        return std::any_of(spots.begin(), spots.end(), [&](const NotHandSpot& z) { return spot_has(z, world); });
    }
    size_t calib_spots() const {
        return static_cast<size_t>(std::count_if(spots.begin(), spots.end(), [](const NotHandSpot& z) { return z.calib; }));
    }
    // How many things those spots are: one thing seen from two places is two spots (two directions that meet).
    int things() const {
        int n = 0;
        for (size_t i = 0; i < spots.size(); ++i) {
            bool same = !spots[i].calib;
            for (size_t j = 0; j < i && !same; ++j) same = spots[j].calib && meet(spots[i], spots[j]);
            n += !same;
        }
        return n;
    }
    static bool meet(const NotHandSpot& a, const NotHandSpot& b) {  // within 5 degrees, 30 cm to 1.5 m away
        for (float t = 0.3f; t < 1.5f; t += 0.05f) {
            const V3f d = dir_from(b.eye, {a.eye.x + a.dir.x * t, a.eye.y + a.dir.y * t, a.eye.z + a.dir.z * t});
            if (d.x * b.dir.x + d.y * b.dir.y + d.z * b.dir.z > 0.9962f) return true;
        }
        return false;
    }
    // A thing the calibration found. false: known already.
    bool add_calib_spot(const V3f& eye, const V3f& dir, int64_t now) {
        for (NotHandSpot& z : spots)
            if (z.dir.x * dir.x + z.dir.y * dir.y + z.dir.z * dir.z > kSpotCos) return z.ns = now, z.calib = true, false;
        add_spot({eye, dir, now, true});
        return true;
    }
    float place_dist(const V3f& w) const {
        float best = 1e9f;
        for (const V3f& p : places) {
            const float dx = w.x - p.x, dy = w.y - p.y, dz = w.z - p.z;
            best = std::min(best, dx * dx + dy * dy + dz * dz);
        }
        return places.empty() ? -1.0f : std::sqrt(best);
    }
    void add_place(const V3f& w) {
        if (places.size() >= kMaxPlaces) return;
        const float d = place_dist(w);
        if (d >= 0 && d < kPlaceStepM) return;
        places.push_back(w);
    }
    void forget_room() {  // the usual rules, until a calibration is put in place
        drop([](const NotHandSpot& z) { return z.calib; });
        places.clear(), show = kShowPresence, in_place = false;
    }
    // d: in SteamVR's raw space now.
    void use_room(const RoomData& d, int64_t now) {
        forget_room();
        spots.clear();  // the ones learned while playing were in SteamVR's space before
        for (NotHandSpot z : d.spots) z.ns = now, spots.push_back(z);
        places = d.places, show = d.show, in_place = true;
    }

    // One packet of the tracker. head: the head's pose now (raw space); head_ok: it is valid.
    // show_after_ms: how long a find must have lasted. each(h, side, world joints are room's): for what the app draws.
    void packet(const fht::wire::Packet& p, const vr::HmdMatrix34_t& head, bool head_ok, int64_t now, Mode mode, int show_after_ms) {
        const bool in_room = p.flags & fht::wire::kRoomSpace;  // (the shared tracker's always are)
        if (!in_room && !head_ok) return;
        const V3f eye{head.m[0][3], head.m[1][3], head.m[2][3]};
        for (int k = 0; k < 2; ++k)
            if (p.hands[k].tracked) find(p.hands[k], in_room, head, head_ok, eye, now, mode, show_after_ms);
    }
    // Once per loop: the finds that are gone are over, the spots learned while playing that no longer fire are forgotten.
    void tick(int64_t now) {
        for (Hand& hv : hands)
            if (hv.stopped && now - hv.seen_ns > kKeepRunNs) count_stopped(hv);
        drop([&](const NotHandSpot& z) { return !z.calib && now - z.ns > kSpotKeepNs; });
    }

private:
    SpotMemory born_;
    template <class F>
    void drop(F f) { spots.erase(std::remove_if(spots.begin(), spots.end(), f), spots.end()); }
    void add_spot(const NotHandSpot& s) {
        if (spots.size() >= kMaxSpots) {  // the oldest spot learned while playing goes first
            auto it = std::find_if(spots.begin(), spots.end(), [](const NotHandSpot& z) { return !z.calib; });
            spots.erase(it != spots.end() ? it : spots.begin());
        }
        spots.push_back(s);
    }
    template <class... A>
    void say(const char* fmt, A... a) const {
        char b[400];
        std::snprintf(b, sizeof b, fmt, a...);
        log(b);
    }
    void count_stopped(Hand& hv) {
        hv.stopped = false, ++stopped_today;
        say("hands: the calibration kept a false %s hand from being shown (%d today)", hv.name, stopped_today);
        on_stopped();
    }
    // One line per run of a hand that ended, with what could tell false finds from real hands (verbose only: it is
    // diagnostics, and journald would get a line every time a hand leaves the view).
    void end_run(Hand& hv, int64_t now) {
        if (hv.stopped) count_stopped(hv);
        if (!hv.have || !hv.run_ns) return;
        const std::string line = hv.stats.finish(hv.confirmed, born_);  // also records the spot, so always run it
        if (hv.by) say("hole: %s run ended after %.1f s", hv.name, double(now - hv.run_ns) / 1e9);
        if (verbose) log(line);
    }

    void find(const fht::wire::Hand& h, bool in_room, const vr::HmdMatrix34_t& head, bool head_ok, const V3f& eye, int64_t now, Mode mode, int show_after_ms) {
        const bool hidden = mode == Mode::Hidden, visible = mode == Mode::Visible;
        const auto& palm = h.joints[0].pose;
        const V3f v{palm.px, palm.py, palm.pz};
        const int side = h.side == 1 ? 1 : 0;
        const char* name = side ? "right" : "left";
        Hand& hv = hands[side];
        const V3f world = in_room ? v : to_room(head, v);
        const V3f d{world.x - hv.world.x, world.y - hv.world.y, world.z - hv.world.z};
        const bool near = hv.have && d.x * d.x + d.y * d.y + d.z * d.z < kRefindM * kRefindM;
        const int64_t gap = now - hv.seen_ns;
        // In poor light the tracker drops a real hand for a few frames many times a second: a short break
        // where the hand was does not start a new run (which would check the hand all over again).
        if (!hv.have || (gap > kRunGapNs && !(near && gap < kKeepRunNs))) {
            // A confirmed hand found again where its hole is still held (lost for a moment at the edge of the
            // cameras' view) keeps it, unless something there is known not to be a hand.
            const V3f dh{world.x - hv.hole.x, world.y - hv.hole.y, world.z - hv.hole.z};
            const bool same = hv.hole_on && now - hv.hole_ns <= kKnownNs && dh.x * dh.x + dh.y * dh.y + dh.z * dh.z < kRefindM * kRefindM;
            end_run(hv, now);
            hv.refused_logged = false, hv.name = name;
            hv.run_ns = now, hv.confirmed = same && !near_not_hand(world);
            hv.low_ns = hv.good_ns = 0;
            hv.stats.start(side, now, born_);
            hv.by = hv.confirmed ? 'k' : 0;
            if (hv.confirmed) hv.stats.mark_shown(now, 'k');
        }
        hv.world = world;
        if (head_ok) hv.stats.add(h, in_room, head, now);
        hv.have = true;
        hv.seen_ns = now;
        {
            const V3f ph = in_room ? (head_ok ? to_head(head, v) : V3f{0, 0, 0}) : v;
            hv.dist = std::sqrt(ph.x * ph.x + ph.y * ph.y + ph.z * ph.z);
        }
        // False hands (a tissue, a sheet of paper, a knee...): the tracker keeps them for seconds, but its
        // own "is this a hand?" check scores them low, while real hands in any pose (open, fist, gripping,
        // still) score high (recorded 2026-12-18: real median 0.94-0.97, false 0.13-0.55). Finds that die
        // before any check have fingertips jumping 15-30 mm a frame (real hands: ~1 mm).
        // Shown once checked high with steady fingers. Once shown, a hand stays shown while the tracker
        // follows it, even when its check falls: real hands score low at the edge of the cameras' view
        // (resting on an armrest), and false finds rarely get this far.
        const float pres = hv.stats.presence(), jit = hv.stats.jitter();
        const V3f dir = dir_from(eye, world);
        if (visible && now - hv.place_ns >= 100000000LL && now - hv.run_ns >= 300000000LL && !near_not_hand(world)) {
            add_place(world);  // the user is "playing": where this hand is, is where hands go
            hv.place_ns = now;
        }
        // The hands' places (above): how much proof a find needs here.
        const float pd = hidden || visible ? -1.0f : place_dist(world);
        const bool at_place = pd >= 0 && pd < kPlaceNearM, far = pd > kPlaceFarM;
        bool played_spot = false, calib_spot = false;
        for (const NotHandSpot& z : spots)
            if (spot_has(z, world)) (z.calib ? calib_spot : played_spot) = true;
        // Room calibration: the hands are out of view, so a find the check doesn't call a hand is something
        // in the room. (Stricter than while playing: no real hand is expected here.)
        if (hidden && hv.stats.checked() && pres >= 0 && pres < kCalibNotHand) {
            if (hv.calib_low_ns && !spot_has({hv.calib_eye, hv.calib_dir, 0, false}, world)) hv.calib_low_ns = 0;
            if (!hv.calib_low_ns) hv.calib_low_ns = now, hv.calib_eye = eye, hv.calib_dir = dir;
            if (now - hv.calib_low_ns >= kCalibLowNs) {
                if (add_calib_spot(eye, dir, now)) say("room calibration: spot %zu at (%+.2f %+.2f %+.2f)", calib_spots(), world.x, world.y, world.z);
                calib_spot = true;
            }
        } else {
            hv.calib_low_ns = 0;
        }
        if (hv.stats.checked() && pres >= 0 && pres < kNotHand) {
            // Only a find that stays in one direction: a lamp or a reflection doesn't move, while a real hand
            // that scores low (above the head, at the edge of the view) moves, and was learned as a chain
            // of spots along its path (9 spots in 2 s), after which it came back only slowly.
            if (hv.low_ns && !spot_has({hv.low_eye, hv.low_dir, 0, false}, world)) hv.low_ns = 0;
            if (!hv.low_ns) hv.low_ns = now, hv.low_eye = eye, hv.low_dir = dir;
            if (now - hv.low_ns >= kNotHandNs) {
                bool known = false;
                for (auto& z : spots)
                    if (spot_has(z, world)) { z.ns = now, known = true; break; }
                if (!known) {
                    add_spot({eye, dir, now, false});
                    say("not-a-hand spot %zu learned at (%+.2f %+.2f %+.2f)", spots.size(), world.x, world.y, world.z);
                }
                played_spot = true;
                // A hole shown on a weak proof goes; one shown on a high check goes a little later (a lamp
                // can pass one check: in a game, such holes stayed 2-7 s; real hands never scored this low
                // for this long, even at the edge of the view).
                if (hv.confirmed && (hv.by != 'c' || now - hv.low_ns >= kNotHandCheckedNs)) {
                    hv.confirmed = false, hv.hole_on = false, hv.by = 0;
                    if (verbose) say("%s hand: not a hand here, hole taken away", name);
                }
            }
        } else {
            hv.low_ns = 0;
        }
        if (hv.stats.checked() && pres >= kShowPresence) {
            if (!hv.good_ns) hv.good_ns = now;
            // A hand checked high there: not a thing after all. While playing, the calibration's spots stay (what they
            // remember is just what can pass this check); in its second part, a sure hand clears them too.
            if (!hidden && now - hv.good_ns >= kSpotClearNs) {
                const size_t n0 = spots.size();
                drop([&](const NotHandSpot& z) { return (!z.calib || (visible && pres >= kSpotShow)) && spot_has(z, world); });
                if (spots.size() != n0) log("not-a-hand spot cleared: a hand checked high there"), played_spot = false;
            }
        } else {
            hv.good_ns = 0;
        }
        const bool old_enough = now - hv.run_ns >= static_cast<int64_t>(show_after_ms) * 1000000LL;
        // The check's score depends on the room (in a darker one real hands score 0.2-0.6, like a tissue in
        // a bright one), so it is one proof among three, each enough alone:
        // 1. the check has really run and is high (as before; a find that only sits at its starting 1.0
        //    was never checked and no longer counts);
        // 2. known hand: found again where this side's confirmed hand was last seen (above, kKnownNs);
        // 3. it stays put in the room (RunStats::stays_put): resting hands the check scores low.
        if (!hv.confirmed) {
            float need = at_place ? std::min(show, kPlaceShow) : far ? std::max(show, kFarShow) : show;
            if (calib_spot) need = std::max(need, kSpotShow);
            // When the tracker is sure it is a hand (smoothed check >= 0.9), the fingertip jitter is not checked: real hands
            // in poor light or seen from above jitter 6-21 mm, and the false finds that jitter (15-31 mm) die before any check.
            const bool checked = old_enough && hv.stats.checked() && jit >= 0 && (pres >= 0.9f || jit < kMaxJitterM);
            const bool still = hv.stats.stays_put(now), check = checked && pres >= need;
            const bool put = !played_spot && !calib_spot && !far && still;
            if (check || put) {
                hv.confirmed = true, hv.stopped = false, hv.by = check ? 'c' : 's', hv.stats.mark_shown(now, hv.by);
                const V3f ph = head_ok ? to_head(head, world) : V3f{0, 0, 0};
                say("hole: %s shown (%s, check %.2f), %s, %.0f deg %s %.0f deg %s, %.2f m from the head",
                    name, check ? "check" : "stays put", pres,
                    pd < 0 ? "no hand places" : at_place ? "at the hands' places" : far ? "far from the hands' places" : "near the hands' places",
                    std::fabs(std::atan2(ph.x, -ph.z)) * 57.3f, ph.x < 0 ? "left" : "right",
                    std::fabs(std::atan2(ph.y, -ph.z)) * 57.3f, ph.y < 0 ? "down" : "up", hv.dist);
            } else if (in_place && mode == Mode::Play && ((checked && pres >= kShowPresence) || (!played_spot && still))) {
                hv.stopped = true;  // shown if it weren't for the calibration: counted if it ends without being shown
                if (!hv.refused_logged) {
                    hv.refused_logged = true;
                    const V3f ph = head_ok ? to_head(head, world) : V3f{0, 0, 0};
                    say("hole: %s refused %s (check %.2f), %.0f deg %s %.0f deg %s, %.2f m from the head", name,
                        calib_spot ? "at a remembered thing" : "far from the hands' places", pres, std::fabs(std::atan2(ph.x, -ph.z)) * 57.3f,
                        ph.x < 0 ? "left" : "right", std::fabs(std::atan2(ph.y, -ph.z)) * 57.3f, ph.y < 0 ? "down" : "up", hv.dist);
                }
            }
        }
        // A confirmed hand moves its hole. A new, unconfirmed find (the same hand scored low at the edge of
        // the view, or something else) leaves a held hole where it is until it is confirmed itself.
        if (hv.confirmed) hv.hole = world, hv.hole_ns = now, hv.hole_on = true;
    }
};

}  // namespace peek
