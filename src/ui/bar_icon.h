// The app's icon in the dashboard's bar, one picture per state (the coloured square).
//
// Steam's bar on the Frame is a web page: it asks for the icon as soon as the app is there, and if there is none yet it shows
// a question mark and never asks again (its image's onError; seen 2026-12-24 with two apps open). So the pictures are
// written before the overlay is created, the first is given right after, and they are never changed twice within a
// second. They go out as PNG files: a Vulkan texture is asked for again only once or twice (measured 2026-12-20).
#pragma once

#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "openvr.h"

namespace peek {

// A PNG file of an RGBA picture (not compressed: the icon is small), for IVROverlay::SetOverlayFromFile.
inline bool write_png(const std::string& path, const uint8_t* rgba, int w, int h) {
    static uint32_t table[256];
    if (!table[1])
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    auto be32 = [](std::vector<uint8_t>& v, uint32_t x) {
        for (int s = 24; s >= 0; s -= 8) v.push_back(static_cast<uint8_t>(x >> s));
    };
    auto chunk = [&](const char* type, const std::vector<uint8_t>& data) {
        be32(out, static_cast<uint32_t>(data.size()));
        const size_t from = out.size();
        out.insert(out.end(), type, type + 4);
        out.insert(out.end(), data.begin(), data.end());
        uint32_t c = 0xFFFFFFFFu;
        for (size_t i = from; i < out.size(); ++i) c = table[(c ^ out[i]) & 0xFF] ^ (c >> 8);
        be32(out, c ^ 0xFFFFFFFFu);
    };
    std::vector<uint8_t> hdr;
    be32(hdr, static_cast<uint32_t>(w)), be32(hdr, static_cast<uint32_t>(h));
    hdr.insert(hdr.end(), {8, 6, 0, 0, 0});  // 8 bits, RGBA
    chunk("IHDR", hdr);
    std::vector<uint8_t> raw;  // each row: filter byte 0, then the pixels
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), rgba + static_cast<size_t>(y) * w * 4, rgba + static_cast<size_t>(y + 1) * w * 4);
    }
    std::vector<uint8_t> z = {0x78, 0x01};  // zlib, stored blocks
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) a = (a + v) % 65521, b = (b + a) % 65521;
    for (size_t i = 0; i < raw.size();) {
        const size_t n = std::min<size_t>(65535, raw.size() - i);
        z.push_back(i + n == raw.size() ? 1 : 0);
        z.push_back(static_cast<uint8_t>(n)), z.push_back(static_cast<uint8_t>(n >> 8));
        z.push_back(static_cast<uint8_t>(~n)), z.push_back(static_cast<uint8_t>(~n >> 8));
        z.insert(z.end(), raw.begin() + i, raw.begin() + i + n);
        i += n;
    }
    be32(z, (b << 16) | a);
    chunk("IDAT", z);
    chunk("IEND", {});
    FILE* f = fopen((path + ".tmp").c_str(), "wb");
    if (!f) return false;
    const bool ok = fwrite(out.data(), 1, out.size(), f) == out.size();
    fclose(f);
    return ok && rename((path + ".tmp").c_str(), path.c_str()) == 0;
}

class BarIcon {
public:
    static constexpr int kW = 96, kPad = 20;  // empty rows on top: it sits as low as SteamVR's own icons
    // Before CreateDashboardOverlay. pictures: kW x kW RGBA, one per state.
    void prepare(const std::string& app, const std::vector<std::vector<uint8_t>>& pictures) {
        files_.clear();
        for (size_t i = 0; i < pictures.size(); ++i) {
            std::vector<uint8_t> p(static_cast<size_t>(kW) * (kW + kPad) * 4, 0);
            std::copy(pictures[i].begin(), pictures[i].end(), p.begin() + static_cast<size_t>(kW) * kPad * 4);
            const std::string f = "/run/user/" + std::to_string(getuid()) + "/" + app + "-icon-" + std::to_string(i) + ".png";
            files_.push_back(write_png(f, p.data(), kW, kW + kPad) ? f : "");
        }
    }
    void want(int state) { wanted_ = state; }
    // Gives the wanted one when it may. true: it changed (ok(): SteamVR took it).
    bool update(vr::VROverlayHandle_t thumb, int64_t now) {
        if (thumb == vr::k_ulOverlayHandleInvalid || wanted_ < 0 || wanted_ == shown_ || (given_ns_ && now - given_ns_ < kApart)) return false;
        shown_ = wanted_, given_ns_ = now;
        ok_ = shown_ < static_cast<int>(files_.size()) && !files_[shown_].empty() &&
              vr::VROverlay()->SetOverlayFromFile(thumb, files_[shown_].c_str()) == vr::VROverlayError_None;
        return true;
    }
    bool ok() const { return ok_; }
    int shown() const { return shown_; }

private:
    static constexpr int64_t kApart = 1000000000LL;
    std::vector<std::string> files_;
    int wanted_ = -1, shown_ = -1;
    int64_t given_ns_ = 0;
    bool ok_ = false;
};

}  // namespace peek
