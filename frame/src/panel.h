// vrboot (Frame): the panel in the SteamVR dashboard, drawn in software and clicked with the laser pointer.
#pragma once
#include <cmath>
#include <string>
#include <vector>

#include "ui/ui_paint.h"

namespace vrboot {

using peek::Canvas;
using peek::Rgba;

enum class Action { None, Digit, Del, Pair, Start, Restart, Stop, Forget, Autostart };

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
    bool autostart = false;       // "Start with SteamVR" is on
};

class Panel {
public:
    static constexpr int kW = 900, kH = 1200;

    const Canvas& draw(const View& v) {
        hits_.clear();
        c_.fill(0, 0, kW, kH, kBg);
        const auto& f = peek::UiFonts::get();
        header(v);
        if (v.paired) draw_paired(v);
        else draw_pairing(v);
        // "Start with SteamVR": off unless the user turns it on
        const float ay = 1100, ah = 84;
        peek::paint::rrect(c_, 40, ay, kW - 80, ah, 20, kCard);
        f.bold.draw(c_, 72, ay + ah / 2 + f.bold.cap_height(30) / 2, "Start with SteamVR", 30, kWhite);
        const float tw = 104, th = 58, tx = kW - 40 - 28 - tw, ty = ay + (ah - th) / 2;
        peek::paint::rrect(c_, tx, ty, tw, th, th / 2, v.autostart ? kAccent : kKey);
        peek::paint::circle(c_, v.autostart ? tx + tw - th / 2 : tx + th / 2, ty + th / 2, th / 2 - 5, kWhite);
        hits_.push_back({40, ay, kW - 80.0f, ah, Action::Autostart});
        return c_;
    }

    const Hit* hit(int x, int y) const {
        for (const Hit& h : hits_)
            if (x >= h.x && x < h.x + h.w && y >= h.y && y < h.y + h.h) return &h;
        return nullptr;
    }

    // Status colour of the icon: SteamVR on the PC running, starting or stopping, stopped, or not known.
    enum class Dot { None, Green, Amber, Red, Grey };
    static Dot dot_for(const View& v) {
        if (!v.paired) return Dot::Grey;
        if (v.state == "running") return Dot::Green;
        if (v.state == "starting" || v.state == "stopping") return Dot::Amber;
        if (v.state == "stopped") return Dot::Red;
        return Dot::Grey;  // checking, unreachable
    }

    // Power symbol: a ring of radius r open at the top, and a bar; t is the half thickness.
    static void power(Canvas& c, float cx, float cy, float r, float t, Rgba col) {
        for (int i = 0; i <= 60; ++i) {
            const float a = (35 + i * (290.0f / 60)) * 3.14159265f / 180;
            peek::paint::circle(c, cx + r * std::sin(a), cy - r * std::cos(a), t, col);
        }
        peek::paint::capsule(c, cx, cy - r * 1.35f, cx, cy - r * 0.15f, t, col);
    }
    // Make c transparent wherever m is drawn.
    static void cut(Canvas& c, const Canvas& m) {
        uint8_t* p = c.pixels();
        const uint8_t* q = m.data();
        for (size_t i = 0, e = static_cast<size_t>(c.width()) * c.height(); i < e; ++i)
            p[i * 4 + 3] = static_cast<uint8_t>(p[i * 4 + 3] * (255 - q[i * 4 + 3]) / 255);
    }

