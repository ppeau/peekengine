// The hands, shared by the apps built on peekengine (handpeek 2, zonepeek): one hand tracker (peek-tracker, started
// by the first app that wants hands and stopped when the last one is gone) writes them to /run/user/<uid>/peek-hands;
// every app reads them there. Positions are in SteamVR's raw tracking space (TrackingUniverseRawAndUncalibrated,
// metres), the room-fixed space the zones use too.
//
// Wanting the hands: an app touches /run/user/<uid>/peek-tracker-clients/<app> at least once a second while it does,
// and starts peek-tracker.service (systemctl --user start; starting it again while it runs does nothing). The tracker
// stops by itself when no app has touched its file for a few seconds. An app that needs every packet of the tracker
// (tracker/hands_client.h) writes its UDP port in its file.
#pragma once
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace peek {

// 127.0.0.1: the tracker's packets to peek-tracker, the head poses to the tracker (assets/tracker/tracker.conf says the
// same), and the copies of the packets Handpeek and Zonepeek ask for.
constexpr uint16_t kHandsPort = 27880, kHeadPort = 27881, kHandpeekPort = 27882, kZonepeekPort = 27883;

constexpr uint32_t kHandsMagic = 0x31444e48;  // "HND1"
constexpr int kHandPoints = 7;                // palm, wrist, then the 5 finger tips (thumb .. little)
// OpenXR XR_EXT_hand_tracking joint order: which joints the points are.
constexpr int kHandPointJoint[kHandPoints] = {0, 1, 5, 10, 15, 20, 25};

struct SharedHand {
    uint8_t tracked = 0;  // 0/1
    uint8_t pad[3] = {};
    float confidence = 0;
    float p[kHandPoints][3] = {};  // raw tracking space, metres
};

struct HandsShm {
    uint32_t magic;
    std::atomic<uint32_t> seq;  // odd while being written
    int64_t written_ns;         // CLOCK_MONOTONIC
    SharedHand hand[2];         // [0] left, [1] right
};

inline int64_t hands_now_ns() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}
inline std::string hands_run(const char* name) {
    char b[96];
    std::snprintf(b, sizeof b, "/run/user/%u/%s", static_cast<unsigned>(getuid()), name);
    return b;
}
inline std::string hands_shm_path() { return hands_run("peek-hands"); }
inline std::string tracker_clients_dir() { return hands_run("peek-tracker-clients"); }

// The writer side (peek-tracker).
class HandsWriter {
public:
    bool open() {
        int fd = ::open(hands_shm_path().c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (fd < 0) return false;
        if (ftruncate(fd, sizeof(HandsShm)) != 0) { ::close(fd); return false; }
        void* p = mmap(nullptr, sizeof(HandsShm), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        ::close(fd);
        if (p == MAP_FAILED) return false;
        s_ = static_cast<HandsShm*>(p);
        s_->magic = kHandsMagic;
        return true;
    }
    void write(const SharedHand (&h)[2]) {
        if (!s_) return;
        const uint32_t q = s_->seq.load(std::memory_order_relaxed);
        s_->seq.store(q + 1, std::memory_order_release);
        std::atomic_thread_fence(std::memory_order_release);
        std::memcpy(s_->hand, h, sizeof h);
        s_->written_ns = hands_now_ns();
        std::atomic_thread_fence(std::memory_order_release);
        s_->seq.store(q + 2, std::memory_order_release);
    }
    ~HandsWriter() {
        if (s_) munmap(s_, sizeof(HandsShm));
    }

private:
    HandsShm* s_ = nullptr;
};

// The reader side (the apps). read(): false if there are no hands newer than max_age_ns.
class HandsReader {
public:
    bool read(SharedHand (&out)[2], int64_t max_age_ns = 300000000LL) {
        if (!s_ && !map()) return false;
        for (int tries = 0; tries < 4; ++tries) {
            const uint32_t a = s_->seq.load(std::memory_order_acquire);
            if (a & 1) continue;
            std::atomic_thread_fence(std::memory_order_acquire);
            SharedHand h[2];
            std::memcpy(h, s_->hand, sizeof h);
            const int64_t t = s_->written_ns;
            std::atomic_thread_fence(std::memory_order_acquire);
            if (s_->seq.load(std::memory_order_acquire) != a) continue;
            if (s_->magic != kHandsMagic || hands_now_ns() - t > max_age_ns) return false;
            std::memcpy(out, h, sizeof h);
            return true;
        }
        return false;
    }
    ~HandsReader() {
        if (s_) munmap(s_, sizeof(HandsShm));
    }

private:
    bool map() {
        int fd = ::open(hands_shm_path().c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return false;
        struct stat st {};
        if (fstat(fd, &st) != 0 || st.st_size < static_cast<off_t>(sizeof(HandsShm))) { ::close(fd); return false; }
        void* p = mmap(nullptr, sizeof(HandsShm), PROT_READ, MAP_SHARED, fd, 0);
        ::close(fd);
        if (p == MAP_FAILED) return false;
        s_ = static_cast<HandsShm*>(const_cast<void*>(p));
        return true;
    }
    HandsShm* s_ = nullptr;
};

// An app saying it wants the hands (touch once a second).
inline void tracker_client_beat(const char* app, uint16_t port = 0) {
    mkdir(tracker_clients_dir().c_str(), 0755);
    const std::string f = tracker_clients_dir() + "/" + app;
    int fd = ::open(f.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
    if (fd >= 0) {
        char b[8];
        const int n = port ? std::snprintf(b, sizeof b, "%u\n", port) : 0;
        if (n && pwrite(fd, b, static_cast<size_t>(n), 0) != n) {}  // (the touch below is what matters)
        futimens(fd, nullptr);
        ::close(fd);
    }
}
inline void tracker_client_leave(const char* app) { unlink((tracker_clients_dir() + "/" + app).c_str()); }

}  // namespace peek
