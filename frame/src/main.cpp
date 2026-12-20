// vrboot (Frame): a panel in the SteamVR dashboard to start, restart or stop SteamVR on the paired PC.
//   vrboot-panel                 the panel (SteamVR starts it with itself once registered)
//   vrboot-panel --register      tells SteamVR about the panel (needs SteamVR running)
//   vrboot-panel discover|status|start|restart|stop|pair <code>|forget    the same from a terminal
#include <algorithm>
#include <openvr.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

#include "net.h"
#include "panel.h"
#include "vr/vk_textures.h"

using namespace std::chrono;
using vrboot::Action;

namespace {

void log(const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    fprintf(stderr, "vrboot: ");
    vfprintf(stderr, fmt, a);
    fprintf(stderr, "\n");
    va_end(a);
}

std::string home() {
    const char* h = getenv("HOME");
    return h ? h : "/home/steamos";
}

constexpr const char* kAppKey = "vrboot.panel";

bool register_app() {
    const std::string dir = home() + "/.local/share/vrboot";
    const std::string manifest = dir + "/vrboot.vrmanifest";
    FILE* f = fopen(manifest.c_str(), "w");
    if (!f) return false;
    fprintf(f,
            "{\n  \"source\": \"builtin\",\n  \"applications\": [{\n    \"app_key\": \"%s\",\n"
            "    \"launch_type\": \"binary\",\n    \"binary_path_linux\": \"%s\",\n    \"binary_path_linux_arm\": \"%s\",\n"
            "    \"is_dashboard_overlay\": true,\n    \"show_overlay_in_quicklaunch\": true,\n    \"image_path\": \"%s\",\n"
            "    \"strings\": { \"en_us\": { \"name\": \"vrboot\", \"description\": \"Start or restart SteamVR on your PC\" } }\n"
            "  }]\n}\n",
            kAppKey, (dir + "/bin/vrboot-panel").c_str(), (dir + "/bin/vrboot-panel").c_str(),
            (dir + "/share/vrboot/vrboot.png").c_str());
    fclose(f);
    vr::EVRInitError err = vr::VRInitError_None;
    vr::VR_Init(&err, vr::VRApplication_Utility);
    if (err != vr::VRInitError_None) {
        log("SteamVR not reachable: %s", vr::VR_GetVRInitErrorAsEnglishDescription(err));
        return false;
    }
    vr::VRApplications()->RemoveApplicationManifest(manifest.c_str());
    vr::EVRApplicationError ae = vr::VRApplications()->AddApplicationManifest(manifest.c_str(), false);
    vr::VRApplications()->SetApplicationAutoLaunch(kAppKey, false);  // started by the vrboot user service instead
    log("registered %s: %s", kAppKey, vr::VRApplications()->GetApplicationsErrorNameFromEnum(ae));
    vr::VR_Shutdown();
    return ae == vr::VRApplicationError_None;
}

// Terminal commands: the same requests as the panel's buttons.
int cli(int argc, char** argv) {
    vrboot::Pairing p = vrboot::load_pairing();
    const std::string cmd = argv[1];
    if (cmd == "discover") {
        for (const auto& pc : vrboot::discover(p.pc_ip, 1000))
            printf("%s  %s  %s%s\n", pc.ip.c_str(), pc.name.c_str(), pc.id.c_str(), pc.pairing ? "  (showing a code)" : "");
        return 0;
    }
    if (cmd == "pair" && argc >= 3) {
        for (const auto& pc : vrboot::discover(p.pc_ip, 1000))
            if (pc.pairing) {
                std::string r = vrboot::pair_with(p, pc, argv[2]);
                printf("%s\n", r.empty() ? ("paired with " + pc.name).c_str() : r.c_str());
                return r.empty() ? 0 : 1;
            }
        printf("no PC is showing a code\n");
        return 1;
    }
    if (cmd == "forget") {
        p.key.clear(), p.pc_id.clear(), p.pc_name.clear(), p.pc_ip.clear();
        vrboot::save_pairing(p);
        return 0;
    }
    if (cmd == "status" || cmd == "start" || cmd == "restart" || cmd == "stop") {
        // One word on stdout for other apps: running, stopped, starting, stopping, not_paired or unreachable.
        if (!p.paired()) {
            printf("not_paired\n");
            return 3;
        }
        std::string err, s = vrboot::command(p, cmd, err);
        if (s.empty()) fprintf(stderr, "vrboot: %s\n", err.c_str());
        printf("%s\n", s.empty() ? (err == "not_paired" || err == "bad_mac" ? "not_paired" : "unreachable") : s.c_str());
        return s.empty() ? 1 : 0;
    }
    fprintf(stderr, "usage: vrboot-panel [--register | discover | status | start | restart | stop | pair <code> | forget]\n");
    return 2;
}

// The network side, on its own thread: the panel never waits for the PC.
class Worker {
public:
    std::atomic<bool> visible{false}, dirty{true};

