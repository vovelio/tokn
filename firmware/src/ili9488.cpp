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
    // T05 panel.c (CLI_MENU). First byte is the command, second is payload length.
    const uint8_t sequence[] = {
        0xe0,15, 0,3,9,8,22,10,63,120,76,9,10,8,22,26,15,
        0xe1,15, 0,22,25,3,15,5,50,69,70,4,14,13,53,55,15,
        0xc0,2, 0x17,0x15, 0xc1,1, 0x41, 0xc5,3, 0,0x12,0x80,
        0x36,1, uint8_t(rotated180 ? 0xe8 : 0x28), 0x3a,1, 0x66,
        0xb0,1, 0, 0xb1,1, 0xa0, 0xb4,1, 2, 0xb6,3, 2,2,0x3b,
        0xb7,1, 0xc6, 0xf7,4, 0xa9,0x51,0x2c,0x82
    };
    for (size_t i = 0; i < sizeof sequence; i += 2 + sequence[i+1])
        command(sequence[i], sequence+i+2, sequence[i+1]);
    command(0x11);
    bus_.waitMs(150);
    command(0x29);
    bus_.waitMs(50);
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
