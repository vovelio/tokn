#pragma once
#include "ili9488.h"
#include <Arduino.h>
#include <SPI.h>

class SpiPanel final : public PanelBus {
    SPIClass spi{FSPI};
    SPISettings settings{TOKN_SPI_HZ, MSBFIRST, SPI_MODE0};

  public:
    uint32_t pixels = 0, transfers = 0, transferUs = 0;
    void begin() {
        for (int pin : {board::touchCs, board::cs, board::rst, board::dc}) {
            pinMode(pin, OUTPUT);
            digitalWrite(pin, HIGH);
        }
        spi.begin(board::sck, -1, board::mosi, -1);
        digitalWrite(board::rst, LOW);
        delay(20);
        digitalWrite(board::rst, HIGH);
        delay(150);
    }
    void beginCommand(uint8_t command) override {
        spi.beginTransaction(settings);
        digitalWrite(board::dc, LOW);
        digitalWrite(board::cs, LOW);
        spi.write(command);
        digitalWrite(board::dc, HIGH);
        writing = command == 0x2c;
        if (writing)
            started = micros();
    }
    void data(const uint8_t *bytes, size_t count) override {
        spi.writeBytes(bytes, count);
        if (writing)
            pixels += count / 3;
    }
    void endCommand() override {
        digitalWrite(board::cs, HIGH);
        spi.endTransaction();
        if (writing) {
            transferUs += micros() - started;
            ++transfers;
        }
    }
    void waitMs(unsigned ms) override { delay(ms); }

  private:
    bool writing = false;
    uint32_t started = 0;
};
