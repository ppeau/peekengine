// peek-tracker: the hand tracker shared by the apps built on peekengine (peek-tracker.service, started by the first
// app that wants the hands, see tracker/hands_shm.h).
//  - runs peek-trackerd (the hand tracker, third_party/umeframe) and feeds it the head pose from SteamVR, in the raw
//    tracking space, so the hands come out in that room-fixed space;
//  - receives its hands (UDP, 127.0.0.1:kHandsPort) and writes them to /run/user/<uid>/peek-hands;
//  - sends a copy of each packet to the apps that ask for them (tracker/hands_client.h);
//  - stops when no app has wanted the hands for a few seconds.
// While it runs, the older UmeFrame tracker (fht-trackerd.service) is paused, and started again when it stops: both
// use the same cameras. It doesn't start while Handpeek 1's own tracker (handpeek-tracker.service) runs.
#include <arpa/inet.h>
#include <dirent.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include <openvr.h>

#include "fht/protocol.h"
#include "output/packet.h"
#include "tracker/hands_shm.h"

namespace {
std::atomic<bool> g_stop{false};
FILE* g_log = nullptr;

void log(const char* fmt, ...) {
    if (!g_log) return;
    time_t t = time(nullptr);
    char ts[32];
    strftime(ts, sizeof ts, "%H:%M:%S", localtime(&t));
    std::fprintf(g_log, "%s ", ts);
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(g_log, fmt, ap);
    va_end(ap);
    std::fprintf(g_log, "\n");
    std::fflush(g_log);
}
bool run(const char* cmd) { return system(cmd) == 0; }
std::string home() { const char* h = getenv("HOME"); return h ? h : ""; }

// Newest touch of an app's file in the clients folder, CLOCK_REALTIME seconds (0: none). ports: of the apps there now
// that want a copy of the packets.
time_t newest_client(std::vector<uint16_t>& ports) {
    ports.clear();
    time_t best = 0;
    const std::string dir = peek::tracker_clients_dir();
    DIR* d = opendir(dir.c_str());
    if (!d) return 0;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        struct stat st {};
        const std::string p = dir + "/" + e->d_name;
        if (stat(p.c_str(), &st) != 0) continue;
        if (st.st_mtime > best) best = st.st_mtime;
        if (!st.st_size || time(nullptr) - st.st_mtime > 4) continue;
        if (FILE* f = std::fopen(p.c_str(), "r")) {
            unsigned v = 0;
            if (std::fscanf(f, "%u", &v) == 1 && v > 1024 && v < 65536 && v != peek::kHandsPort && v != peek::kHeadPort)
                ports.push_back(static_cast<uint16_t>(v));
            std::fclose(f);
        }
    }
    closedir(d);
    return best;
}

void quat_from(const float m[3][4], fht::wire::Pose& p) {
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
    p.px = m[0][3], p.py = m[1][3], p.pz = m[2][3], p.qw = w, p.qx = x, p.qy = y, p.qz = z;
}

// Head poses (raw space) to the tracker every 5 ms, as long as SteamVR is up.
void head_poses() {
    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET, a.sin_port = htons(peek::kHeadPort), a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bool vr_up = false;
    while (!g_stop) {
        if (!vr_up) {
            vr::EVRInitError e = vr::VRInitError_None;
            vr::VR_Init(&e, vr::VRApplication_Background);
            vr_up = e == vr::VRInitError_None;
            if (!vr_up) { sleep(2); continue; }
            log("SteamVR: connected");
        }
        vr::TrackedDevicePose_t hp{};
        vr::VRSystem()->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseRawAndUncalibrated, 0.0f, &hp, 1);
        fht::wire::HeadPose h{};
        h.magic = fht::wire::kHeadMagic, h.version = 2, h.size = sizeof h;
        h.timestamp_ns = peek::hands_now_ns();
        h.valid = hp.bPoseIsValid ? 1 : 0;
        quat_from(hp.mDeviceToAbsoluteTracking.m, h.pose);
        if (h.valid) sendto(s, &h, sizeof h, 0, reinterpret_cast<sockaddr*>(&a), sizeof a);
        vr::VREvent_t ev;
        while (vr::VRSystem()->PollNextEvent(&ev, sizeof ev))
            if (ev.eventType == vr::VREvent_Quit) {
                vr::VRSystem()->AcknowledgeQuit_Exiting();
                vr::VR_Shutdown();
                vr_up = false;
                log("SteamVR: quitting");
                break;
            }
        usleep(5000);
    }
    if (vr_up) vr::VR_Shutdown();
    close(s);
}
}  // namespace

