#undef NDEBUG
#include <cassert>
#include <vector>
#include "display.h"
#include "core/receiver.h"
#include <cstring>

using Bytes = std::vector<uint8_t>;
struct Recorder final : PanelBus {
    std::vector<Bytes> commands;
    bool active = false;
    void beginCommand(uint8_t code) override {
        assert(!active);
        active = true;
        commands.push_back({code});
    }
    void data(const uint8_t *p, size_t n) override {
        assert(active);
        auto &cmd = commands.back();
        cmd.insert(cmd.end(), p, p + n);
    }
    void endCommand() override {
        assert(active);
        active = false;
    }
    void waitMs(unsigned) override {}
};

struct Probe final : Touch {
    lv_point_t point{};
    bool sample(lv_point_t &p) override { p = point; return true; }
};

int main() {
    Recorder bus;
    Ili9488 panel(bus);
    panel.init(true);
    assert(bus.commands.at(3) == Bytes({0x36, 0xe8}));
    bus.commands.clear();
    lv_color_t rgb[] = {lv_color_hex(0xff0000), lv_color_hex(0x00ff00), lv_color_hex(0xff)};
    assert(!panel.write({-1,0,0,0}, rgb, 3));
    assert(!panel.write({0,0,480,319}, rgb, 3));
    assert(!panel.write({0,0,1,1}, rgb, 3));
    assert(!panel.write({1,1,0,0}, rgb, 3));
    assert(bus.commands.empty());
    assert(panel.write({477,319,479,319}, rgb, 3));
    assert(bus.commands.at(0) == Bytes({0x2a,1,221,1,223}));
    assert(bus.commands.at(1) == Bytes({0x2b,1,63,1,63}));
    assert(bus.commands.at(2) == Bytes({0x2c,252,0,0,0,252,0,0,0,252}));
    bus.commands.clear();

    NoTouch idle;
    Probe probe;
    lv_indev_drv_t driver{};
    lv_indev_data_t sample{};
    driver.user_data = static_cast<Touch *>(&probe);
    probe.point = {479,319};
    readTouch(&driver, &sample);
    assert(sample.state == LV_INDEV_STATE_PRESSED && sample.point.x == 479 && sample.point.y == 319);
    probe.point.x = 480;
    readTouch(&driver, &sample);
    assert(sample.state == LV_INDEV_STATE_RELEASED);
    driver.user_data = static_cast<Touch *>(&idle);
    sample.state = LV_INDEV_STATE_PRESSED;
    readTouch(&driver, &sample);
    assert(sample.state == LV_INDEV_STATE_RELEASED);

    lv_init();
    startDisplay(panel, idle);
    assert(bus.commands.at(2) == Bytes({0x3a,0x66}));
    assert(bus.commands.at(3) == Bytes({0x36,0x28}));
    bus.commands.clear();
    tokn::Config config{};
    tokn::Receiver receiver(config,"");
    tokn::View view;
    receiver.view(view,0,0);
    updateDisplay(view);
    assert(strstr(lv_label_get_text(lv_obj_get_child(lv_scr_act(),0)), "DEMO"));
    lv_refr_now(nullptr);
    assert(!bus.active && bus.commands.size() == 16 * 3);
    for (unsigned i = 0; i < 16; ++i) {
        const auto &pixels = bus.commands.at(i * 3 + 2);
        assert(pixels.front() == 0x2c && pixels.size() == 1 + 480 * 20 * 3);
    }
    bus.commands.clear();
    lv_tick_inc(1001);
    lv_timer_handler();
    lv_refr_now(nullptr);
    size_t bytes = 0;
    for (const auto &cmd : bus.commands)
        if (cmd.front() == 0x2c) bytes += cmd.size() - 1;
    assert(!bus.active && bytes > 0 && bytes < 480 * 320 * 3);
    view = {};
    view.waiting = true;
    updateDisplay(view);
    assert(lv_obj_get_child_cnt(lv_scr_act()) == 1);
    auto *summary = lv_obj_get_child(lv_scr_act(),0);
    assert(strstr(lv_label_get_text(summary),"WAITING"));
    view.waiting = false;
    view.sources[0] = {1,1000,0,true};
    updateDisplay(view);
    assert(strstr(lv_label_get_text(summary),"LIVE"));
    assert(strstr(lv_label_get_text(summary),"ON  1s"));
    lv_tick_inc(1100);
    lv_timer_handler();
}
