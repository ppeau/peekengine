// An app's link to the shared hand tracker (peek-tracker, tracker/hands_shm.h) when it needs every packet of the hands
// (all the joints, the scores), not only the points in /run/user/<uid>/peek-hands: the tracker sends a copy of each of
// its packets (fht/protocol.h, SteamVR's raw tracking space) to the UDP port the app names in its clients file.
// The tracker is started when it isn't running, and stops by itself once no app wants it.
#pragma once
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <atomic>
#include <cstdlib>
#include <string>
#include <thread>

#include "tracker/hands_shm.h"

namespace peek {

class HandsClient {
public:
    // app: the name in the clients folder. port: this app's own (kHandpeekPort). false: the port is taken.
    bool start(const char* app, uint16_t port) {
        app_ = app, port_ = port, stop_ = false;
        sock_ = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET, a.sin_port = htons(port), a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (sock_ < 0 || bind(sock_, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
            if (sock_ >= 0) ::close(sock_), sock_ = -1;
            return false;
        }
        tracker_client_beat(app, port);  // before the tracker starts: it finds an app that wants the hands
        th_ = std::thread([this] {
            for (int tick = 0; !stop_; ++tick) {
                if (tick % 10 == 0) tracker_client_beat(app_.c_str(), port_);
                if (tick % 50 == 0 && system("systemctl --user --quiet is-active peek-tracker.service 2>/dev/null") != 0)
                    failed_ = system("systemctl --user start --no-block peek-tracker.service >/dev/null 2>&1") != 0;
                usleep(100000);
            }
        });
        return true;
    }
    void stop() {
        stop_ = true;
        if (th_.joinable()) th_.join();
        if (sock_ >= 0) {
            ::close(sock_), sock_ = -1;
            tracker_client_leave(app_.c_str());
        }
    }
    ~HandsClient() { stop(); }
    int fd() const { return sock_; }           // packets to recv(); -1: not started
    bool failed() const { return failed_; }    // the tracker can't be started (not installed)

private:
    std::string app_;
    uint16_t port_ = 0;
    int sock_ = -1;
    std::thread th_;
    std::atomic<bool> stop_{false}, failed_{false};
};

}  // namespace peek
