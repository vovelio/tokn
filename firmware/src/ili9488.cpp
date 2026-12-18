#include "ili9488.h"

static_assert(LV_COLOR_DEPTH == 16 && !LV_COLOR_16_SWAP, "Expected native RGB565");

void Ili9488::command(uint8_t code, const uint8_t *bytes, size_t size) {
    bus_.beginCommand(code);
    if (size) bus_.data(bytes, size);
    bus_.endCommand();
}

void Ili9488::init(bool rotated180) {
    command(0x01); // Software reset
    bus_.waitMs(150);
    command(0x11); // Sleep out
    bus_.waitMs(120);
    const uint8_t format = 0x66; // SPI RGB666
    const uint8_t mapping = rotated180 ? 0xE8 : 0x28; // MV + BGR, toggle MX and MY
    command(0x3A, &format, 1);
    command(0x36, &mapping, 1);
    command(0x29); // Display on
    bus_.waitMs(25);
}

void Ili9488::range(uint8_t code, unsigned first, unsigned last) {
    const uint8_t bytes[] = {uint8_t(first >> 8), uint8_t(first),
                             uint8_t(last >> 8), uint8_t(last)};
    command(code, bytes, sizeof(bytes));
}

static uint8_t expand5(unsigned value) {
    // Replicate the high bit into the sixth bit, then align to bits 7..2.
    return uint8_t((value << 3) | ((value >> 4) << 2));
}

bool Ili9488::write(const lv_area_t &a, const lv_color_t *pixels, size_t capacity) {
    if (!pixels || a.x1 < 0 || a.y1 < 0 || a.x2 >= board::width ||
        a.y2 >= board::height || a.x2 < a.x1 || a.y2 < a.y1) return false;
    size_t left = (a.x2 - a.x1 + 1) * (a.y2 - a.y1 + 1);
    if (left > capacity) return false;

    range(0x2A, a.x1, a.x2);
    range(0x2B, a.y1, a.y2);
    bus_.beginCommand(0x2C);
    uint8_t block[3 * 64];
    while (left) {
        size_t used = 0;
        while (used < sizeof(block) && left) {
            const auto color = pixels++->ch;
            block[used++] = expand5(color.red);
            block[used++] = uint8_t(color.green << 2);
            block[used++] = expand5(color.blue);
            --left;
        }
        bus_.data(block, used);
    }
    bus_.endCommand();
    return true;
}
