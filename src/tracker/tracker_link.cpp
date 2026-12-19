#include "tracker/tracker_link.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <openvr.h>

#include <cmath>
#include <cstdlib>

#include "core/log.h"
#include "fht/protocol.h"
#include "peek_app.h"

namespace peek {
namespace {
bool run(const char* cmd) { return system(cmd) == 0; }
}  // namespace

void TrackerLink::start(bool verbose) {
    if (running_) return;
    running_ = true, verbose_ = verbose, stop_ = false;
    paused_other_ = run("systemctl --user --quiet is-active fht-trackerd.service 2>/dev/null");
    if (paused_other_) run("systemctl --user stop fht-trackerd.service >/dev/null 2>&1");
    if (!run("systemctl --user start " PEEK_APP "-tracker.service >/dev/null 2>&1"))
        log("can't start " PEEK_APP "-tracker.service (reinstall " PEEK_APP ")");
    thread_ = std::thread([this] { send_head_poses(); });
}

void TrackerLink::stop() {
    if (!running_) return;
    running_ = false;
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    run("systemctl --user stop " PEEK_APP "-tracker.service >/dev/null 2>&1");
    if (paused_other_) run("systemctl --user start fht-trackerd.service >/dev/null 2>&1");
}

// The tracker places the hands in the room with the head pose at each camera frame's time: sent every 5 ms, with
// the time it was read (it keeps the last second and interpolates).
void TrackerLink::send_head_poses() {
    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(kHeadPort);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int sent = 0, tries = 0;
    int64_t since = mono_ns();
    while (!stop_) {
        vr::TrackedDevicePose_t hp{};
        vr::VRSystem()->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseStanding, 0.0f, &hp, 1);
        fht::wire::HeadPose h{};
        h.magic = fht::wire::kHeadMagic;
        h.version = 2;
        h.size = sizeof h;
        h.timestamp_ns = mono_ns();
        h.valid = hp.bPoseIsValid ? 1 : 0;
        const auto& m = hp.mDeviceToAbsoluteTracking.m;
        h.pose.px = m[0][3], h.pose.py = m[1][3], h.pose.pz = m[2][3];
        // rotation matrix -> quaternion
        const float tr = m[0][0] + m[1][1] + m[2][2];
        float w, x, y, z;
        if (tr > 0) {
            const float k = 0.5f / std::sqrt(tr + 1.0f);
            w = 0.25f / k, x = (m[2][1] - m[1][2]) * k, y = (m[0][2] - m[2][0]) * k, z = (m[1][0] - m[0][1]) * k;
        } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
            const float k = 2.0f * std::sqrt(1.0f + m[0][0] - m[1][1] - m[2][2]);
            w = (m[2][1] - m[1][2]) / k, x = 0.25f * k, y = (m[0][1] + m[1][0]) / k, z = (m[0][2] + m[2][0]) / k;
        } else if (m[1][1] > m[2][2]) {
            const float k = 2.0f * std::sqrt(1.0f + m[1][1] - m[0][0] - m[2][2]);
            w = (m[0][2] - m[2][0]) / k, x = (m[0][1] + m[1][0]) / k, y = 0.25f * k, z = (m[1][2] + m[2][1]) / k;
        } else {
            const float k = 2.0f * std::sqrt(1.0f + m[2][2] - m[0][0] - m[1][1]);
            w = (m[1][0] - m[0][1]) / k, x = (m[0][2] + m[2][0]) / k, y = (m[1][2] + m[2][1]) / k, z = 0.25f * k;
        }
        h.pose.qw = w, h.pose.qx = x, h.pose.qy = y, h.pose.qz = z;
        if (h.valid) sendto(s, &h, sizeof h, 0, reinterpret_cast<sockaddr*>(&a), sizeof a), ++sent;
        ++tries;
        if (verbose_ && h.timestamp_ns - since >= 10000000000LL) {
            log("head poses to the tracker: %d of %d valid in 10 s", sent, tries);
            sent = tries = 0, since = h.timestamp_ns;
        }
        usleep(5000);
    }
    close(s);
}

}  // namespace peek
