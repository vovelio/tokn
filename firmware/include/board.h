#pragma once
namespace board {
// YD-ESP32-23 2022-V1.3, T05 harness. LED wired directly to 3V3.
constexpr int width = 480, height = 320, rows = 20;
constexpr bool rotated180 = true;
constexpr int sck = 12, mosi = 11, cs = 10, dc = 9, rst = 7;
constexpr int touchClk = 15, touchDin = 17, touchDo = 18, touchCs = 16, touchIrq = 8;
}
