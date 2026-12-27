#include "network.h"
#include "core/http.h"
#include "core/storage.h"
#include <Preferences.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <esp_timer.h>
#include <esp_system.h>
#include <time.h>

namespace tokn {
namespace {
Config config{};
Http server;
Receiver *receiver;
bool serving = false, announced = false;
uint64_t retryWifi = 0, retryHttp = 0, retryMdns = 0;

bool loadConfig() {
    Preferences nvs;
    if (!nvs.begin("tokn", true))
        return false;
    bool ok = readConfig(nvs, config);
    nvs.end();
    return ok;
}

void service(uint64_t ms, uint64_t utc) {
    if (!WiFi.isConnected()) {
        if (serving)
            server.stop();
        if (announced)
            MDNS.end();
        serving = announced = false;
        if (ms >= retryWifi) {
            WiFi.reconnect();
            retryWifi = ms + 15000;
        }
        return;
    }
    if (!serving && ms >= retryHttp) {
        serving = server.start(80);
        retryHttp = ms + 2000;
    }
    if (!serving)
        return;
    if (!announced && ms >= retryMdns) {
        if (MDNS.begin("tokn")) {
            announced = MDNS.addService("tokn", "tcp", 80);
            if (!announced)
                MDNS.end();
        }
        retryMdns = ms + 5000;
    }
    server.poll(*receiver, ms, utc);
}
} // namespace

bool saveConfig(const Config &next) {
    Preferences nvs;
    if (!next.valid() || !nvs.begin("tokn", false))
        return false;
    bool ok = writeConfig(nvs, next);
    nvs.end();
    return ok;
}

bool clearConfig() {
    Preferences nvs;
    if (!nvs.begin("tokn", false))
        return false;
    bool ok = nvs.clear();
    nvs.end();
    return ok;
}

bool configured() { return config.version == 1; }
void startNetwork() {
    char boot[33]{};
    if (loadConfig()) {
        WiFi.persistent(false);
        WiFi.setAutoReconnect(true);
        if (WiFi.mode(WIFI_STA)) {
            // Generate once with the radio running. Reconnects retain boot and seq.
            uint8_t bytes[16];
            esp_fill_random(bytes, sizeof bytes);
            for (int i = 0; i < 16; ++i)
                snprintf(boot + 2 * i, 3, "%02x", bytes[i]);
            WiFi.begin(config.ssid, config.password);
            retryWifi = esp_timer_get_time() / 1000 + 15000;
            configTime(0, 0, "pool.ntp.org", "time.google.com", "time.cloudflare.com");
        }
    }
    static Receiver state(config, boot);
    receiver = &state;
}

void copyPairing(Config &out) {
    // The setup portal only needs existing pairing data, never the home password.
    out = {};
    out.version = config.version;
    out.hasReceived = config.hasReceived;
    for (unsigned i = 0; i < 2; ++i) {
        out.keys[i] = config.keys[i];
        out.paired[i] = config.paired[i];
    }
}

void downloadKey(bool enable) {
    if (enable && serving && WiFi.isConnected())
        server.allowDownload(config, esp_random(), esp_timer_get_time() / 1000);
    else
        server.cancelDownload();
}

const char *downloadCode() { return server.downloadCode(); }

void pauseNetwork() {
    server.stop();
    if (announced)
        MDNS.end();
    serving = announced = false;
    WiFi.setAutoReconnect(false);
    WiFi.disconnect(true, false);
}

void pollNetwork(View &view) {
    const uint64_t ms = esp_timer_get_time() / 1000;
    const time_t now = time(nullptr);
    const uint64_t utc = now >= 1704067200 ? now : 0;
    if (*receiver->bootId())
        service(ms, utc);
    receiver->view(view, ms, utc);
    // Persist only the transition, never counters, measurements or heartbeats.
    static uint64_t retrySave = 0;
    if (!config.hasReceived && !view.demo && ms >= retrySave) {
        Config next = config;
        next.hasReceived = 1;
        if (saveConfig(next))
            config.hasReceived = 1;
        retrySave = ms + 60000;
    }
}
} // namespace tokn
