#include "receiver.h"
#include <cstring>
#include <cstdio>
#ifdef ARDUINO
#include <mbedtls/md.h>
extern "C" {
#include <mbedtls/constant_time.h>
}
#else
#include <openssl/hmac.h>
#include <openssl/crypto.h>
#endif

namespace tokn {
bool Config::valid() const {
    const Key empty{};
    for (int i = 0; i < 2; ++i)
        if (paired[i] && !memcmp(&keys[i], &empty, sizeof empty))
            return false;
    return version == 1 && hasReceived <= 1 && ssid[0] && !ssid[32] && !password[64] &&
           paired[0] <= 1 && paired[1] <= 1 &&
           !(paired[0] && paired[1] && !memcmp(keys, keys + 1, sizeof(Key)));
}

bool decode(const char *, size_t, Snapshot &, Source &, char *);

static bool authentic(const Key &key, const char *body, size_t size, const char *sig) {
    if (!sig || strlen(sig) != 64)
        return false;
    const auto *bytes = reinterpret_cast<const unsigned char *>(body);
    uint8_t digest[32];
#ifdef ARDUINO
    if (mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key.bytes, 32, bytes, size,
                        digest))
        return false;
#else
    if (!HMAC(EVP_sha256(), key.bytes, 32, bytes, size, digest, nullptr))
        return false;
#endif
    const char hex[] = "0123456789abcdef";
    char expected[64];
    for (unsigned i = 0; i < 32; ++i) {
        expected[2 * i] = hex[digest[i] >> 4];
        expected[2 * i + 1] = hex[digest[i] & 15];
    }
#ifdef ARDUINO
    return mbedtls_ct_memcmp(expected, sig, 64) == 0;
#else
    return CRYPTO_memcmp(expected, sig, 64) == 0;
#endif
}

Receiver::Receiver(const Config &config, const char *boot) : config_(config) {
    snprintf(boot_, sizeof boot_, "%s", boot);
}

bool Session::active() const {
    return !strcmp(state, "running") || !strcmp(state, "permission");
}

int Receiver::accept(const char *body, size_t size, const char *sig, uint64_t ms, uint64_t utc) {
    if (size > maxBody)
        return 413;
    Source source = Unknown;
    char boot[33]{};
    memset(&pending_, 0, sizeof pending_);
    if (!decode(body, size, pending_, source, boot))
        return 400;
    if (source == Unknown || !config_.paired[source] ||
        !authentic(config_.keys[source], body, size, sig))
        return 401;
    auto &slot = slots_[source];
    if (strcmp(boot, boot_) || pending_.seq <= slot.seq)
        return 409;
    pending_.receivedMs = ms;
    pending_.updated = utc;
    for (auto &row : pending_.sessions) {
        row.timed = row.active();
        row.startMs = row.timed ? ms : 0;
        if (!slot.seq || ms - slot.receivedMs >= 30000)
            continue;
        for (const auto &prev : slot.sessions) {
            if (strcmp(prev.id, row.id) || strcmp(prev.tool, row.tool) || !prev.timed)
                continue;
            if (prev.active() || !row.active()) {
                row.timed = true;
                row.startMs = prev.startMs;
                row.endMs = row.active() ? 0 : prev.active() ? ms : prev.endMs;
            }
            break;
        }
    }
    slot = pending_;
    return 204;
}

static bool same(const Reading &a, const Reading &b) {
    return !strcmp(a.provider, b.provider) && !strcmp(a.account, b.account);
}
static bool same(const Quota &a, const Quota &b) {
    return same(static_cast<const Reading &>(a), b) && a.window == b.window;
}

template <class T, size_t N>
static void merge(Rows<T, N> &out, const T &row, Source source, uint64_t now) {
    T *winner = nullptr;
    for (auto &old : out) {
        if (!same(old, row))
            continue;
        if (old.observed >= row.observed)
            return; // desktop visited first
        winner = &old;
        break;
    }
    if (!winner)
        winner = &out.append();
    *winner = row;
    winner->source = source;
    winner->stale = now > row.observed && now - row.observed > 300;
}

static void demo(View &v) {
    v.demo = true;
    v.waiting = false;
    v.utc = 1800000001;
    v.sessions.append() = Session{"s1", "gpt", "codex", "running", 1240, true, Desktop};
    v.sessions.append() = Session{"s1", "qwen", "opencode", "permission", 0, false, Laptop};
    for (int i = 0; i < 2; ++i) {
        v.sources[i].online = true;
        auto &q = v.quotas.append();
        static_cast<Reading &>(q) = Reading{"codex", "main", i ? 1799999940ULL : 1800000000ULL,
                                            i ? Desktop : Laptop, false};
        q.window = i ? 604800 : 18000;
        q.reset = i ? 1800086400 : 1800007200;
        q.remaining = i ? 79 : 62;
    }
    auto &b = v.balances.append();
    static_cast<Reading &>(b) = Reading{"polza", "main", 1800000000, Laptop, false};
    b.kopecks = 84720;
}

void Receiver::view(View &v, uint64_t ms, uint64_t utc) const {
    memset(&v, 0, sizeof v);
    v.nowMs = ms;
    v.utc = utc;
    v.clockUtc = utc;
    v.waiting = true;
    for (int i = 0; i < 2; ++i) {
        const auto &s = slots_[i];
        if (!s.seq)
            continue;
        const uint64_t age = ms - s.receivedMs;
        v.sources[i] = {s.seq, age, s.updated, age < 30000};
        if (!v.sources[i].online)
            continue;
        v.waiting = false;
        for (auto &row : s.sessions) {
            auto &item = v.sessions.append();
            item = row;
            item.source = Source(i);
        }
    }
    if (!slots_[0].seq && !slots_[1].seq && !config_.hasReceived) {
        demo(v);
    } else {
        if (v.waiting)
            return;
        for (int i = 0; i < 2; ++i) {
            for (auto &q : slots_[i].quotas)
                merge(v.quotas, q, Source(i), utc);
            for (auto &b : slots_[i].balances)
                merge(v.balances, b, Source(i), utc);
        }
    }
    for (auto &q : v.quotas) {
        q.visible = v.utc && q.reset > v.utc;
        if (q.visible)
            q.resetIn = q.reset - v.utc;
        else
            q.remaining = 0;
    }
}
} // namespace tokn
