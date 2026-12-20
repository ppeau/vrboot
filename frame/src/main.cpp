// vrboot (Frame): a panel in the SteamVR dashboard to start, restart or stop SteamVR on the paired PC.
//   vrboot-panel                 the panel (SteamVR starts it with itself once registered)
//   vrboot-panel --register      tells SteamVR about the panel (needs SteamVR running)
//   vrboot-panel discover|status|start|restart|stop|pair <code>|forget    the same from a terminal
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
            "    \"launch_type\": \"binary\",\n    \"binary_path_linux\": \"%s\",\n"
            "    \"is_dashboard_overlay\": true,\n    \"show_overlay_in_quicklaunch\": true,\n    \"image_path\": \"%s\",\n"
            "    \"strings\": { \"en_us\": { \"name\": \"vrboot\", \"description\": \"Start or restart SteamVR on your PC\" } }\n"
            "  }]\n}\n",
            kAppKey, (dir + "/bin/vrboot-panel").c_str(), (dir + "/share/vrboot/vrboot.png").c_str());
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
        auto next = steady_clock::now();
        for (;;) {
            std::string req;
            {
                std::unique_lock<std::mutex> l(m_);
                cv_.wait_until(l, next, [&] { return stop_ || !req_.empty(); });
                if (stop_) return;
                req.swap(req_);
            }
            if (req.empty() && !visible) {  // nothing to do while nobody looks at the panel
                next = steady_clock::now() + seconds(1);
                continue;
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
    peek::VkTextures::Target panel_tex, thumb_tex;
    vk.own(panel_tex), vk.own(thumb_tex);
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
    auto icon = vrboot::Panel::icon(96);
    vk.upload(thumb_tex, icon.data(), 96, 96, ov, thumb_ov);
    log("started");

    vrboot::Panel panel;
    Worker worker;
    worker.start();
    std::string code;
    Action armed = Action::None;
    auto armed_until = steady_clock::now();
    int shown_left = -1;
    bool drawn = false, was_visible = false;

    while (!g_stop) {
        vr::VREvent_t ev;
        while (vr::VRSystem()->PollNextEvent(&ev, sizeof ev))
            if (ev.eventType == vr::VREvent_Quit) {
                vr::VRSystem()->AcknowledgeQuit_Exiting();
                g_stop = true;
            }
        while (ov->PollNextOverlayEvent(panel_ov, &ev, sizeof ev)) {
            if (ev.eventType != vr::VREvent_MouseButtonDown) continue;
            const int x = static_cast<int>(ev.data.mouse.x), y = vrboot::Panel::kH - static_cast<int>(ev.data.mouse.y);
            const vrboot::Hit* h = panel.hit(x, y);
            if (!h) continue;
            const Action a = h->a;
            if (a == Action::Digit && code.size() < 6) code += static_cast<char>('0' + h->digit), worker.clear_message();
            else if (a == Action::Del && !code.empty()) code.pop_back();
            else if (a == Action::Pair) worker.request("pair:" + code), code.clear();
            else if (a == Action::Start) worker.request("start");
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

        if ((worker.dirty && visible) || !drawn) {
            vrboot::View v = worker.view();
            if (!v.paired) v.code = code;
            v.armed = armed, v.armed_left = left;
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
