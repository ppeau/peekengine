// The room calibration in an app's panel: in place here, being put back in place, running, or to do; how much of the room
// was looked at, what it remembers, and what it was good for today (counted by HandJudge, not estimated).
#pragma once
#include <string>

#include "ui/ui_paint.h"

namespace peek {

struct RoomCard {
    enum class State { NotHere, Finding, Here, NoPicture, Calibrating };
    static constexpr int kH = 172;
    State state = State::NotHere;
    int parts = -1;              // of the 15 looked at; -1: calibrated before there were 15
    int things = 0;              // remembered: not hands
    int stopped = 0;             // false hands it stopped today
    std::string running;         // Calibrating: what to do now
    bool operator==(const RoomCard& o) const {
        return state == o.state && parts == o.parts && things == o.things && stopped == o.stopped && running == o.running;
    }
    bool operator!=(const RoomCard& o) const { return !(*this == o); }

    // Draws it at (x, y), w wide and kH high. false: no button; else where it is (bx, by, bw, bh).
    bool draw(Canvas& c, float x, float y, float w, float (&button)[4]) const {
        const UiFonts& f = UiFonts::get();
        const Rgba green{89, 191, 64, 255}, amber{229, 179, 59, 255}, violet{156, 123, 255, 255}, card{31, 35, 41, 255},
            muted{139, 146, 154, 255}, white{255, 255, 255, 255}, text{222, 226, 232, 255};
        std::string title = "Room calibrated", l1, l2, right, label = "Again";
        Rgba dot = green, fill{26, 159, 255, 255}, l2_col = green;
        const float h = kH;
        if (state == State::NotHere) {
            title = "Room not calibrated here", l1 = "Calibrate for fewer false hands", label = "Calibrate", dot = amber;
            paint::rrect(c, x, y, w, h, 20, amber);
            paint::rrect(c, x + 4, y + 4, w - 8, h - 8, 16, card);
        } else {
            paint::rrect(c, x, y, w, h, 20, card);
        }
        if (state == State::Here) {
            l1 = things == 0 ? "Nothing here looks like a hand" : std::to_string(things) + (things > 1 ? " things remembered that are not hands" : " thing remembered that is not a hand");
            if (parts >= 0) right = std::to_string(parts) + " of 15 parts";
            else dot = amber, l1 = "Made before the 15 parts: calibrate again";
            l2 = "False hands stopped today: " + std::to_string(stopped);
            if (!stopped) l2_col = muted;
        }
        if (state == State::Finding) title = "Finding your room", l1 = "Your calibration comes back in a few seconds", label = "", dot = violet;
        if (state == State::NoPicture) title = "Finding your room", l1 = "No camera picture: restart SteamVR if this stays", label = "", dot = amber;
        if (state == State::Calibrating) title = "Calibrating your room", l1 = running, label = "Abandon", fill = Rgba{42, 48, 56, 255}, dot = violet;
        const float up = l2.empty() ? 18 : 0;
        paint::circle(c, x + 34, y + 39 + up, 10, dot);
        const float bw = 190, bh = 76, bx = x + w - bw - 22, by = y + (h - bh) / 2;
        f.bold.draw(c, x + 60, y + 50 + up, title, 31, white);
        if (!right.empty()) f.regular.draw(c, bx - 34 - f.regular.width(right, 26), y + 49 + up, right, 26, muted);
        f.regular.draw(c, x + 60, y + 97 + up, l1, 26, l2.empty() ? muted : text);
        f.bold.draw(c, x + 60, y + 143, l2, 26, l2_col);
        if (label.empty()) return false;
        paint::rrect(c, bx, by, bw, bh, bh / 2, fill);
        f.bold.draw(c, bx + (bw - f.bold.width(label, 30)) / 2, by + bh / 2 + f.bold.cap_height(30) / 2, label, 30, white);
        button[0] = bx, button[1] = by, button[2] = bw, button[3] = bh;
        return true;
    }
};

}  // namespace peek
