#pragma once
#include <lvgl.h>
#include "board.h"

// Synchronous write-only transport. One command with its data per transaction.
// Implementations must consume bytes before returning.
struct PanelBus {
    virtual void beginCommand(uint8_t command) = 0;
    virtual void data(const uint8_t *bytes, size_t count) = 0;
    virtual void endCommand() = 0;
    virtual void waitMs(unsigned ms) = 0;
    virtual ~PanelBus() = default;
};

class Ili9488 {
public:
    explicit Ili9488(PanelBus &bus) : bus_(bus) {}
    void init(bool rotated180);
    bool write(const lv_area_t &area, const lv_color_t *pixels, size_t capacity);

private:
    PanelBus &bus_;
    void command(uint8_t code, const uint8_t *bytes = nullptr, size_t size = 0);
    void range(uint8_t code, unsigned first, unsigned last);
};