    void start() { th_ = std::thread([this] { run(); }); }
    void stop() {
        {
            std::lock_guard<std::mutex> l(m_);
            stop_ = true;
        }
        cv_.notify_all();
        if (th_.joinable()) th_.join();
    }
    void request(const std::string& what) {  // "start", "restart", "stop", "forget", "pair:<code>", "poll"
        {
            std::lock_guard<std::mutex> l(m_);
            req_ = what;
            if (what != "poll" && what != "forget") v_.busy = true, v_.message.clear();
        }
        dirty = true;
        cv_.notify_all();
    }
    vrboot::View view() {
        std::lock_guard<std::mutex> l(m_);
        return v_;
    }
    void clear_message() {
        std::lock_guard<std::mutex> l(m_);
        v_.message.clear();
    }

private:
    void set(const std::function<void(vrboot::View&)>& f) {
        {
            std::lock_guard<std::mutex> l(m_);
            f(v_);
        }
        dirty = true;
    }

    void run() {
        vrboot::Pairing p = vrboot::load_pairing();
        set([&](vrboot::View& v) { v.paired = p.paired(), v.pc_name = p.pc_name, v.state = "checking", v.found = "searching"; });
        auto next = steady_clock::now(), bg_next = steady_clock::now();
        for (;;) {
            std::string req;
            {
                std::unique_lock<std::mutex> l(m_);
                cv_.wait_until(l, next, [&] { return stop_ || !req_.empty(); });
                if (stop_) return;
                req.swap(req_);
            }
            if (req.empty() && !visible) {  // panel closed: check only every 10 s, for the icon's colour
                if (steady_clock::now() < bg_next) {
                    next = steady_clock::now() + seconds(1);
                    continue;
                }
                bg_next = steady_clock::now() + seconds(10);
            }
            if (req.rfind("pair:", 0) == 0) {
                const std::string code = req.substr(5);
                std::string r = "No PC is showing a code";
                for (const auto& pc : vrboot::discover(p.pc_ip, 800))
                    if (pc.pairing) {
                        r = vrboot::pair_with(p, pc, code);
                        if (r.empty()) log("paired with %s", pc.name.c_str());
                        break;
                    }
                set([&](vrboot::View& v) {
                    v.busy = false, v.code.clear();
                    v.paired = p.paired(), v.pc_name = p.pc_name, v.state = "checking";
                    v.message = r.empty() ? "Paired with " + p.pc_name : r, v.message_bad = !r.empty();
                });
            } else if (req == "forget") {
                p.key.clear(), p.pc_id.clear(), p.pc_name.clear();
                vrboot::save_pairing(p);
                set([&](vrboot::View& v) { v.paired = false, v.found = "searching", v.message = "PC forgotten", v.message_bad = false; });
            } else if (p.paired()) {
                const std::string action = req == "start" || req == "restart" || req == "stop" ? req : "status";
                std::string err, s = vrboot::command(p, action, err);
                if (action != "status") log("%s: %s", action.c_str(), s.empty() ? err.c_str() : s.c_str());
                set([&](vrboot::View& v) {
                    if (action != "status") v.busy = false;
                    v.pc_name = p.pc_name;
                    v.state = s.empty() ? "unreachable" : s;
                    if (err == "not_paired" || err == "bad_mac") {
                        v.message = "The PC no longer knows this Frame: pair again", v.message_bad = true;
                    } else if (action != "status") {
                        v.message = s.empty() ? "The PC did not answer" : "";
                        v.message_bad = s.empty();
                    }
                });
                if (err == "not_paired" || err == "bad_mac") {
                    p.key.clear(), p.pc_id.clear();
                    vrboot::save_pairing(p);
                    set([&](vrboot::View& v) { v.paired = false, v.found = "searching"; });
                }
            } else {
                auto pcs = vrboot::discover(p.pc_ip, 800);
                std::string found = pcs.empty() ? "none" : "waiting", name;
                for (const auto& pc : pcs)
                    if (pc.pairing) found = "ready", name = pc.name;
                set([&](vrboot::View& v) { v.found = found, v.ready_name = name; });
            }
            vrboot::View now = view();
            const bool moving = now.state == "starting" || now.state == "stopping";
            next = steady_clock::now() + (moving ? seconds(1) : seconds(2));
        }
    }