int main() {
    g_log = std::fopen(peek::hands_run("peek-tracker.log").c_str(), "a");
    signal(SIGTERM, [](int) { g_stop = true; });
    signal(SIGINT, [](int) { g_stop = true; });
    signal(SIGPIPE, SIG_IGN);
    if (run("systemctl --user --quiet is-active handpeek-tracker.service 2>/dev/null")) {
        log("Handpeek 1's own tracker is running: not starting (update Handpeek)");
        return 0;
    }
    const bool paused_other = run("systemctl --user --quiet is-active fht-trackerd.service 2>/dev/null");
    if (paused_other) run("systemctl --user stop fht-trackerd.service >/dev/null 2>&1"), log("paused fht-trackerd");

    // the tracker itself
    const std::string bin = home() + "/.local/share/peekengine/bin/peek-trackerd";
    const std::string conf = home() + "/.config/peekengine/tracker.conf";
    pid_t child = fork();
    if (child == 0) {
        setpgid(0, 0);
        execl(bin.c_str(), "peek-trackerd", "--config", conf.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    log("started peek-trackerd (pid %d)", static_cast<int>(child));

    std::thread heads(head_poses);
    peek::HandsWriter out;
    if (!out.open()) log("can't write %s", peek::hands_shm_path().c_str());

    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a{};
    a.sin_family = AF_INET, a.sin_port = htons(peek::kHandsPort), a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) log("can't listen on port %d", peek::kHandsPort);

    const time_t started = time(nullptr);
    time_t last_check = 0;
    int idle_s = 0, packets = 0, exit_code = 0;
    int64_t last_report = peek::hands_now_ns();
    std::vector<uint16_t> ports;
    newest_client(ports);
    uint8_t buf[4096];
    while (!g_stop) {
        pollfd p{s, POLLIN, 0};
        if (poll(&p, 1, 200) > 0) {
            const ssize_t n = recv(s, buf, sizeof buf, 0);
            for (const uint16_t port : ports) {  // (an app that has just gone: nobody listens, nothing happens)
                sockaddr_in to{};
                to.sin_family = AF_INET, to.sin_port = htons(port), to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                if (n > 0) sendto(s, buf, static_cast<size_t>(n), MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&to), sizeof to);
            }
            fht::wire::Packet pk;
            if (n > 0 && fht::read_packet(buf, static_cast<int>(n), pk) && !(pk.flags & fht::wire::kAhead)) {
                peek::SharedHand h[2];
                for (int i = 0; i < 2; ++i) {
                    const auto& src = pk.hands[i];
                    const int side = src.side == 1 ? 1 : 0;
                    h[side].tracked = src.tracked && (pk.flags & fht::wire::kRoomSpace) ? 1 : 0;
                    h[side].confidence = src.confidence;
                    for (int k = 0; k < peek::kHandPoints; ++k) {
                        const auto& j = src.joints[peek::kHandPointJoint[k]].pose;
                        h[side].p[k][0] = j.px, h[side].p[k][1] = j.py, h[side].p[k][2] = j.pz;
                    }
                }
                out.write(h);
                ++packets;
            }
        }
        const time_t now = time(nullptr);
        if (now != last_check) {
            last_check = now;
            // the apps still want the hands?
            const time_t newest = newest_client(ports);
            if (now - started > 10 && now - newest > 4) {
                if (++idle_s >= 5) { log("no app wants the hands: stopping"); break; }
            } else {
                idle_s = 0;
            }
            int st = 0;
            if (waitpid(child, &st, WNOHANG) == child) {
                log("peek-trackerd stopped (status %d)", st);
                child = -1, exit_code = 1;
                break;
            }
        }
        if (peek::hands_now_ns() - last_report > 30000000000LL) {
            log("hands: %d packets in 30 s", packets);
            packets = 0, last_report = peek::hands_now_ns();
        }
    }
    g_stop = true;
    close(s);
    if (child > 0) {
        kill(-child, SIGTERM);
        for (int i = 0; i < 30 && waitpid(child, nullptr, WNOHANG) != child; ++i) usleep(100000);
        kill(-child, SIGKILL);
        waitpid(child, nullptr, WNOHANG);
    }
    heads.join();
    if (paused_other) run("systemctl --user start fht-trackerd.service >/dev/null 2>&1"), log("started fht-trackerd again");
    log("stopped");
    return exit_code;
}
