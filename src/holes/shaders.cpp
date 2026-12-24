#include "holes/shaders.h"

#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "core/log.h"
#include "peek_app.h"

#include "holes/holes_shm.h"

namespace peek {
namespace {

uint64_t fnv64(const std::vector<char>& v) {
    uint64_t h = 1469598103934665603ull;
    for (char c : v) h = (h ^ static_cast<uint8_t>(c)) * 1099511628211ull;
    return h;
}

std::vector<char> read_file(const std::string& path) {
    std::vector<char> v;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return v;
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) v.insert(v.end(), buf, buf + n);
    fclose(f);
    return v;
}

}  // namespace

// Make the app's variant of each of Valve's shaders it replaces, if not there yet:
// ~/.local/share/peekengine/holes/v3/h_<hash>.spv (stream picture) or f_<hash>.spv (foveal inset). The compositor uses
// the _ck ones when the colour camera accessory is not plugged in.
// made: a variant was made now (the compositor needs a restart to use it). Returns false if any is missing.
bool ensure_shaders(bool& made) {
    made = false;
    bool ok = true;
    const char* const vk = "/opt/steamvr/resources/shaders/vulkan/";
    const char* stocks[] = {"distort_ps_achromatic_se2.spv", "distort_ps_achromatic_se2_ck.spv", "fsharp_vr_se2_ps.spv",
                            "fsharp_vr_se2_ck_ps.spv"};
    const std::string dir = home() + kSharedDir + kVariantSub;  // shared by the apps, read by the shared layer
    mkdir((home() + kSharedDir).c_str(), 0755);
    mkdir((home() + kSharedDir + "/holes").c_str(), 0755);
    mkdir(dir.c_str(), 0755);
    const std::string gen = exe_dir() + "/../share/" PEEK_APP "/gen_holes_spv.py";
    for (const char* stock_name : stocks) {
        const std::string stock_path = std::string(vk) + stock_name;
        const char* stock = stock_path.c_str();
        auto code = read_file(stock);
        if (code.empty()) {
            log("can't read %s", stock);
            ok = false;
            continue;
        }
        char name[64];
        snprintf(name, sizeof name, "%s_%016llx.spv", strncmp(stock_name, "fsharp", 6) == 0 ? "f" : "h",
                 static_cast<unsigned long long>(fnv64(code)));
        const std::string out = dir + "/" + name;
        struct stat st;
        if (stat(out.c_str(), &st) == 0) continue;
        const std::string tmp = dir + "/tmp";
        const std::string cmd = "spirv-dis '" + std::string(stock) + "' -o '" + tmp + ".orig.spvasm' && python3 -I '" + gen +
                                "' '" + tmp + ".orig.spvasm' '" + tmp + ".spvasm' && spirv-as --target-env vulkan1.1 '" + tmp +
                                ".spvasm' -o '" + tmp + ".spv' && spirv-val --target-env vulkan1.1 '" + tmp + ".spv' && mv '" +
                                tmp + ".spv' '" + out + "'";
        int r = system(cmd.c_str());
        if (r != 0 || stat(out.c_str(), &st) != 0) {
            log("could not make the variant of %s (exit %d)", stock, r);
            ok = false;
            continue;
        }
        log("made %s for %s", out.c_str(), stock);
        made = true;
    }
    return ok;
}

}  // namespace peek
