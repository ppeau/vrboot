// vrboot (Frame): the panel in the SteamVR dashboard, drawn in software and clicked with the laser pointer.
#pragma once
#include <cmath>
#include <string>
#include <vector>

#include "ui/ui_paint.h"

namespace vrboot {

using peek::Canvas;
using peek::Rgba;

enum class Action { None, Digit, Del, Pair, Start, Restart, Stop, Forget };

struct Hit {
    float x, y, w, h;
    Action a;
    int digit = 0;
};

// What the panel shows (filled by main from the worker's state).
struct View {
    bool paired = false;
    std::string pc_name;
    std::string state;      // running, stopped, starting, stopping, unreachable, checking
    std::string found;      // unpaired: "ready" (a PC shows a code), "waiting" (PCs, none pairing), "none", "searching"
    std::string ready_name;
    std::string code;       // digits typed so far
    std::string message;    // last result, shown under the buttons
    bool message_bad = false;
    Action armed = Action::None;  // waiting for the second tap
    int armed_left = 0;           // seconds
    bool busy = false;            // a request is on its way
};

class Panel {
public:
    static constexpr int kW = 900, kH = 1100;

    const Canvas& draw(const View& v) {
        hits_.clear();
        c_.fill(0, 0, kW, kH, kBg);
        const auto& f = peek::UiFonts::get();
        f.bold.draw(c_, 40, 96, "VRBOOT", 56, kWhite);
        f.regular.draw(c_, 40, 146, "SteamVR on your PC", 30, kMuted);
        if (v.paired) draw_paired(v);
        else draw_pairing(v);
        return c_;
    }

    const Hit* hit(int x, int y) const {
        for (const Hit& h : hits_)
            if (x >= h.x && x < h.x + h.w && y >= h.y && y < h.y + h.h) return &h;
        return nullptr;
    }

    // The 96x96 icon shown on the dashboard's tab.
    static std::vector<uint8_t> icon(int n) {
        Canvas c(n, n);
        c.fill(0, 0, n, n, Rgba{0, 0, 0, 0});
        const float s = n / 100.0f;
        peek::paint::rrect(c, 4 * s, 4 * s, 92 * s, 92 * s, 22 * s, kAccent);
        // power symbol: a ring open at the top and a bar
        const float cx = 50 * s, cy = 54 * s;
        for (int i = 0; i <= 60; ++i) {
            const float a = (-55 + i * (290.0f / 60)) * 3.14159265f / 180;
            peek::paint::circle(c, cx + 26 * s * std::sin(a), cy - 26 * s * std::cos(a), 4.5f * s, kWhite);
        }
        peek::paint::capsule(c, cx, 20 * s, cx, 50 * s, 4.5f * s, kWhite);
        return std::vector<uint8_t>(c.data(), c.data() + static_cast<size_t>(n) * n * 4);
    }

private:
    static constexpr Rgba kBg{22, 24, 28, 255}, kCard{36, 39, 46, 255}, kKey{48, 52, 61, 255}, kWhite{240, 242, 245, 255},
        kMuted{150, 156, 166, 255}, kAccent{26, 159, 255, 255}, kGreen{52, 199, 89, 255}, kAmber{255, 170, 0, 255},
        kRed{255, 95, 87, 255}, kDim{90, 95, 105, 255};

    void center(const peek::UiFont& font, float cx, float base, const std::string& t, float px, Rgba col) {
        font.draw(c_, cx - font.width(t, px) / 2, base, t, px, col);
    }

    void button(float x, float y, float w, float h, const std::string& label, Rgba fill, Rgba text, Action a, bool on) {
        peek::paint::rrect(c_, x, y, w, h, h / 2, on ? fill : kCard);
        const auto& f = peek::UiFonts::get();
        center(f.bold, x + w / 2, y + h / 2 + f.bold.cap_height(40) / 2, label, 40, on ? text : kDim);
        if (on) hits_.push_back({x, y, w, h, a});
    }

    std::string armed_label(const View& v, Action a, const std::string& normal, const std::string& verb) const {
        return v.armed == a ? "Tap again to " + verb + " (" + std::to_string(v.armed_left) + ")" : normal;
    }