    std::mutex m_;
    std::condition_variable cv_;
    std::thread th_;
    bool stop_ = false;
    std::string req_;
    vrboot::View v_;
};

std::atomic<bool> g_stop{false};

// The bar icon goes out taller than wide, with empty rows on top, so it sits as low as SteamVR's own icons.
constexpr int kIconW = 96, kIconPad = 20;
std::vector<uint8_t> pad_icon(const std::vector<uint8_t>& sq) {
    std::vector<uint8_t> out(static_cast<size_t>(kIconW) * (kIconW + kIconPad) * 4, 0);
    std::copy(sq.begin(), sq.end(), out.begin() + static_cast<size_t>(kIconW) * kIconPad * 4);
    return out;
}

// "Start with SteamVR" (off unless the user turns it on in the panel): the user service vrboot.service starts the
// panel once each time SteamVR starts. Closing the panel keeps it closed until SteamVR starts again. The marker file
// keeps the choice when vrboot is installed again.
std::string home_dir() {
    const char* h = getenv("HOME");
    return h ? h : "/home/steamos";
}
bool autostart_on() {
    return access((home_dir() + "/.config/vrboot/autostart").c_str(), F_OK) == 0 &&
           system("/usr/bin/systemctl --user -q is-enabled vrboot.service 2>/dev/null") == 0;
}
void set_autostart(bool on) {
    const std::string mark = home_dir() + "/.config/vrboot/autostart",
                      unit = home_dir() + "/.config/systemd/user/vrboot.service";
    if (!on) {
        unlink(mark.c_str());
        // "disable" only: stopping the service now would also stop this panel
        system("/usr/bin/systemctl --user disable vrboot.service >/dev/null 2>&1");
        log("Start with SteamVR: off");
        return;
    }
    system(("/usr/bin/mkdir -p '" + home_dir() + "/.config/vrboot' '" + home_dir() + "/.config/systemd/user'").c_str());
    if (FILE* m = fopen(mark.c_str(), "w")) fclose(m);
    if (FILE* f = fopen(unit.c_str(), "w")) {
        fprintf(f,
                "[Unit]\nDescription=Start vrboot with SteamVR (turned on in vrboot's panel)\n\n"
                "[Service]\nExecStart=/bin/sh -c 'last=; while :; do p=$$(pgrep -x vrcompositor | head -n1); "
                "if [ -n \"$$p\" ] && [ \"$$p\" != \"$$last\" ]; then last=$$p; sleep 8; "
                "systemctl --user -q is-active vrboot-panel.service || /usr/bin/systemd-run --user --unit=vrboot-panel "
                "--collect %%h/.local/share/vrboot/launch.sh; fi; sleep 3; done'\n"
                "Restart=always\nRestartSec=5\n\n[Install]\nWantedBy=default.target\n");
        fclose(f);
    }
    // "enable" only: the running service would not see this SteamVR start anyway, and this panel is already here
    const int r = system("/usr/bin/systemctl --user daemon-reload && /usr/bin/systemctl --user enable vrboot.service "
                         ">/dev/null 2>&1");
    log("Start with SteamVR: on%s", r == 0 ? "" : " (could not enable the service)");
}

// A PNG file of an RGBA picture (not compressed: the icon is small), for IVROverlay::SetOverlayFromFile.
bool write_png(const std::string& path, const uint8_t* rgba, int w, int h) {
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

}  // namespace

int main(int argc, char** argv) {
    setvbuf(stderr, nullptr, _IOLBF, 0);
    if (argc >= 2 && !strcmp(argv[1], "--register")) return register_app() ? 0 : 1;
    if (argc >= 2) return cli(argc, argv);
    signal(SIGTERM, [](int) { g_stop = true; });
    signal(SIGINT, [](int) { g_stop = true; });

    vr::EVRInitError err = vr::VRInitError_None;
    vr::VR_Init(&err, vr::VRApplication_Overlay);
    if (err != vr::VRInitError_None) {
        log("SteamVR not reachable: %s", vr::VR_GetVRInitErrorAsEnglishDescription(err));
        return 1;
    }
    vr::IVROverlay* ov = vr::VROverlay();
    std::string e;
    peek::VkTextures vk;
    if (!vk.init(e)) {
        log("no panel: %s", e.c_str());
        vr::VR_Shutdown();
        return 1;
    }
    // The bar icon goes to SteamVR as a PNG file (SetOverlayFromFile), one per state, not as a Vulkan texture.
    // Steam's bar on the Frame loads the icon as a web picture and loads it again only when SteamVR sends
    // VREvent_DashboardThumbChanged. Measured on SteamVR 2.19 (2026-12-20): SetOverlayTexture on the icon sends that
    // event for the first one or two textures of a run and never again, so the bar kept the first colour.
    // SetOverlayFromFile sends it every time.
    peek::VkTextures::Target panel_tex;
    bool thumb_drawn[5] = {};
    vk.own(panel_tex);
    vr::VROverlayHandle_t panel_ov = vr::k_ulOverlayHandleInvalid, thumb_ov = vr::k_ulOverlayHandleInvalid;
    if (ov->CreateDashboardOverlay("vrboot.panel", "vrboot", &panel_ov, &thumb_ov) != vr::VROverlayError_None) {
        log("can't add the dashboard panel (already running?)");
        vr::VR_Shutdown();
        return 1;
    }
    ov->SetOverlayWidthInMeters(panel_ov, 1.6f);
    ov->SetOverlayInputMethod(panel_ov, vr::VROverlayInputMethod_Mouse);
    vr::HmdVector2_t scale{static_cast<float>(vrboot::Panel::kW), static_cast<float>(vrboot::Panel::kH)};
    ov->SetOverlayMouseScale(panel_ov, &scale);
    // "Close" in the panel's menu in the dashboard's bar (like app windows): sends VREvent_OverlayClosed.
    ov->SetOverlayFlag(panel_ov, vr::VROverlayFlags_EnableControlBarClose, true);
    auto shown_dot = vrboot::Panel::Dot::Grey;  // until the PC answers
    auto show_icon = [&](vrboot::Panel::Dot dot) {
        const std::string file = "/run/user/" + std::to_string(getuid()) + "/vrboot-icon-" + std::to_string(static_cast<int>(dot)) + ".png";
        bool& drawn = thumb_drawn[static_cast<int>(dot)];
        if (!drawn) {  // the first time in this run: write the file
            auto icon = pad_icon(vrboot::Panel::icon(kIconW, dot));
            drawn = write_png(file, icon.data(), kIconW, kIconW + kIconPad);
        }
        return drawn && ov->SetOverlayFromFile(thumb_ov, file.c_str()) == vr::VROverlayError_None;
    };
    show_icon(shown_dot);
    log("started");

    vrboot::Panel panel;
    Worker worker;
    worker.start();
    std::string code;
    Action armed = Action::None;
    auto armed_until = steady_clock::now();
    int shown_left = -1;
    bool drawn = false, was_visible = false;
    bool autostart = autostart_on();

    while (!g_stop) {
        vr::VREvent_t ev;
        while (vr::VRSystem()->PollNextEvent(&ev, sizeof ev))
            if (ev.eventType == vr::VREvent_Quit) {
                vr::VRSystem()->AcknowledgeQuit_Exiting();
                g_stop = true;
            }
        while (ov->PollNextOverlayEvent(panel_ov, &ev, sizeof ev)) {
            if (ev.eventType == vr::VREvent_OverlayClosed) {  // "Close" in the bar
                log("closed from the dashboard's bar");
                g_stop = true;
                continue;
            }
            if (ev.eventType != vr::VREvent_MouseButtonDown) continue;
            const int x = static_cast<int>(ev.data.mouse.x), y = vrboot::Panel::kH - static_cast<int>(ev.data.mouse.y);
            const vrboot::Hit* h = panel.hit(x, y);
            if (!h) continue;
            const Action a = h->a;
            if (a == Action::Digit && code.size() < 6) code += static_cast<char>('0' + h->digit), worker.clear_message();
            else if (a == Action::Del && !code.empty()) code.pop_back();
            else if (a == Action::Pair) worker.request("pair:" + code), code.clear();
            else if (a == Action::Start) worker.request("start");
            else if (a == Action::Autostart) set_autostart(!autostart), autostart = autostart_on();
            else if (a == Action::Restart || a == Action::Stop || a == Action::Forget) {
                if (armed == a) {  // second tap within 5 s
                    worker.request(a == Action::Restart ? "restart" : a == Action::Stop ? "stop" : "forget");
                    armed = Action::None;
                } else {
                    armed = a, armed_until = steady_clock::now() + seconds(5);
                }
            }
            worker.dirty = true;
        }

        const bool visible = ov->IsDashboardVisible() && ov->IsActiveDashboardOverlay(panel_ov);
        if (visible && !was_visible) worker.request("poll");  // fresh state as soon as the panel opens
        was_visible = visible;
        worker.visible = visible;

        int left = 0;
        if (armed != Action::None) {
            left = static_cast<int>(duration_cast<milliseconds>(armed_until - steady_clock::now()).count() + 999) / 1000;
            if (left <= 0) armed = Action::None, left = 0;
        }
        if (left != shown_left) shown_left = left, worker.dirty = true;

        {  // the icon's colour follows SteamVR's state on the PC
            const auto dot = vrboot::Panel::dot_for(worker.view());
            if (dot != shown_dot) {
                const bool ok = show_icon(dot);
                log("icon: state %d%s", static_cast<int>(dot), ok ? "" : " (not shown)");
                shown_dot = dot;
            }
        }
        if ((worker.dirty && visible) || !drawn) {
            vrboot::View v = worker.view();
            if (!v.paired) v.code = code;
            v.armed = armed, v.armed_left = left;
            v.autostart = autostart;
            const peek::Canvas& c = panel.draw(v);
            vk.upload(panel_tex, c.data(), vrboot::Panel::kW, vrboot::Panel::kH, ov, panel_ov);
            worker.dirty = false, drawn = true;
        }
        std::this_thread::sleep_for(milliseconds(50));
    }

    worker.stop();
    ov->ClearOverlayTexture(panel_ov), ov->ClearOverlayTexture(thumb_ov);
    usleep(150000);
    ov->DestroyOverlay(panel_ov);
    vr::VR_Shutdown();
    vk.destroy();
    log("stopped");
    return 0;
}
