#undef NDEBUG
#include <cassert>
#include <cstring>
#include <string>
#include "../src/network.h"

static unsigned millis() { return 100; }
static void mbedtls_platform_zeroize(void *p, size_t n) { memset(p, 0, n); }
static tokn::Config written{};
bool tokn::saveConfig(const Config &c) {
    written = c;
    return c.valid();
}
// Exercise the actual parser and response buffer, without starting a radio.
#include "../src/portal.cpp"

int main() {
    using namespace tokn;
    using std::string;
    pending.version = pending.paired[0] = pending.paired[1] = 1;
    for (int i = 0; i < 64; i++)
        pending.keys[i / 32].bytes[i % 32] = i;
    strcpy(token, "0123456789abcdef0123456789abcdef");
    auto submit = [](string route, string body, string host = "192.168.4.1") {
        drop();
        string wire = (body.empty() ? "GET " : "POST ") + route + " HTTP/1.1\r\nHost: " + host +
                      "\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: " +
                      std::to_string(body.size()) + "\r\n\r\n" + body;
        memcpy(request, wire.data(), wire.size());
        received = wire.size();
        handle();
        return string(response, queued);
    };
    assert(submit("/", "").find(token) != string::npos);
    assert(submit("/", "", "wrong.invalid").empty());
    string auth = string("token=") + token;
    for (int i = 0; i < 2; ++i) {
        string reply = submit(i ? "/laptop" : "/desktop", auth);
        assert(reply.substr(reply.find("\r\n\r\n") + 4) ==
               string((char *)pending.keys[i].bytes, 32));
    }
    assert(submit("/save", string(38, 'x')).find("403") != string::npos);
    assert(!saved);
    assert(submit("/save", auth + "&ssid=A&pass=short&confirm=yes").find("400") != string::npos);
    assert(!saved);
    assert(submit("/save", auth + "&ssid=Test+AP&pass=sample%2Btest&confirm=yes").find("200 OK") !=
           string::npos);
    assert(saved && !strcmp(written.ssid, "Test AP") && !strcmp(written.password, "sample+test"));
}
