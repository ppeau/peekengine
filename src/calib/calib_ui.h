// What every app needs around the room calibration (calib/room_calibration.h): its card in front of the eyes, the
// controller's buttons, and the hand drawn over your hand while the hands are measured.
#pragma once
#include <arpa/inet.h>
#include <netinet/in.h>
#include <openvr.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdlib>
#include <string>

#include "calib/calib_card.h"
#include "calib/hand_judge.h"
#include "calib/room_calibration.h"
#include "fht/debug_view.h"
#include "fht/protocol.h"
#include "vr/vk_textures.h"

namespace peek {

// The card: in the middle of the view, above everything (dashboard included). The overlay exists only while there is a
// card to show.
class CalibOverlay {
public:
    CalibOverlay(VkTextures& vk, const std::string& key, const std::string& name) : vk_(vk), id_(key), name_(name) { vk_.own(tex_); }
    // key: what the card shows, to draw it again only when it changes, at most 12 times a second. Empty: no card.
    template <class F>
    void show(const std::string& key, F card, int64_t now) {
        if (key.empty()) return drop();
        if (key == key_ || now - drawn_ns_ < 80000000LL) return;
        drawn_ns_ = now;
        vr::IVROverlay* ov = vr::VROverlay();
        if (h_ == vr::k_ulOverlayHandleInvalid) {
            if (ov->CreateOverlay(id_.c_str(), name_.c_str(), &h_) != vr::VROverlayError_None) return void(h_ = vr::k_ulOverlayHandleInvalid);
            ov->SetOverlayWidthInMeters(h_, CalibCard::kWide);
            ov->SetOverlaySortOrder(h_, 200);
            vr::HmdMatrix34_t at{};  // 1.1 m ahead of the eyes, in the middle
            at.m[0][0] = at.m[1][1] = at.m[2][2] = 1, at.m[2][3] = -1.1f;
            ov->SetOverlayTransformTrackedDeviceRelative(h_, vr::k_unTrackedDeviceIndex_Hmd, &at);
        }
        card().draw(pic_);
        vk_.upload(tex_, pic_.data(), CalibCard::kW, CalibCard::kH, ov, h_);
        if (key_.empty()) ov->ShowOverlay(h_);
        key_ = key;
    }
    void drop() {
        if (h_ != vr::k_ulOverlayHandleInvalid) vr::VROverlay()->DestroyOverlay(h_), h_ = vr::k_ulOverlayHandleInvalid;
        key_.clear();
    }

private:
    VkTextures& vk_;
    VkTextures::Target tex_;
    Canvas pic_{CalibCard::kW, CalibCard::kH};
    std::string id_, name_, key_;
    vr::VROverlayHandle_t h_ = vr::k_ulOverlayHandleInvalid;
    int64_t drawn_ns_ = 0;
};

// A, B and "a finger touches the controller", from the app's action manifest (the set /actions/calibration, the same in
// every app). Only listened to while the calibration runs.
class CalibButtons {
public:
    void read(RoomCalibration::Buttons& b) {
        vr::IVRInput* in = vr::VRInput();
        if (!set_) {
            in->GetActionSetHandle("/actions/calibration", &set_);
            in->GetActionHandle("/actions/calibration/in/next", &a_);
            in->GetActionHandle("/actions/calibration/in/abandon", &b_);
            in->GetActionHandle("/actions/calibration/in/held", &held_);
        }
        vr::VRActiveActionSet_t as{};
        as.ulActionSet = set_;
        in->UpdateActionState(&as, sizeof as, 1);
        b.a = down(a_), b.b = down(b_), b.held = down(held_);
    }

private:
    static bool down(vr::VRActionHandle_t h) {
        vr::InputDigitalActionData_t d{};
        vr::VRInput()->GetDigitalActionData(h, &d, sizeof d, vr::k_ulInvalidInputValueHandle);
        return d.bActive && d.bState;
    }
    vr::VRActionSetHandle_t set_ = 0;
    vr::VRActionHandle_t a_ = 0, b_ = 0, held_ = 0;
};

// The glassy violet hand over your hand (bin/<app>-handview, UmeFrame's fht_handview): you see that the tracker has your
// hand and how it sees it. It gets the hands from here, in SteamVR's raw tracking space (UDP 127.0.0.1:27873).
class HandView {
public:
    HandView(const std::string& app, const std::string& bin_dir) : app_(app), dir_(bin_dir) {
        sock_ = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        to_.sin_family = AF_INET, to_.sin_port = htons(fht::debugview::kPort), to_.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    }
    ~HandView() {
        run(false);
        if (sock_ >= 0) close(sock_);
    }
    // false: it can't be started.
    bool run(bool on) {
        if (on == running_) return true;
        running_ = on;
        const std::string cmd = on ? "/usr/bin/systemd-run --user --unit=" + app_ + "-handview --collect '" + dir_ + "/" + app_ +
                                         "-handview' --show hand --look ghost --color 9C7BFF --when always >/dev/null 2>&1"
                                   : "systemctl --user stop " + app_ + "-handview.service >/dev/null 2>&1";
        return std::system(cmd.c_str()) == 0 || !on;
    }
    void send(const fht::wire::Packet& p, const vr::HmdMatrix34_t& head, int64_t now) {
        if (sock_ < 0) return;
        for (const auto& h : p.hands) {
            if (!h.tracked) continue;
            fht::debugview::HandPacket dp;
            dp.side = h.side == 1 ? 1 : 0, dp.valid = 1, dp.steady_ns = now;
            for (int j = 0; j < fht::debugview::kJoints; ++j) {
                const auto& q = h.joints[j].pose;
                const V3f a{q.px, q.py, q.pz}, r = p.flags & fht::wire::kRoomSpace ? a : to_room(head, a);
                dp.joints[j][0] = r.x, dp.joints[j][1] = r.y, dp.joints[j][2] = r.z;
            }
            sendto(sock_, &dp, sizeof dp, 0, reinterpret_cast<const sockaddr*>(&to_), sizeof to_);
        }
    }

private:
    std::string app_, dir_;
    bool running_ = false;
    int sock_ = -1;
    sockaddr_in to_{};
};

}  // namespace peek
