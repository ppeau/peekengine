// The hand tracker (<app>-tracker, built from third_party/umeframe) runs only while the app does: it uses the
// cameras and a few cores. TrackerLink starts it, sends it the head pose it needs to place the hands in the room,
// and stops it. Hands arrive as UDP packets (fht/protocol.h) on 127.0.0.1:kHandsPort.
#pragma once
#include <atomic>
#include <cstdint>
#include <thread>

namespace peek {

// The tracker's config (assets/tracker/tracker.conf) says the same.
constexpr uint16_t kHandsPort = 27880, kHeadPort = 27881;

class TrackerLink {
public:
    // Starts <app>-tracker.service. Another hand tracker on the same cameras (an earlier install of the one the
    // engine is built from) is paused meanwhile and started again by stop(). Then sends the head pose from SteamVR
    // (vr::VRSystem() must be up) every 5 ms. verbose: logs how many were sent every 10 s.
    void start(bool verbose);
    // Stops the head poses and the tracker. Also run by the destructor.
    void stop();
    ~TrackerLink() { stop(); }

private:
    void send_head_poses();
    std::atomic<bool> stop_{false};
    std::thread thread_;
    bool verbose_ = false, running_ = false, paused_other_ = false;
};

}  // namespace peek
