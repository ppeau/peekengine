// SteamVR's camera/forceSceneAlphaBlending draws the passthrough wherever the PC stream's picture is see-through: that is
// how every hole shows. It costs power (about 3 W measured in a game with an earlier version), so it is on only while an
// app has holes. One setting for all the apps: the first that needs it turns it on, the last one turns it off, and it is
// never turned off when something else than these apps had it on.
//   ~/.config/peekengine/blending/ours        one of the apps turned it on
//   ~/.config/peekengine/blending/<app>       <app> needs it now (counts only while <app>-holes runs)
// Both take effect without restarting SteamVR. The files outlive a crash: the next app to stop cleans up. "ours" also stays
// after the setting was turned off: SteamVR may be quitting and lose the change. peek-settle (scripts/peek-settle.sh), run when
// an app ends, removes it once SteamVR has saved the setting as off.
#pragma once
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <openvr.h>

namespace peek {

inline std::string home_dir() { const char* h = getenv("HOME"); return h ? h : "."; }
inline std::string blending_dir() { return home_dir() + "/.config/peekengine/blending"; }

// Is a program with this name running (like pgrep -x)? Names are cut at 15 letters, as the system does.
inline bool program_runs(const std::string& name) {
    DIR* d = opendir("/proc");
    if (!d) return false;
    bool found = false;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        char comm[64] = {};
        if (FILE* f = fopen((std::string("/proc/") + e->d_name + "/comm").c_str(), "r")) {
            if (fgets(comm, sizeof comm, f)) comm[strcspn(comm, "\n")] = 0;
            fclose(f);
        }
        if (name.substr(0, 15) == comm) { found = true; break; }
    }
    closedir(d);
    return found;
}
inline void touch_file(const std::string& p) { if (FILE* f = fopen(p.c_str(), "w")) fclose(f); }
inline bool file_there(const std::string& p) { return access(p.c_str(), F_OK) == 0; }

// Marks of the versions before this file (Handpeek 1.x, Zonepeek's first ones): theirs is ours now.
inline void take_old_blending_marks() {
    for (const char* a : {"handpeek", "zonepeek"}) {
        const std::string old = home_dir() + "/.config/" + a + "/alpha-blending-on";
        if (file_there(old)) touch_file(blending_dir() + "/ours"), unlink(old.c_str());
    }
}

// app needs the holes to show. True if this call turned the setting on. Cheap: call it again every few seconds.
inline bool blending_on(const char* app) {
    mkdir((home_dir() + "/.config").c_str(), 0755), mkdir((home_dir() + "/.config/peekengine").c_str(), 0755);
    mkdir(blending_dir().c_str(), 0755);
    take_old_blending_marks();
    const std::string mine = blending_dir() + "/" + app;
    if (!file_there(mine)) touch_file(mine);
    vr::EVRSettingsError e = vr::VRSettingsError_None;
    if (vr::VRSettings()->GetBool("camera", "forceSceneAlphaBlending", &e) && e == vr::VRSettingsError_None) return false;
    touch_file(blending_dir() + "/ours");
    vr::VRSettings()->SetBool("camera", "forceSceneAlphaBlending", true, &e);
    return e == vr::VRSettingsError_None;
}

// app doesn't any more. True if the setting was turned off: no other app needs it, and one of them had turned it on.
inline bool blending_off(const char* app) {
    take_old_blending_marks();
    unlink((blending_dir() + "/" + app).c_str());
    if (DIR* d = opendir(blending_dir().c_str())) {
        bool other = false;
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n[0] == '.' || n == "ours") continue;
            if (program_runs(n + "-holes")) other = true;
            else unlink((blending_dir() + "/" + n).c_str());  // it stopped without saying so
        }
        closedir(d);
        if (other) return false;
    }
    if (!file_there(blending_dir() + "/ours")) return false;
    if (std::strcmp(app, "handpeek") != 0 && program_runs("handpeek-holes")) {  // Handpeek 1.x: it turns it off itself
        touch_file(home_dir() + "/.config/handpeek/alpha-blending-on");
        unlink((blending_dir() + "/ours").c_str());
        return false;
    }
    vr::EVRSettingsError e = vr::VRSettingsError_None;
    vr::VRSettings()->SetBool("camera", "forceSceneAlphaBlending", false, &e);
    return e == vr::VRSettingsError_None;
}

}  // namespace peek
