#pragma once

namespace board {
constexpr int width = 480;
constexpr int height = 320;
constexpr int rows = 20;
constexpr bool rotated180 = false;

// Only H1 can supply a pin map. No default SPI bus or LED connection.
constexpr int unset = -1;
constexpr int sck = unset, mosi = unset, cs = unset, dc = unset, rst = unset;
constexpr int touchClk = unset, touchDin = unset, touchDo = unset;
constexpr int touchCs = unset, touchIrq = unset, led = unset;
}
