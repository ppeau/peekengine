// The room calibration's card, in the middle of the view: a small title, a title, one
// line, how far it really is (the wheel of what was looked at, or a bar), and the controller's buttons that do something now.
#pragma once
#include <algorithm>
#include <cmath>
#include <string>

#include "ui/parts_wheel.h"

namespace peek {

struct CalibCard {
    static constexpr int kW = 1350, kH = 338;
    static constexpr float kWide = 0.55f;                       // meters, 1.1 m away: about 28 degrees of the view
    std::string top, title, line, right;                        // right: big, in the corner ("60%", "3")
    Rgba edge{156, 123, 255, 255};
    float share = -1;                                           // the bar, 0..1 (under 0: none)
    const RoomSides* parts = nullptr;                           // the wheel, on the left (draw_parts): the 15 parts of the room,
    float look = 0, pitch = 0;                                  // ... the dot where the head looks (-1..1, radians), and `right` in it
    std::string a;                                              // what A does ("Hold for Next", "Close"); empty: nothing
    float next = 0;                                             // ... held this much of what it takes, 0..1
    bool b = false;                                             // hold B to abandon...
    float hold = 0;                                             // ... held this much of what it takes, 0..1

    void draw(Canvas& c) const {
        const UiFonts& f = UiFonts::get();
        const Rgba white{255, 255, 255, 255}, muted{160, 167, 176, 255}, ink{22, 25, 31, 255}, grey{61, 68, 80, 255}, red{229, 83, 75, 255};
        c.fill(0, 0, kW, kH, Rgba{0, 0, 0, 0});
        paint::rrect(c, 0, 0, kW, kH, 42, edge);
        paint::rrect(c, 7, 7, kW - 14, kH - 14, 36, ink);
        const float left = 54, end = kW - 54;
        if (parts) draw_parts(c, *parts, look, pitch, true, right, 254, 256, 1);
        // everything in the middle of the card, or of what the wheel leaves
        const float from = parts ? 466 : left, mid = (from + end) / 2;
        const float rw = right.empty() || parts ? 0 : f.bold.width(right, 84);
        if (rw > 0) f.bold.draw(c, end - rw, 112, right, 84, edge);
        auto text = [&](const UiFont& font, const std::string& t, float y, float size, float room, Rgba col) {
            while (size > 24 && font.width(t, size) > room) size -= 1;
            font.draw(c, mid - font.width(t, size) / 2, y, t, size, col);
        };
        const float room = end - from - (rw > 0 ? 2 * rw + 40 : 0);
        text(f.regular, top, 60, 32, room, muted);
        text(f.bold, title, 124, 66, room, white);
        text(f.regular, line, 188, 41, end - from, Rgba{222, 226, 232, 255});
        const float by = 226, bh = 76, gap = 26;
        const float hold_w = 86 + f.bold.width("Hold to abandon", 38) + 40, a_w = a.empty() ? 0 : 86 + f.bold.width(a, 38) + 40;
        float bx = share >= 0 ? end - hold_w : mid - ((b ? hold_w : 0) + a_w + (b && a_w > 0 ? gap : 0)) / 2;
        auto button = [&](const char* key, const std::string& what, Rgba col, float w) {
            pill(c, bx, by, w, bh, w, col);
            const float done = key[0] == 'B' ? hold : next;
            if (done > 0) pill(c, bx, by, w, bh, w * std::min(done, 1.0f), key[0] == 'B' ? red : Rgba{89, 191, 64, 255});
            paint::circle(c, bx + 38, by + 38, 29, ink);
            f.bold.draw(c, bx + 38 - f.bold.width(key, 36) / 2, by + 38 + f.bold.cap_height(36) / 2, key, 36, white);
            f.bold.draw(c, bx + 86, by + 38 + f.bold.cap_height(38) / 2, what, 38, white);
            bx += w + gap;
        };
        if (share >= 0) {
            const float w = bx - 48 - left, r = 11, y = by + 38;
            paint::capsule(c, left + r, y, left + w - r, y, r, grey);
            if (share > 0) pill(c, left, y - r, w, 2 * r, w * std::min(share, 1.0f), edge);
        }
        if (!a.empty()) button("A", a, a == "Close" ? edge : Rgba{26, 159, 255, 255}, a_w);
        if (b) button("B", "Hold to abandon", grey, hold_w);
    }

private:
    // A pill w x h at (x, y), only its first `upto` pixels.
    static void pill(Canvas& c, float x, float y, float w, float h, float upto, Rgba col) {
        const float r = h / 2;
        for (int j = static_cast<int>(y) - 1; j <= static_cast<int>(y + h) + 1; ++j)
            for (int i = static_cast<int>(x) - 1; i <= static_cast<int>(x + w) + 1; ++i) {
                const float px = i + 0.5f, py = j + 0.5f, mx = std::clamp(px, x + r, x + w - r);
                const float cover = std::clamp(r + 0.5f - std::hypot(px - mx, py - (y + r)), 0.0f, 1.0f) * std::clamp(x + upto - px + 0.5f, 0.0f, 1.0f);
                if (cover > 0) paint::blend(c, i, j, col, cover);
            }
    }
};

}  // namespace peek
