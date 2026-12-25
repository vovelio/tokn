#include "display.h"
#include "xpt.h"
#include <Arduino.h>
#include <Preferences.h>

namespace {
// Dedicated software SPI. Keep the 01 bench timings and differential mode.
int adc(uint8_t command) {
    unsigned result = 0;
    digitalWrite(board::touchCs, LOW);
    for (int bit = 0; bit < 24; bit++) {
        digitalWrite(board::touchDin, (command & 128) ? HIGH : LOW);
        command <<= 1;
        delayMicroseconds(2);
        digitalWrite(board::touchClk, HIGH);
        delayMicroseconds(2);
        result = (result << 1) | digitalRead(board::touchDo);
        digitalWrite(board::touchClk, LOW);
    }
    digitalWrite(board::touchCs, HIGH);
    delayMicroseconds(10);
    return (result >> 3) & 4095;
}
} // namespace

void Xpt::begin() {
    pinMode(board::touchCs, OUTPUT);
    digitalWrite(board::touchCs, HIGH);
    pinMode(board::touchClk, OUTPUT);
    pinMode(board::touchDin, OUTPUT);
    digitalWrite(board::touchClk, LOW);
    digitalWrite(board::touchDin, LOW);
    pinMode(board::touchDo, INPUT);
    pinMode(board::touchIrq, INPUT_PULLUP);
    Preferences nvs;
    if (nvs.begin("tokn-touch", true)) {
        ready = nvs.getBytesLength("e8-v1") == sizeof samples &&
                nvs.getBytes("e8-v1", &samples, sizeof samples) == sizeof samples &&
                mapping.fit(samples);
        nvs.end();
    }
}

void Xpt::clear() {
    Preferences nvs;
    if (nvs.begin("tokn-touch", false)) {
        nvs.clear();
        nvs.end();
    }
    ready = false;
    finish();
}

void Xpt::calibrate() {
    if (overlay)
        return;
    index = stable = quiet = 0;
    progress = millis();
    waitRelease = true;
    overlay = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(overlay);
    lv_obj_set_size(overlay, 480, 320);
    lv_obj_clear_flag(overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(overlay, lv_color_hex(0x091116), 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_COVER, 0);
    hint = lv_label_create(overlay);
    lv_obj_set_style_text_font(hint, &golos19, 0);
    lv_obj_set_style_text_color(hint, lv_color_white(), 0);
    lv_label_set_text(hint, englishUI() ? "Tap each + with a stylus. Lift between taps."
                                        : "Нажимайте на + и поднимайте стилус.");
    lv_obj_align(hint, LV_ALIGN_CENTER, 0, -60);
    marker = lv_label_create(overlay);
    lv_obj_set_style_text_font(marker, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(marker, lv_color_hex(0x63f5ac), 0);
    lv_label_set_text(marker, "+");
    lv_obj_align(marker, LV_ALIGN_CENTER, -208, -128);
}

void Xpt::finish() {
    if (overlay)
        lv_obj_del(overlay);
    overlay = marker = hint = nullptr;
    waitRelease = true;
    quiet = stable = 0;
    down = false;
}

void Xpt::poll() {
    const uint32_t now = millis();
    if (overlay && now - progress >= 45000)
        finish();
    if (now - last < 10)
        return;
    last = now;
    bool irq = digitalRead(board::touchIrq) == LOW;
    int z1 = adc(0xb0);
    int z2 = adc(0xc0);
    pen::Point point{int16_t(adc(0xd0)), int16_t(adc(0x90))};
    if (!pen::contact(point, z1, z2, irq)) {
        stable = 0;
        if (quiet < 4)
            ++quiet;
        if (quiet >= 2)
            down = false;
        if (quiet >= 4)
            waitRelease = false;
        return;
    }
    quiet = 0;
    if (waitRelease)
        return;
    if (!stable || !pen::near(previous, point, overlay ? 70 : 110)) {
        previous = filtered = point;
        stable = 1;
        down = false;
        return;
    }
    previous = point;
    filtered.x = (filtered.x + point.x) / 2;
    filtered.y = (filtered.y + point.y) / 2;
    if (stable < 5)
        ++stable;
    if (!overlay) {
        // A raw press can restart calibration even without a coordinate map.
        if (!ready && stable >= 5) {
            calibrate();
            return;
        }
        down = stable >= 3;
        return;
    }
    if (stable < 5)
        return;
    samples.p[index++] = filtered;
    waitRelease = true;
    progress = now;
    if (index == 5) {
        if (mapping.fit(samples)) {
            ready = true;
            Preferences nvs;
            bool stored = nvs.begin("tokn-touch", false) &&
                          nvs.putBytes("e8-v1", &samples, sizeof samples) == sizeof samples;
            nvs.end();
            if (!stored)
                log_w("Touch calibration is volatile");
            finish();
            return;
        }
        index = 0;
        lv_label_set_text(hint, englishUI() ? "Check points. Tap again." : "Повторите калибровку.");
    }
    auto target = pen::targets[index];
    lv_obj_align(marker, LV_ALIGN_CENTER, target.x - 240, target.y - 160);
}

bool Xpt::sample(lv_point_t &point) {
    pen::Point p{};
    if (!ready || overlay || waitRelease || !down || !mapping.convert(filtered, p))
        return false;
    point = {p.x, p.y};
    return true;
}