    void draw_paired(const View& v) {
        const auto& f = peek::UiFonts::get();
        peek::paint::rrect(c_, 40, 190, kW - 80, 200, 28, kCard);
        Rgba dot = kDim;
        std::string title = "Checking…";
        if (v.state == "running") dot = kGreen, title = "SteamVR is running";
        else if (v.state == "stopped") dot = kDim, title = "SteamVR is stopped";
        else if (v.state == "starting") dot = kAmber, title = "SteamVR is starting…";
        else if (v.state == "stopping") dot = kAmber, title = "SteamVR is stopping…";
        else if (v.state == "unreachable") dot = kRed, title = "PC not reachable";
        peek::paint::circle(c_, 100, 290, 26, dot);
        f.bold.draw(c_, 150, 290, title, 42, kWhite);
        f.regular.draw(c_, 150, 340, v.state == "unreachable" ? "Is vrboot running on " + v.pc_name + "?" : "on " + v.pc_name, 30,
                       kMuted);

        const bool idle = !v.busy && v.state != "starting" && v.state != "stopping";
        const float x = 40, w = kW - 80, h = 130;
        button(x, 440, w, h, "Start SteamVR", kGreen, Rgba{10, 30, 15, 255}, Action::Start, idle && v.state == "stopped");
        button(x, 600, w, h, armed_label(v, Action::Restart, "Restart SteamVR", "restart"),
               v.armed == Action::Restart ? kAmber : kAccent, Rgba{255, 255, 255, 255}, Action::Restart, idle && v.state == "running");
        button(x, 760, w, h, armed_label(v, Action::Stop, "Stop SteamVR", "stop"), v.armed == Action::Stop ? kAmber : kRed,
               Rgba{255, 255, 255, 255}, Action::Stop, idle && v.state == "running");

        if (!v.message.empty()) center(f.regular, kW / 2.0f, 950, v.message, 30, v.message_bad ? kRed : kMuted);
        const std::string forget = v.armed == Action::Forget ? "Tap again to forget " + v.pc_name : "Forget this PC";
        const float fw = f.regular.width(forget, 28) + 40;
        f.regular.draw(c_, kW / 2.0f - fw / 2 + 20, 1050, forget, 28, v.armed == Action::Forget ? kAmber : kMuted);
        hits_.push_back({kW / 2.0f - fw / 2, 1010, fw, 60, Action::Forget});
    }

    void draw_pairing(const View& v) {
        const auto& f = peek::UiFonts::get();
        peek::paint::rrect(c_, 40, 180, kW - 80, 210, 28, kCard);
        f.bold.draw(c_, 72, 240, "Pair with your PC", 38, kWhite);
        f.regular.draw(c_, 72, 296, "1. On the PC, click the vrboot icon next to the clock", 27, kMuted);
        f.regular.draw(c_, 72, 344, "2. Choose \"Pair a Steam Frame\", type the code here", 27, kMuted);

        Rgba dot = kDim;
        std::string line = "Looking for your PC…";
        if (v.found == "ready") dot = kGreen, line = v.ready_name + " shows a code";
        else if (v.found == "waiting") dot = kAmber, line = "PC found: waiting for it to show a code";
        else if (v.found == "none") dot = kRed, line = "No PC found: is vrboot running on it?";
        peek::paint::circle(c_, 62, 440, 12, dot);
        f.regular.draw(c_, 86, 451, line, 30, kWhite);

        const float bw = 110, gap = 26, x0 = (kW - (6 * bw + 5 * gap)) / 2;
        for (int i = 0; i < 6; ++i) {
            const float x = x0 + i * (bw + gap);
            peek::paint::rrect(c_, x, 480, bw, 110, 20, i == static_cast<int>(v.code.size()) ? kKey : kCard);
            if (i < static_cast<int>(v.code.size())) center(f.bold, x + bw / 2, 556, v.code.substr(i, 1), 60, kWhite);
        }
        if (!v.message.empty()) center(f.regular, kW / 2.0f, 632, v.message, 30, v.message_bad ? kRed : kMuted);

        const float kw = 240, kh = 94, kg = 20, kx = (kW - (3 * kw + 2 * kg)) / 2, ky = 652;
        const char* labels[12] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "Del", "0", "Pair"};
        for (int i = 0; i < 12; ++i) {
            const float x = kx + (i % 3) * (kw + kg), y = ky + (i / 3) * (kh + kg);
            const bool pair = i == 11, ok = !pair || (v.code.size() == 6 && v.found == "ready" && !v.busy);
            peek::paint::rrect(c_, x, y, kw, kh, 22, pair ? (ok ? kAccent : kCard) : kKey);
            center(i < 9 || i == 10 ? f.bold : f.regular, x + kw / 2, y + kh / 2 + 15, pair && v.busy ? "…" : labels[i], 40,
                   pair && !ok ? kDim : kWhite);
            if (!ok) continue;
            Hit h{x, y, kw, kh, i == 9 ? Action::Del : pair ? Action::Pair : Action::Digit};
            h.digit = i == 10 ? 0 : i + 1;
            hits_.push_back(h);
        }
    }

    Canvas c_{kW, kH};
    std::vector<Hit> hits_;
};

}  // namespace vrboot
