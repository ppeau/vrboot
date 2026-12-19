#include "net.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

extern "C" {
#include "monocypher-ed25519.h"
#include "monocypher.h"
}

namespace vrboot {
namespace {

constexpr int kPort = 47821;

std::string home() {
    const char* h = getenv("HOME");
    return h ? h : "/home/steamos";
}
std::string conf_dir() { return home() + "/.config/vrboot"; }

std::string to_hex(const unsigned char* b, size_t n) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; ++i) s += d[b[i] >> 4], s += d[b[i] & 15];
    return s;
}
bool from_hex(const std::string& s, std::vector<unsigned char>& out) {
    if (s.size() % 2) return false;
    out.clear();
    for (size_t i = 0; i < s.size(); i += 2) {
        auto v = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
        int a = v(s[i]), b = v(s[i + 1]);
        if (a < 0 || b < 0) return false;
        out.push_back(static_cast<unsigned char>(a * 16 + b));
    }
    return true;
}
void random_bytes(unsigned char* b, size_t n) {
    while (n) {
        ssize_t r = getrandom(b, n, 0);
        if (r > 0) b += r, n -= static_cast<size_t>(r);
    }
}

// HMAC-SHA512 over parts joined by one zero byte.
std::vector<unsigned char> mac(const unsigned char* key, size_t key_n, std::initializer_list<std::string> parts) {
    std::string msg;
    bool first = true;
    for (const std::string& p : parts) {
        if (!first) msg.push_back('\0');
        msg += p, first = false;
    }
    std::vector<unsigned char> out(64);
    crypto_sha512_hmac(out.data(), key, key_n, reinterpret_cast<const unsigned char*>(msg.data()), msg.size());
    return out;
}
std::string bytes(const unsigned char* b, size_t n) { return std::string(reinterpret_cast<const char*>(b), n); }

std::vector<std::string> fields(const std::string& line) {
    std::istringstream in(line);
    std::vector<std::string> f;
    for (std::string w; in >> w;) f.push_back(w);
    return f;
}

// One TCP exchange: lines in, lines out.
class Conn {
public:
    bool open(const std::string& ip, int timeout_ms) {
        fd_ = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (fd_ < 0) return false;
        sockaddr_in a{};
        a.sin_family = AF_INET, a.sin_port = htons(kPort);
        if (inet_pton(AF_INET, ip.c_str(), &a.sin_addr) != 1) return false;
        if (connect(fd_, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 && errno != EINPROGRESS) return false;
        pollfd p{fd_, POLLOUT, 0};
        if (poll(&p, 1, timeout_ms) != 1) return false;
        int e = 0;
        socklen_t l = sizeof e;
        getsockopt(fd_, SOL_SOCKET, SO_ERROR, &e, &l);
        return e == 0;
    }
    ~Conn() {
        if (fd_ >= 0) close(fd_);
    }
    bool send(const std::string& s) {
        std::string line = s + "\n";
        return ::send(fd_, line.data(), line.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(line.size());
    }
    std::vector<std::string> read(int timeout_ms) {
        auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        for (;;) {
            size_t nl = buf_.find('\n');
            if (nl != std::string::npos) {
                std::string line = buf_.substr(0, nl);
                buf_.erase(0, nl + 1);
                return fields(line);
            }
            int left = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count());
            if (left <= 0 || buf_.size() > 1024) return {};
            pollfd p{fd_, POLLIN, 0};
            if (poll(&p, 1, left) != 1) return {};
            char tmp[512];
            ssize_t n = recv(fd_, tmp, sizeof tmp, 0);
            if (n <= 0) return {};
            buf_.append(tmp, static_cast<size_t>(n));
        }
    }

private:
    int fd_ = -1;
    std::string buf_;
};

std::string frame_name() {
    char h[64] = {};
    gethostname(h, sizeof h - 1);
    std::string n = h[0] ? h : "Steam-Frame";
    for (char& c : n)
        if (c <= ' ' || c > '~') c = '-';
    return "Steam-Frame-" + n;
}

}  // namespace

Pairing load_pairing() {
    Pairing p;
    std::ifstream in(conf_dir() + "/pair");
    for (std::string line; std::getline(in, line);) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "frame_id") p.frame_id = v;
        else if (k == "pc_id") p.pc_id = v;
        else if (k == "pc_name") p.pc_name = v;
        else if (k == "pc_ip") p.pc_ip = v;
        else if (k == "key") from_hex(v, p.key);
    }
    if (p.frame_id.size() != 16) {
        unsigned char id[8];
        random_bytes(id, sizeof id);
        p.frame_id = to_hex(id, sizeof id);
        save_pairing(p);
    }
    return p;
}

void save_pairing(const Pairing& p) {
    mkdir((home() + "/.config").c_str(), 0700);
    mkdir(conf_dir().c_str(), 0700);
    const std::string path = conf_dir() + "/pair", tmp = path + ".tmp";
    int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return;
    std::string s = "frame_id=" + p.frame_id + "\npc_id=" + p.pc_id + "\npc_name=" + p.pc_name + "\npc_ip=" + p.pc_ip +
                    "\nkey=" + (p.key.empty() ? "" : to_hex(p.key.data(), p.key.size())) + "\n";
    bool ok = write(fd, s.data(), s.size()) == static_cast<ssize_t>(s.size());
    close(fd);
    if (ok) rename(tmp.c_str(), path.c_str());
}

