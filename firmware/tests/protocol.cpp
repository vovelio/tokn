#undef NDEBUG
#include "receiver.h"
#include <openssl/hmac.h>
#include <cassert>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

using namespace tokn;
using std::string;

static string readFile(const char *path) {
    std::ifstream f(path);
    assert(f);
    return string(std::istreambuf_iterator<char>(f), {});
}

static string change(string body, const string &from, const string &to) {
    auto p = body.find(from);
    assert(p != string::npos);
    return body.replace(p, from.size(), to);
}

static string sign(const Key &key, const string &body) {
    unsigned char hash[32];
    assert(HMAC(EVP_sha256(), key.bytes, 32, (const unsigned char *)body.data(), body.size(), hash,
                nullptr));
    char hex[65];
    for (int i = 0; i < 32; ++i)
        snprintf(hex + 2 * i, 3, "%02x", hash[i]);
    return hex;
}

int main() {
    const auto desktop = readFile("desktop.json"), laptop = readFile("laptop.json");
    const char boot[] = "0123456789abcdef0123456789abcdef";
    Config cfg{};
    View v;
    Receiver unpaired(cfg, boot);
    unpaired.view(v, 0, 0);
    assert(v.demo && !v.waiting && v.sessions.count == 2 && v.quotas.items[0].visible);
    assert(unpaired.accept(desktop.data(), desktop.size(), nullptr, 0, 0) == 401);
    assert(!cfg.valid());
    cfg.version = 1;
    strcpy(cfg.ssid, "synthetic");
    cfg.paired[0] = cfg.paired[1] = 1;
    assert(!cfg.valid());
    for (int i = 0; i < 64; ++i)
        cfg.keys[i / 32].bytes[i % 32] = i;
    assert(cfg.valid());
    Receiver first(cfg, boot);
    first.view(v, 0, 0);
    assert(v.demo);
    assert(first.accept(desktop.data(), desktop.size(), nullptr, 0, 0) == 401);
    first.view(v, 1, 0);
    assert(v.demo);
    assert(first.accept(desktop.data(), desktop.size(), sign(cfg.keys[0], desktop).c_str(), 2, 0) ==
           204);
    first.view(v, 2, 0);
    assert(!v.demo && v.sessions.count == 1 && v.balances.items[0].kopecks == 85000);
    assert(v.sessions.items[0].timed && v.sessions.items[0].startMs == 2);
    auto timedPost = [&](const char *seq, const char *state, uint64_t stamp) {
        auto body = change(change(desktop, "\"seq\": 7", string("\"seq\": ") + seq),"running",state);
        assert(first.accept(body.data(),body.size(),sign(cfg.keys[0],body).c_str(),stamp,0)==204);
        first.view(v,stamp,0);
        return v.sessions.items[0];
    };
    assert(timedPost("8","permission",1000).startMs==2);
    assert(timedPost("9","running",2000).startMs==2);
    assert(timedPost("10","idle",3100).endMs==3100);
    assert(timedPost("11","idle",5100).endMs==3100);
    assert(timedPost("12","running",6100).startMs==6100);
    assert(timedPost("13","running",40000).startMs==40000);
    first.view(v, 70000, 0);
    assert(v.waiting && !v.demo);
    cfg.hasReceived = 1;
    Receiver r(cfg, boot);
    uint64_t ms = 4294967290ULL, now = 1800000001;
    const auto start = ms;
    auto post = [&](const string &body, Source src, int expected) {
        auto sig = sign(cfg.keys[src], body);
        assert(r.accept(body.data(), body.size(), sig.c_str(), ms, now) == expected);
    };
    // P1 and exact bytes from CHATS.md.
    r.view(v, ms, now);
    assert(v.waiting && !v.demo);
    post(laptop, Laptop, 204);
    assert(r.accept(desktop.data(), desktop.size(),
                    "ea77e79eb689e135e408d05e62d7a5358dbab18ed9d075bef890de7e65e5f338", ms,
                    now) == 204);
    r.view(v, ms, now);
    assert(!v.demo && !v.waiting && v.sessions.count == 2);
    assert(v.sessions.items[0].source == Desktop && v.sessions.items[1].source == Laptop);
    assert(!v.sessions.items[1].hasTokens && v.sessions.items[0].tokens == 1240);
    assert(v.quotas.count == 2 && v.quotas.items[0].remaining == 62 &&
           v.quotas.items[1].remaining == 79);
    assert(v.balances.count == 1 && v.balances.items[0].kopecks == 84720);

    // P2: failed updates cannot advance seq, change data or refresh age.
    const string next = change(desktop, "\"seq\": 7", "\"seq\": 8");
    ms += 1000;
    post(next, Laptop, 401);
    post(change(next, boot, string(32, 'a')), Desktop, 409);
    post(desktop, Desktop, 409);
    post(change(next, "desktop", "other"), Desktop, 401);
    post(string(4097, ' '), Desktop, 413);
    r.view(v, ms, now);
    assert(v.sources[0].seq == 7 && v.sources[0].ageMs == 1000);
    Receiver reboot(cfg, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    assert(reboot.accept(next.data(), next.size(), sign(cfg.keys[0], next).c_str(), ms, now) ==
           409);
    auto fresh = change(change(next, boot, string(32, 'a')), "\"seq\": 8", "\"seq\": 1");
    assert(reboot.accept(fresh.data(), fresh.size(), sign(cfg.keys[0], fresh).c_str(), ms, now) ==
           204);

    // P3: independent monotonic clock, including crossing 32-bit millis.
    ms = start + 20000;
    post(change(laptop, "\"seq\": 3", "\"seq\": 4"), Laptop, 204);
    ms = start + 29999;
    post(desktop, Desktop, 409);
    r.view(v, ms, now);
    assert(v.sessions.count == 2);
    r.view(v, ms + 1, now);
    assert(!v.sources[0].online && v.sessions.count == 1 && v.sessions.items[0].source == Laptop);
    ms = start + 51000;
    r.view(v, ms, now);
    assert(v.waiting && !v.demo && !v.sessions.count && !v.quotas.count && !v.balances.count);
    assert(v.sources[1].ageMs == 31000 && v.sources[0].lastUpdate == now);
    post(next, Desktop, 204);

    // P4: offline readings still participate. Test expiry, unknown time and ties.
    r.view(v, ms, now + 299);
    assert(!v.waiting && v.quotas.items[0].remaining == 62);
    assert(!v.quotas.items[0].stale && v.quotas.items[1].stale);
    r.view(v, ms, now + 300);
    assert(v.balances.items[0].stale);
    r.view(v, ms, 1800007200);
    assert(!v.quotas.items[0].visible && v.quotas.items[1].visible);
    r.view(v, ms, 0);
    assert(!v.utc && !v.quotas.items[1].visible && !v.quotas.items[1].resetIn);
    auto tie = change(change(next, "1799999940", "1800000000"), "\"seq\": 8", "\"seq\": 9");
    post(tie, Desktop, 204);
    r.view(v, ms, now);
    assert(v.quotas.items[0].source == Desktop && v.quotas.items[0].remaining == 65);
    post(change(laptop, "\"seq\": 3", "\"seq\": 5"), Laptop, 204);
    r.view(v, ms, now);
    assert(v.sessions.count == 2);
}
