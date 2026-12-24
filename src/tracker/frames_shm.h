// Camera pictures of the room, shared by peek-tracker for finding the room again (room/room_finder.h): the two lower
// tracking cameras, a few times a second, with where each camera was (SteamVR's raw tracking space) when the picture
// was taken. In /run/user/<uid>/peek-frames (memory, never a disk), written only while an app wants them.
//
// Wanting them: an app touches /run/user/<uid>/peek-tracker-clients/frames.<app> at least once a second, and starts
// peek-tracker.service, as for the hands (hands_shm.h). While only "frames." files are touched the tracker shares
// pictures and doesn't look for hands at all.
#pragma once
#include <dirent.h>

#include "hands_shm.h"

namespace peek {

constexpr uint32_t kFramesMagic = 0x31474d49;  // "IMG1"
constexpr int kFrameMaxW = 1280, kFrameMaxH = 1088;
constexpr int kFrameSets = 2;  // the newest set, and the one before (being read, maybe)

struct CameraFrame {
    int32_t width = 0, height = 0;
    double fx = 0, fy = 0, cx = 0, cy = 0, k[4] = {};  // Kannala-Brandt fisheye
    float room_from_camera[3][4] = {};                 // camera: x right, y down, z forward; metres
    uint8_t luma[kFrameMaxW * kFrameMaxH];
};
struct FrameSetShm {
    std::atomic<uint32_t> seq;  // odd while being written
    uint32_t pad;
    int64_t taken_ns;           // CLOCK_MONOTONIC, exposure
    int64_t number;             // 1, 2, 3...
    CameraFrame cam[2];         // [0] left, [1] right
};
struct FramesShm {
    uint32_t magic, size;
    std::atomic<uint32_t> newest;  // the last set written
    uint32_t pad;
    FrameSetShm set[kFrameSets];
};
inline std::string frames_shm_path() { return hands_run("peek-frames"); }

// Seconds since the newest touch of a clients file whose name starts with "frames." (frames = true) or doesn't.
inline double tracker_client_age(bool frames) {
    double best = 1e9;
    const std::string dir = tracker_clients_dir();
    DIR* d = opendir(dir.c_str());
    if (!d) return best;
    timespec now{};
    clock_gettime(CLOCK_REALTIME, &now);
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.' || (std::strncmp(e->d_name, "frames.", 7) == 0) != frames) continue;
        struct stat st {};
        if (stat((dir + "/" + e->d_name).c_str(), &st) != 0) continue;
        const double age = double(now.tv_sec - st.st_mtim.tv_sec) + (now.tv_nsec - st.st_mtim.tv_nsec) * 1e-9;
        if (age < best) best = age;
    }
    closedir(d);
    return best;
}

inline FramesShm* map_frames(bool write) {
    const int fd = ::open(frames_shm_path().c_str(), write ? O_RDWR | O_CREAT | O_CLOEXEC : O_RDONLY | O_CLOEXEC, 0600);
    if (fd < 0) return nullptr;
    struct stat st {};
    const off_t want = static_cast<off_t>(sizeof(FramesShm));
    if (write ? ftruncate(fd, want) != 0 : (fstat(fd, &st) != 0 || st.st_size < want)) { ::close(fd); return nullptr; }
    void* p = mmap(nullptr, sizeof(FramesShm), write ? PROT_READ | PROT_WRITE : PROT_READ, MAP_SHARED, fd, 0);
    ::close(fd);
    return p == MAP_FAILED ? nullptr : static_cast<FramesShm*>(p);
}

// The writer (peek-trackerd): fill(cam) copies the pictures in.
class FramesWriter {
public:
    template <class Fill>
    bool write(int64_t taken_ns, Fill fill) {
        if (!s_) {
            if (!(s_ = map_frames(true))) return false;
            s_->magic = kFramesMagic, s_->size = sizeof(FramesShm);
        }
        const uint32_t i = (s_->newest.load() + 1) % kFrameSets;
        FrameSetShm& f = s_->set[i];
        const uint32_t q = f.seq.load(std::memory_order_relaxed) | 1;
        f.seq.store(q, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        fill(f.cam);
        f.taken_ns = taken_ns, f.number = ++number_;
        f.seq.store(q + 1, std::memory_order_release);
        s_->newest.store(i, std::memory_order_release);
        return true;
    }
    // No app wants pictures any more: give the memory back, keep nothing of the room.
    void drop() {
        if (!s_) return;
        munmap(s_, sizeof(FramesShm)), s_ = nullptr;
        unlink(frames_shm_path().c_str());
    }
    ~FramesWriter() { drop(); }

private:
    FramesShm* s_ = nullptr;
    int64_t number_ = 0;
};

// The reader. read(use): use(const FrameSetShm&) must copy what it needs; true if that copy is whole and newer than
// the last one read.
class FramesReader {
public:
    template <class Use>
    bool read(Use use) {
        struct stat st {};
        // the tracker makes the file afresh each time it starts sharing
        if (stat(frames_shm_path().c_str(), &st) != 0) { close(); return false; }
        if (s_ && st.st_ino != ino_) close();
        if (!s_) {
            if (!(s_ = map_frames(false))) return false;
            ino_ = st.st_ino;
        }
        if (s_->magic != kFramesMagic || s_->size != sizeof(FramesShm)) { close(); return false; }
        const FrameSetShm& f = s_->set[s_->newest.load(std::memory_order_acquire) % kFrameSets];
        const uint32_t a = f.seq.load(std::memory_order_acquire);
        if (a == 0 || (a & 1) || f.taken_ns == last_ || hands_now_ns() - f.taken_ns > 1000000000LL) return false;
        const int64_t t = f.taken_ns;
        use(f);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (f.seq.load(std::memory_order_acquire) != a) return false;
        last_ = t;
        return true;
    }
    void close() {
        if (s_) munmap(s_, sizeof(FramesShm)), s_ = nullptr;
    }
    ~FramesReader() { close(); }

private:
    FramesShm* s_ = nullptr;
    ino_t ino_ = 0;
    int64_t last_ = 0;
};

}  // namespace peek