std::vector<PcFound> discover(const std::string& also_ip, int ms) {
    std::vector<PcFound> out;
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return out;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
    const char msg[] = "vrboot discover 1\n";
    sockaddr_in a{};
    a.sin_family = AF_INET, a.sin_port = htons(kPort);
    a.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    sendto(fd, msg, sizeof msg - 1, 0, reinterpret_cast<sockaddr*>(&a), sizeof a);
    if (!also_ip.empty() && inet_pton(AF_INET, also_ip.c_str(), &a.sin_addr) == 1)
        sendto(fd, msg, sizeof msg - 1, 0, reinterpret_cast<sockaddr*>(&a), sizeof a);
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    for (;;) {
        int left = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count());
        if (left <= 0) break;
        pollfd p{fd, POLLIN, 0};
        if (poll(&p, 1, left) != 1) break;
        char buf[512];
        sockaddr_in from{};
        socklen_t fl = sizeof from;
        ssize_t n = recvfrom(fd, buf, sizeof buf - 1, 0, reinterpret_cast<sockaddr*>(&from), &fl);
        if (n <= 0) continue;
        buf[n] = 0;
        auto f = fields(buf);
        if (f.size() < 6 || f[0] != "vrboot" || f[1] != "pc" || f[2] != "1") continue;
        PcFound pc;
        pc.id = f[3], pc.pairing = f[4] == "1", pc.name = f[5];
        char ip[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
        pc.ip = ip;
        bool dup = false;
        for (const PcFound& o : out) dup |= o.id == pc.id;
        if (!dup) out.push_back(pc);
    }
    close(fd);
    return out;
}

std::string pair_with(Pairing& p, const PcFound& pc, const std::string& code) {
    unsigned char sk[32], pub[32], pcpub[32], shared[32];
    random_bytes(sk, sizeof sk);
    crypto_x25519_public_key(pub, sk);
    Conn c;
    if (!c.open(pc.ip, 2000)) return "Can't reach the PC";
    c.send("pair 1 " + p.frame_id + " " + to_hex(pub, 32) + " " + frame_name());
    auto r = c.read(5000);
    if (r.size() == 2 && r[0] == "err") return r[1] == "not_pairing" ? "The code has expired: show a new one on the PC" : "The PC refused";
    std::vector<unsigned char> v;
    if (r.size() != 2 || r[0] != "pub" || !from_hex(r[1], v) || v.size() != 32) return "No answer from the PC";
    memcpy(pcpub, v.data(), 32);
    crypto_x25519(shared, sk, pcpub);
    crypto_wipe(sk, sizeof sk);
    const std::string fp = bytes(pub, 32), pp = bytes(pcpub, 32);
    auto proof = mac(shared, 32, {"vrboot-pair-frame", code, fp, pp});
    c.send("proof " + to_hex(proof.data(), proof.size()));
    r = c.read(5000);
    std::string result;
    if (r.size() == 2 && r[0] == "err") {
        result = r[1] == "bad_code" ? "Wrong code" : "The PC refused";
    } else if (r.size() == 2 && r[0] == "ok" && from_hex(r[1], v) && v.size() == 64 &&
               crypto_verify64(v.data(), mac(shared, 32, {"vrboot-pair-pc", code, fp, pp}).data()) == 0) {
        auto k = mac(shared, 32, {"vrboot-key", code, fp, pp});
        p.key.assign(k.begin(), k.begin() + 32);
        p.pc_id = pc.id, p.pc_name = pc.name, p.pc_ip = pc.ip;
        save_pairing(p);
    } else {
        result = "Pairing failed";
    }
    crypto_wipe(shared, sizeof shared);
    return result;
}

std::string command(Pairing& p, const std::string& action, std::string& err) {
    auto attempt = [&](const std::string& ip) -> std::string {
        Conn c;
        if (ip.empty() || !c.open(ip, 1500)) {
            err = "unreachable";
            return "";
        }
        c.send("hello 1 " + p.frame_id);
        auto r = c.read(4000);
        std::vector<unsigned char> nonce;
        if (r.size() == 2 && r[0] == "err") {
            err = r[1];
            return "";
        }
        if (r.size() != 2 || r[0] != "nonce" || !from_hex(r[1], nonce)) {
            err = "unreachable";
            return "";
        }
        auto m = mac(p.key.data(), p.key.size(), {"vrboot-cmd", bytes(nonce.data(), nonce.size()), action});
        c.send("do " + action + " " + to_hex(m.data(), m.size()));
        r = c.read(4000);
        if (r.size() == 2 && r[0] == "ok") return r[1];
        err = r.size() == 2 ? r[1] : "unreachable";
        return "";
    };
    std::string s = attempt(p.pc_ip);
    if (s.empty() && err == "unreachable") {  // the PC's address may have changed: look for it again
        for (const PcFound& pc : discover(p.pc_ip, 700))
            if (pc.id == p.pc_id) {
                if (pc.ip != p.pc_ip || pc.name != p.pc_name) p.pc_ip = pc.ip, p.pc_name = pc.name, save_pairing(p);
                s = attempt(pc.ip);
            }
    }
    if (!s.empty()) err.clear();
    return s;
}

}  // namespace vrboot