    // The 96x96 icon in the dashboard's bottom bar, drawn like SteamVR's own (measured on the headset): a grey
    // glyph, no background, and a status square in the lower right corner; no square when the PC isn't found.
    static std::vector<uint8_t> icon(int n, Dot dot = Dot::None) {
        Canvas c(n, n);
        c.fill(0, 0, n, n, Rgba{0, 0, 0, 0});
        const float s = n / 100.0f;
        const bool badge = dot == Dot::Green || dot == Dot::Amber || dot == Dot::Red;
        // Layout measured on SteamVR's own bar icons: the glyph fills a box, the square is half the box and centred
        // on its lower right corner, with a thin transparent gap; glyph box + square are centred in the picture.
        power(c, 38.5f * s, 45.1f * s, 27.2f * s, 4.5f * s, kIconGlyph);  // glyph box 0..77, 5 lower like SteamVR's
        if (badge) {  // a transparent gap around the square, a small glyph cut out of it
            const Rgba b = dot == Dot::Green ? kSteamGreen : dot == Dot::Amber ? kIconOrange : kRed;
            Canvas gap(n, n), mark(n, n);
            peek::paint::rrect(gap, 51 * s, 51 * s, 52 * s, 52 * s, 10 * s, kWhite);
            cut(c, gap);
            peek::paint::rrect(c, 54 * s, 54 * s, 46 * s, 46 * s, 7 * s, b);  // SteamVR's square size on screen
            power(mark, 77 * s, 78.8f * s, 10.3f * s, 2.5f * s, kWhite);
            cut(c, mark);
        }
        return std::vector<uint8_t>(c.data(), c.data() + static_cast<size_t>(n) * n * 4);
    }

private:
    static constexpr Rgba kBg{14, 20, 27, 255}, kCard{31, 35, 41, 255}, kKey{42, 48, 56, 255}, kWhite{255, 255, 255, 255},
        kText{220, 222, 223, 255}, kMuted{139, 146, 154, 255}, kAccent{26, 159, 255, 255}, kGreen{52, 199, 89, 255}, kAmber{255, 170, 0, 255},
        kRed{255, 95, 87, 255}, kDim{90, 95, 105, 255}, kIconOrange{255, 149, 0, 255}, kIconGrey{142, 142, 147, 255},
        kSteamGreen{89, 191, 64, 255}, kIconGlyph{140, 146, 153, 255};  // Steam's green; SteamVR's glyph grey

    float chip(float x, float y, const std::string& label, Rgba dot, Rgba text) {
        const auto& f = peek::UiFonts::get();
        const float h = 56, w = 22 + 16 + 12 + f.regular.width(label, 27) + 24;
        peek::paint::rrect(c_, x, y, w, h, h / 2, kCard);
        peek::paint::circle(c_, x + 30, y + h / 2, 8, dot);
        f.regular.draw(c_, x + 50, y + h / 2 + f.regular.cap_height(27) / 2, label, 27, text);
        return x + w + 14;
    }
    void header(const View& v) {
        const auto& f = peek::UiFonts::get();
        const float m = 40, cy = 120;
        f.bold.draw(c_, m, 92, "VRBOOT", 52, kWhite);
        float x = m;
        if (!v.paired) {
            chip(x, cy, "Not paired", kDim, kMuted);
        } else {
            const bool up = v.state != "unreachable" && v.state != "checking" && !v.state.empty();
            x = chip(x, cy, v.pc_name, up ? kGreen : v.state == "unreachable" ? kRed : kDim, kText);
            const Rgba d = v.state == "running" ? kGreen : v.state == "starting" || v.state == "stopping" ? kAmber : kDim;
            chip(x, cy, v.state == "running" ? "SteamVR" : v.state == "stopped" ? "SteamVR off" : "SteamVR", d, kText);
        }
        const float tall = f.bold.cap_height(52), per = f.regular.cap_height(100) / 100;
        const float size = tall / (2.5f * per), cap = per * size, top = cy + (56 - tall) / 2;
        const std::string l1 = "for Steam Frame", l2 = "by NonameVR";
        f.regular.draw(c_, kW - m - f.regular.width(l1, size), top + cap, l1, size, kAccent);
        f.regular.draw(c_, kW - m - f.regular.width(l2, size), top + tall, l2, size, kMuted);
    }

    void center(const peek::UiFont& font, float cx, float base, const std::string& t, float px, Rgba col) {
        font.draw(c_, cx - font.width(t, px) / 2, base, t, px, col);
    }

