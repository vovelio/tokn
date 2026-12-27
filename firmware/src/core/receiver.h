#pragma once
#include <stddef.h>
#include <stdint.h>

namespace tokn {
constexpr size_t maxBody = 4096;
enum Source { Desktop, Laptop, Unknown };
struct Key {
    uint8_t bytes[32];
};
struct Config {
    uint8_t version;
    char ssid[33], password[65];
    uint8_t paired[2];
    Key keys[2];
    uint8_t hasReceived; // End first-use demo after a verified snapshot.
    bool valid() const;
};

struct Session {
    char id[49], model[49], tool[9], state[11];
    uint64_t tokens;
    bool hasTokens;
    Source source;
    // Local monotonic timing only. Not part of the v1 wire format.
    uint64_t startMs, endMs;
    bool timed;
    bool active() const;
};
struct Reading {
    char provider[49], account[49];
    uint64_t observed;
    Source source;
    bool stale; // meaningful only with a synchronized clock
};
struct Quota : Reading {
    uint64_t window, reset, resetIn;
    double remaining;
    bool visible;
};
struct Balance : Reading {
    int64_t kopecks;
};

template <class T, size_t N> struct Rows {
    T items[N];
    size_t count;
    T *begin() { return items; }
    T *end() { return items + count; }
    const T *begin() const { return items; }
    const T *end() const { return items + count; }
    T &append() { return items[count++]; }
    bool full() const { return count == N; }
};
struct Snapshot {
    uint64_t seq, receivedMs, updated;
    Rows<Session, 6> sessions;
    Rows<Quota, 8> quotas;
    Rows<Balance, 2> balances;
};
struct Status {
    uint64_t seq, ageMs, lastUpdate;
    bool online;
};
struct View {
    bool demo, waiting;
    uint64_t nowMs;
    uint64_t utc; // 0 until synchronized
    uint64_t clockUtc; // Real time, including in demo mode.
    Status sources[2];
    Rows<Session, 12> sessions;
    Rows<Quota, 16> quotas;
    Rows<Balance, 4> balances;
};

class Receiver {
  public:
    // Config must outlive the receiver. Reconfigure on reboot only.
    Receiver(const Config &config, const char *boot);
    const char *bootId() const { return boot_; }
    int accept(const char *body, size_t size, const char *signature, uint64_t ms, uint64_t utc);
    void view(View &out, uint64_t ms, uint64_t utc) const;

  private:
    const Config &config_;
    char boot_[33];
    Snapshot slots_[2]{}, pending_{};
};
} // namespace tokn
