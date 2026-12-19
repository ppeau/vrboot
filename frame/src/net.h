// vrboot (Frame): talking to the vrboot app on the PC (docs/PROTOCOL.md). Blocking calls, made from the worker thread.
#pragma once
#include <string>
#include <vector>

namespace vrboot {

struct PcFound {
    std::string id, name, ip;
    bool pairing = false;
};

// What this Frame remembers (~/.config/vrboot/pair, readable by this user only).
struct Pairing {
    std::string frame_id;            // made once
    std::string pc_id, pc_name, pc_ip;
    std::vector<unsigned char> key;  // 32 bytes once paired
    bool paired() const { return key.size() == 32 && !pc_id.empty(); }
};

Pairing load_pairing();
void save_pairing(const Pairing& p);

// PCs answering on the local network within `ms`.
std::vector<PcFound> discover(const std::string& also_ip, int ms);

// Pairs with `pc` using the code shown on it. Empty string on success, else a short reason for the user.
std::string pair_with(Pairing& p, const PcFound& pc, const std::string& code);

// Sends `action` (status/start/restart/stop). Returns the PC's state ("running"...), or "" with `err` set.
std::string command(Pairing& p, const std::string& action, std::string& err);

}  // namespace vrboot