    void button(float x, float y, float w, float h, const std::string& label, Rgba fill, Rgba text, Action a, bool on) {
        const bool armed = fill.r == kAmber.r && fill.g == kAmber.g;
        peek::paint::rrect(c_, x, y, w, h, 20, armed ? kAmber : on ? kKey : kCard);
        const auto& f = peek::UiFonts::get();
        (void)text;
        center(f.bold, x + w / 2, y + h / 2 + f.bold.cap_height(36) / 2, label, 36, armed ? Rgba{20, 20, 20, 255} : on ? fill : kDim);
        if (on) hits_.push_back({x, y, w, h, a});
    }

    std::string armed_label(const View& v, Action a, const std::string& normal, const std::string& verb) const {
        return v.armed == a ? "Tap again to " + verb + " (" + std::to_string(v.armed_left) + ")" : normal;
    }

    void draw_paired(const View& v) {
        const auto& f = peek::UiFonts::get();
        peek::paint::rrect(c_, 40, 200, kW - 80, 200, 20, kCard);
        Rgba dot = kDim;
        std::string title = "Checking…";
        if (v.state == "running") dot = kGreen, title = "SteamVR is running";
        else if (v.state == "stopped") dot = kDim, title = "SteamVR is stopped";
        else if (v.state == "starting") dot = kAmber, title = "SteamVR is starting…";
        else if (v.state == "stopping") dot = kAmber, title = "SteamVR is stopping…";
        else if (v.state == "unreachable") dot = kRed, title = "PC not reachable";
        peek::paint::circle(c_, 100, 300, 26, dot);
        f.bold.draw(c_, 150, 300, title, 42, kWhite);
        f.regular.draw(c_, 150, 350, v.state == "unreachable" ? "Is vrboot running on " + v.pc_name + "?" : "on " + v.pc_name, 30,
                       kMuted);

        const bool idle = !v.busy && v.state != "starting" && v.state != "stopping";
        const float x = 40, w = kW - 80, h = 130;
        button(x, 440, w, 110, "Start SteamVR", kGreen, Rgba{10, 30, 15, 255}, Action::Start, idle && v.state == "stopped");
        button(x, 566, w, 110, armed_label(v, Action::Restart, "Restart SteamVR", "restart"),
               v.armed == Action::Restart ? kAmber : kAccent, Rgba{255, 255, 255, 255}, Action::Restart, idle && v.state == "running");
        button(x, 692, w, 110, armed_label(v, Action::Stop, "Stop SteamVR", "stop"), v.armed == Action::Stop ? kAmber : kRed,
               Rgba{255, 255, 255, 255}, Action::Stop, idle && v.state == "running");

        if (!v.message.empty()) center(f.regular, kW / 2.0f, 880, v.message, 30, v.message_bad ? kRed : kMuted);
        const std::string forget = v.armed == Action::Forget ? "Tap again to forget " + v.pc_name : "Forget this PC";
        const float fw = f.regular.width(forget, 28) + 40;
        (void)fw;
        peek::paint::rrect(c_, 40, 960, kW - 80, 100, 20, v.armed == Action::Forget ? kAmber : kKey);
        center(f.bold, kW / 2.0f, 1010 + f.bold.cap_height(34) / 2, forget, 34, v.armed == Action::Forget ? Rgba{20, 20, 20, 255} : kMuted);
        hits_.push_back({40, 960, kW - 80.0f, 100, Action::Forget});
    }

    void draw_pairing(const View& v) {
        const auto& f = peek::UiFonts::get();
        peek::paint::rrect(c_, 40, 196, kW - 80, 200, 20, kCard);
        f.bold.draw(c_, 72, 252, "Pair with your PC", 38, kWhite);
        f.regular.draw(c_, 72, 306, "1. On the PC, click the vrboot icon next to the clock", 27, kMuted);
        f.regular.draw(c_, 72, 352, "2. Choose \"Pair a Steam Frame\", type the code here", 27, kMuted);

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
