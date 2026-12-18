#pragma once
#include "receiver.h"
#include <cstring>

namespace tokn {
// Store credentials together in one versioned NVS blob. The backend is an
// open Preferences namespace on ESP32 and a byte buffer in host tests.
static_assert(sizeof(Config) == 166, "Bump storage version when layout changes");

template <class Store> bool readConfig(Store &store, Config &out) {
    Config saved{};
    if (store.getBytesLength("config") != sizeof saved ||
        store.getBytes("config", &saved, sizeof saved) != sizeof saved || !saved.valid())
        return false;
    out = saved;
    return true;
}

template <class Store> bool writeConfig(Store &store, Config next) {
    if (!next.valid())
        return false;
    for (unsigned i = 0; i < 2; ++i)
        if (!next.paired[i])
            memset(&next.keys[i], 0, sizeof(Key));
    return store.putBytes("config", &next, sizeof next) == sizeof next;
}
} // namespace tokn
