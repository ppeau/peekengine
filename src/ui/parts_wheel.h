// The room as a wheel: what the room calibration (calib/calib_card.h) has looked at.
#pragma once
#include <algorithm>
#include <cmath>
#include <string>

#include "room/room_finder.h"
#include "ui/ui_paint.h"

namespace peek {

// The 15 parts of the room as a wheel: five directions, and three rings: outside up, in the middle straight ahead, inside
// down. Green: looked at, orange: something there looks like a hand, grey: not looked at. The white dot: where the head
// looks. `middle` under it. Centre of the arc's base at (cx, ay); size 1: 384 pixels wide.
inline void draw_parts(Canvas& c, const RoomSides& parts, float look, float pitch, bool dot, const std::string& middle, float cx, float ay, float size) {
    const float pi = 3.14159265f, step = pi / RoomSides::kSides, ring = 46.5f * size, thick = 40.5f * size, out = 192 * size;
    const Rgba white{255, 255, 255, 255};
    for (int y = int(ay - out) - 2; y <= int(ay) + 1; ++y)
        for (int x = int(cx - out) - 2; x <= int(cx + out) + 2; ++x) {
            const float dx = x + 0.5f - cx, dy = ay - (y + 0.5f), q = std::hypot(dx, dy);
            if (dy < 0 || q > out + 1) continue;
            const int row = std::clamp(static_cast<int>((out - q) / ring), 0, RoomSides::kRows - 1);
            const float mid = out - row * ring - thick / 2;
            const float turn = pi - std::atan2(dy, dx);  // 0 the left end .. pi the right end
            const int i = std::clamp(static_cast<int>(turn / step), 0, RoomSides::kSides - 1);
            const float gap = q * std::min(turn - i * step, (i + 1) * step - turn);  // pixels from the part's end
            const float cover = std::clamp(thick / 2 + 0.5f - std::fabs(q - mid), 0.0f, 1.0f) * std::clamp(gap - 3.5f * size + 0.5f, 0.0f, 1.0f);
            if (cover <= 0) continue;
            const auto s = parts.state[row * RoomSides::kSides + i];
            paint::blend(c, x, y, s == RoomSides::Learned ? Rgba{89, 191, 64, 255} : s == RoomSides::Thing ? Rgba{229, 179, 59, 255}
                                  : s == RoomSides::Bare  ? Rgba{128, 134, 146, 255} : Rgba{52, 56, 66, 255}, cover);
        }
    if (dot) {  // where you look: in the ring and the direction it counts for
        const int row = RoomSides::row(pitch);
        const float up = float(RoomSides::kUp), down = float(RoomSides::kDown);
        const float in = row == 1 ? (up - pitch) / (up - down) : row == 0 ? 1 - std::min((pitch - up) / (up - down), 1.0f) : std::min((down - pitch) / (up - down), 1.0f);
        const float r = out - row * ring - thick * (0.3f + 0.4f * in), a = (std::clamp(look, -0.96f, 0.96f) + 1) / 2 * pi;
        const float x = cx - std::cos(a) * r, y = ay - std::sin(a) * r;
        paint::circle(c, x, y, 16.5f * size, Rgba{22, 25, 31, 255});
        paint::circle(c, x, y, 13 * size, white);
    }
    const UiFonts& f = UiFonts::get();
    const float s = 40 * size;
    f.bold.draw(c, cx - f.bold.width(middle, s) / 2, ay - 18 * size + f.bold.cap_height(s) / 2, middle, s, white);
}

}  // namespace peek
