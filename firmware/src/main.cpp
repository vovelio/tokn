#include "network.h"
#include "display.h"
#include "spi_panel.h"
#include "xpt.h"
#include "portal.h"
#include <WiFi.h>
#include <esp_heap_caps.h>

namespace {
SpiPanel bus;
Ili9488 panel(bus);
Xpt touch;
uint32_t lastTick;
tokn::View view;
bool apError;
char status[48] = "Offline";

void monitor(uint32_t now) {
    static uint32_t previous;
    if (now - previous < 1000)
        return;
    previous = now;
    if (WiFi.isConnected())
        snprintf(status, sizeof status, "IP %s", WiFi.localIP().toString().c_str());
    else
        strcpy(status, apError ? "AP error" : "Offline");
    // Only publish link state on USB, never credentials, SSIDs, or IP addresses.
    static uint32_t reported;
    if (!reported || now - reported >= 5000) {
        reported = now;
        Serial.printf("TOKN wifi=%s clients=%u touch=%d\n",
                      *tokn::portalPassword() ? "setup"
                      : apError               ? "error"
                      : WiFi.isConnected()    ? "connected"
                      : tokn::configured()    ? "offline"
                                              : "unconfigured",
                      *tokn::portalPassword() ? unsigned(WiFi.softAPgetStationNum()) : 0u,
                      touch.calibrated());
    }
#ifdef TOKN_DIAGNOSTIC
    Serial.printf("SRAM free=%u min=%u PSRAM free=%u/%u stack=%u SPI pixels=%u windows=%u us=%u "
                  "STA=%d touch=%d\n",
                  heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                  heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                  ESP.getFreePsram(), ESP.getPsramSize(),
                  unsigned(uxTaskGetStackHighWaterMark(nullptr)), bus.pixels, bus.transfers,
                  bus.transferUs, WiFi.isConnected(), touch.calibrated());
    bus.pixels = bus.transfers = bus.transferUs = 0;
#endif
}
} // namespace

void setup() {
    Serial.begin(115200);
    bus.begin();
    lv_init();
    startDisplay(panel, touch);
    initUI();
    touch.begin();
    if (!touch.calibrated())
        touch.calibrate();
    tokn::startNetwork();
    lastTick = millis();
}

void loop() {
    const uint32_t now = millis();
    lv_tick_inc(now - lastTick);
    lastTick = now;
    touch.poll();
    touchAvailable(touch.calibrated());
    switch (takeAction()) {
    case UiAction::Download:
        tokn::downloadKey(true);
        break;
    case UiAction::CancelDownload:
        tokn::downloadKey(false);
        break;
    case UiAction::Setup:
        if (tokn::configured())
            tokn::pauseNetwork();
        apError = !tokn::startPortal();
        if (apError && tokn::configured())
            ESP.restart();
        break;
    case UiAction::Calibrate:
        touch.calibrate();
        break;
    case UiAction::Reset:
        if (tokn::clearConfig()) {
            touch.clear();
            resetUI();
            ESP.restart();
        }
        break;
    case UiAction::StopSetup:
        tokn::stopPortal();
        break;
    default:
        break;
    }
    tokn::pollPortal();
    if (!*tokn::portalPassword())
        tokn::pollNetwork(view);
    monitor(now);
    serviceDisplay(tokn::configured(), tokn::portalPassword(), status, tokn::downloadCode());
    if (!touch.calibrating())
        updateDisplay(view);
    lv_timer_handler();
    delay(3);
}
