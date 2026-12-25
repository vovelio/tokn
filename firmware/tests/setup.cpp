#undef NDEBUG
#include <cassert>
#include <cstring>
#include <string>
#include "../src/network.h"

static unsigned millis() { return 100; }
static void mbedtls_platform_zeroize(void *p, size_t n) { memset(p, 0, n); }
static bool paired = false;
bool tokn::configured() { return paired; }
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
    auto submit = [](string route, string body, string host = "192.168.4.1",
                     string origin = "http://192.168.4.1") {
        drop();
        string wire = (body.empty() ? "GET " : "POST ") + route + " HTTP/1.1\r\nHost: " + host +
                      (body.empty() ? "" : "\r\nOrigin: " + origin) +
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
    assert(submit("/", "").find("/wifi") != string::npos);
    assert(submit("/", "").find("<select") == string::npos);
    assert(submit("/wifi", "").find("/wifi.js") != string::npos);
    assert(submit("/wifi.js", "").find("application/javascript") != string::npos);
    assert(submit("/networks", "").find("Продолжаем поиск") != string::npos);
    assert(submit("/networks", "").find(token) == string::npos);
    scanning = true;
    assert(submit("/wifi", "").find("Ищем сети") != string::npos);
    assert(submit("/manual", "").find("Имя сети") != string::npos);
    scanning = false;
    remember("", -10);
    remember("bad\nname", -10);
    remember("Дом", -80);
    remember("A<&\">", -50);
    remember("Дом", -40);
    remember("Дом", -90);
    assert(count == 2 && networks[0].rssi == -40);
    string list = submit("/wifi", "");
    assert(list.find("<select required name=ssid>") != string::npos);
    assert(list.find("Дом") < list.find("A&lt;&amp;&quot;&gt;"));
    assert(list.find("A<&") == string::npos);
    assert(submit("/manual", "").find("<select") == string::npos);
    assert(list.find("Referrer-Policy: same-origin") != string::npos);
    assert(submit("/desktop", auth, "192.168.4.1", "null").find("403") != string::npos);
    beginScan(0xfffffff0u);
    assert(!scanDue(0) && !scanDue(14983) && scanDue(14984));
    scanning = true;
    assert(!scanDue(16000));
    assert(submit("/networks", "").find("Дом") != string::npos);
    scanning = false;
    scanFailed = true;
    assert(submit("/networks", "").find("Ошибка поиска") != string::npos);
    assert(submit("/networks", "").find("Дом") != string::npos);
    scanFailed = false;
    count = 0;
    for (size_t i = 0; i < maxNetworks + 1; ++i) {
        string ssid = string(31, '"') + char('A' + i);
        remember(ssid.c_str(), -90 + int(i));
    }
    assert(count == maxNetworks && networks[count - 1].rssi == -89);
    assert(submit("/wifi", "").find("</html>") != string::npos);
    paired = true;
    pending.hasReceived = 1;
    assert(submit("/", "").find("домашнюю сеть") != string::npos);
    assert(submit("/wifi", "").find("confirm") == string::npos);
    auto original = pending;
    for (int i = 0; i < 2; ++i) {
        string reply = submit(i ? "/laptop" : "/desktop", auth);
        assert(reply.substr(reply.find("\r\n\r\n") + 4) ==
               string((char *)pending.keys[i].bytes, 32));
    }
    assert(submit("/save", string(38, 'x')).find("403") != string::npos);
    assert(!saved);
    assert(submit("/save", auth + "&ssid=A&pass=short").find("400") != string::npos);
    assert(!saved);
    assert(submit("/save", auth + "&ssid=Test+AP&pass=sample%2Btest").find("200 OK") !=
           string::npos);
    assert(written.hasReceived && !memcmp(written.keys, original.keys, sizeof written.keys));
    assert(saved && !strcmp(written.ssid, "Test AP") && !strcmp(written.password, "sample+test"));
}
