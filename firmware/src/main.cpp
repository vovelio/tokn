#include "network.h"
#include <Arduino.h>
#include "display.h"

namespace {
// Pre-H1: exercise the command stream without creating any SPI or GPIO objects.
struct NullBus final : PanelBus {
    void beginCommand(uint8_t) override {}
    void data(const uint8_t *, size_t) override {}
    void endCommand() override {}
    void waitMs(unsigned) override {}
};

NullBus bus;
Ili9488 panel(bus);
NoTouch touch;
uint32_t lastTick;
tokn::View view;
}

void setup() {
    lv_init();
    startDisplay(panel, touch);
    tokn::startNetwork();
    lastTick = millis();
}

void loop() {
    const uint32_t now = millis();
    lv_tick_inc(now - lastTick);
    lastTick = now;
    tokn::pollNetwork(view);
    updateDisplay(view);
    lv_timer_handler();
    delay(5);
}
