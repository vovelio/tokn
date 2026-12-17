#undef NDEBUG
#include "storage.h"
#include <cassert>
#include <vector>

using namespace tokn;
struct Memory {
    std::vector<uint8_t> bytes;
    size_t getBytesLength(const char *) { return bytes.size(); }
    size_t getBytes(const char *, void *dst, size_t n) {
        memcpy(dst, bytes.data(), n);
        return n;
    }
    size_t putBytes(const char *, const void *src, size_t n) {
        auto p = static_cast<const uint8_t *>(src);
        bytes.assign(p, p + n);
        return n;
    }
};

int main() {
    Memory store;
    Config c{};
    assert(!readConfig(store, c));
    c.version = 1;
    strcpy(c.ssid, "synthetic");
    c.paired[Desktop] = 1;
    assert(!writeConfig(store, c));
    c.keys[Desktop].bytes[0] = 1;
    c.keys[Laptop].bytes[0] = 2;
    assert(writeConfig(store, c));
    Config copy{};
    assert(readConfig(store, copy) && copy.keys[Desktop].bytes[0] == 1);
    assert(!copy.keys[Laptop].bytes[0]);
    c.paired[Laptop] = 1;
    c.hasReceived = 1;
    assert(writeConfig(store, c) && readConfig(store, copy));
    assert(!memcmp(&c, &copy, sizeof c));
    c.keys[Laptop] = c.keys[Desktop];
    assert(!writeConfig(store, c));
    store.bytes[0] = 99;
    assert(!readConfig(store, copy));
    store.bytes.pop_back();
    assert(!readConfig(store, copy));
}
