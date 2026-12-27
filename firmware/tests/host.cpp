#include <cstdio>
#include <cstdlib>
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
    bool pressed = true;
    bool sample(lv_point_t &p) override {
        p = point;
        return pressed;
    }
};

int main() {
    Recorder bus;
    Ili9488 panel(bus);
    panel.init(true);
    assert(bus.commands.at(6) == Bytes({0x36, 0xe8}));
    bus.commands.clear();
    lv_color_t rgb[] = {lv_color_hex(0xff0000), lv_color_hex(0x00ff00), lv_color_hex(0xff)};
    assert(!panel.write({-1, 0, 0, 0}, rgb, 3));
    assert(!panel.write({0, 0, 480, 319}, rgb, 3));
    assert(!panel.write({0, 0, 1, 1}, rgb, 3));
    assert(!panel.write({1, 1, 0, 0}, rgb, 3));
    assert(bus.commands.empty());
    assert(panel.write({477, 319, 479, 319}, rgb, 3));
    assert(bus.commands.at(0) == Bytes({0x2a, 1, 221, 1, 223}));
    assert(bus.commands.at(1) == Bytes({0x2b, 1, 63, 1, 63}));
    assert(bus.commands.at(2) == Bytes({0x2c, 252, 0, 0, 0, 252, 0, 0, 0, 252}));
    bus.commands.clear();

    NoTouch idle;
    Probe probe;
    lv_indev_drv_t driver{};
    lv_indev_data_t sample{};
    driver.user_data = static_cast<Touch *>(&probe);
    probe.point = {479, 319};
    readTouch(&driver, &sample);
    assert(sample.state == LV_INDEV_STATE_PRESSED && sample.point.x == 479 &&
           sample.point.y == 319);
    probe.point.x = 480;
    readTouch(&driver, &sample);
    assert(sample.state == LV_INDEV_STATE_RELEASED);
    driver.user_data = static_cast<Touch *>(&idle);
    sample.state = LV_INDEV_STATE_PRESSED;
    readTouch(&driver, &sample);
    assert(sample.state == LV_INDEV_STATE_RELEASED);

    lv_init();
    probe.pressed = false;
    startDisplay(panel, probe);
    assert(bus.commands.at(7) == Bytes({0x3a, 0x66}));
    assert(bus.commands.at(6) == Bytes({0x36, 0xe8}));
    bus.commands.clear();
    tokn::Config config{};
    tokn::Receiver receiver(config, "");
    tokn::View view;
    receiver.view(view, 0, 0);
    initUI();
    updateDisplay(view);
    auto has = [](const char *s) {
        auto *root = lv_scr_act();
        for (unsigned i = 0; i < lv_obj_get_child_cnt(root); i++) {
            auto *obj = lv_obj_get_child(root, i);
            if (lv_obj_check_type(obj, &lv_label_class) && strstr(lv_label_get_text(obj), s))
                return true;
        }
        return false;
    };
    auto capture = [&](const char *path) {
        bus.commands.clear();
        lv_obj_invalidate(lv_scr_act());
        lv_refr_now(nullptr);
        assert(!bus.active && bus.commands.size() == 48);
        FILE *file = getenv("TOKN_PREVIEW") ? fopen(path, "wb") : nullptr;
        if (file)
            fprintf(file, "P6\n480 320\n255\n");
        for (unsigned i = 0; i < 16; ++i) {
            auto &pixels = bus.commands.at(i * 3 + 2);
            assert(pixels.front() == 0x2c && pixels.size() == 1 + 480 * 20 * 3);
            if (file)
                fwrite(pixels.data() + 1, 1, pixels.size() - 1, file);
        }
        if (file)
            fclose(file);
        bus.commands.clear();
    };
    auto press = [&](int x, int y, bool hold = false) {
        probe.point = {lv_coord_t(x), lv_coord_t(y)};
        for (int i = 0; i < (hold ? 18 : 3); ++i) {
            probe.pressed = true;
            lv_tick_inc(40);
            updateDisplay(view);
            lv_timer_handler();
        }
        probe.pressed = false;
        lv_tick_inc(40);
        lv_timer_handler();
        updateDisplay(view);
        bus.commands.clear();
    };
    assert(has("Женя, с наступающим!"));
    capture("welcome.ppm");
    lv_tick_inc(4501);
    updateDisplay(view);
    assert(!has("Женя"));
    touchAvailable(false);
    updateDisplay(view);
    assert(has("Коснитесь"));
    touchAvailable(true);
    updateDisplay(view);
    capture("overview.ppm");
    assert(has("Часы"));
    press(411, 24);
    assert(has("Синхронизация") && !has("Демо"));
    press(200, 150);
    assert(has("Сброс 2ч 00м") && has("Сброс 1д 00:00"));
    view.quotas.items[0].resetIn = 7140;
    updateDisplay(view);
    assert(has("Сброс 1ч 59м"));
    for (int i : {1, 2, 3, 4, 5, 0}) {
        press(390, 280);
        press(340, 24);
        assert(has("Оформление") && has("CLI"));
        press(90 + 240 * (i % 2), 82 + 66 * (i / 2));
        assert(has("Сброс 1ч 59м") && has("Polza"));
        if (i == 5)
            assert(has("tokn:~$"));
        char file[32];
        snprintf(file, sizeof file, "style%d.ppm", i);
        capture(file);
    }
    assert(has("62%") && has("79%") && has("Polza") && has("Ноутбук"));
    lv_tick_inc(12000);
    updateDisplay(view);
    lv_refr_now(nullptr);
    assert(bus.commands.empty());
    press(240, 280);
    assert(has("В работе") && !has("62%"));
    assert(has("GPT") && has("1 / 2"));
    capture("codex.ppm");
    auto savedView = view;
    view.demo = false;
    auto &active = view.sessions.items[0];
    active.tokens = 16878232;
    active.timed = true;
    active.startMs = 100;
    view.nowMs = 65100;
    strcpy(active.model, "gpt-6.3-astra");
    strcpy(active.id, "cx-0123456789abcdef0123");
    updateDisplay(view);
    assert(has("16,9M") && has("~00:01:05") && has("#ef0123") && has("Нужен ответ"));
    view.nowMs += 1000;
    updateDisplay(view);
    assert(has("~00:01:06"));
    capture("task.ppm");
    press(370, 23);
    assert(has("Qwen") && has("Ждёт доступа"));
    capture("approval.ppm");
    strcpy(view.sessions.items[1].state, "idle");
    updateDisplay(view);
    assert(!has("Нужен ответ") && has("Неактивна"));
    view = savedView;
    updateDisplay(view);
    press(70, 210);
    press(387, 210);
    assert(has("Qwen") && has("OpenCode") && has("2 / 2"));
    capture("opencode.ppm");
    press(70, 210);
    assert(has("GPT"));
    press(70, 280);
    press(140, 184);
    assert(has("Qwen"));
    press(70, 280);
    press(140, 118);
    assert(has("GPT"));
    press(390, 280);
    assert(has("Калибровка"));
    capture("settings.ppm");
    press(80, 82);
    press(85, 221);
    press(318, 80);
    capture("visibility.ppm");
    press(200, 280);
    press(70, 280);
    assert(!has("Polza") && !has("Ноутбук") && has("62%"));
    press(390, 280);
    press(320, 82);
    assert(englishUI() && has("Calibrate"));
    press(70, 280);
    capture("english.ppm");
    assert(has("Overview") && !has("Laptop"));
    press(390, 280);
    press(320, 152);
    assert(takeAction() == UiAction::Calibrate);
    press(390, 280);
    press(80, 152);
    assert(takeAction() == UiAction::Setup);
    serviceDisplay(false, "0123456789abcdef", "Offline");
    updateDisplay(view);
    assert(has("0123456789abcdef"));
    capture("wifi.ppm");
    press(200, 280);
    assert(takeAction() == UiAction::StopSetup);
    serviceDisplay(false, "", "Offline");
    updateDisplay(view);
    press(80, 220);
    press(80, 280);
    lv_tick_inc(12000);
    updateDisplay(view);
    assert(has("Running"));
    press(390, 280);
    press(340, 222);
    assert(takeAction() == UiAction::None);
    press(230, 280, true);
    assert(takeAction() == UiAction::Reset);
    resetUI();
    lv_tick_inc(11000);
    updateDisplay(view);
    press(80, 280);
    view = {};
    view.waiting = true;
    updateDisplay(view);
    assert(has("МОСКВА") && has("Синхронизация"));
    view.clockUtc = 1798405199;
    updateDisplay(view);
    assert(has("Воскресенье, 27 декабря"));
    capture("clock.ppm");
    view.clockUtc++;
    updateDisplay(view);
    assert(has("Понедельник, 28 декабря"));
    press(100, 120);
    assert(has("Ждём") && has("00:00 МСК") && !has("62%"));
    view.waiting = false;
    updateDisplay(view);
    press(411, 24);
    view.waiting = true;
    updateDisplay(view);
    view.waiting = false;
    updateDisplay(view);
    assert(has("МОСКВА"));
    press(12, 12);
    view.waiting = true;
    updateDisplay(view);
    assert(has("МОСКВА"));
    view.waiting = false;
    updateDisplay(view);
    assert(has("Live") && has("Polza"));
    press(240, 280);
    assert(has("Нет активных"));
    press(390, 280);
    serviceDisplay(true, "", "Offline");
    updateDisplay(view);
    press(80, 152);
    assert(has("2,4") && takeAction() == UiAction::None);
    serviceDisplay(true, "", "IP test");
    updateDisplay(view);
    assert(has("Получить ключ") && has("Изменить сеть"));
    press(200, 145);
    assert(takeAction() == UiAction::Download);
    serviceDisplay(true, "", "IP test", "12345678");
    updateDisplay(view);
    assert(has("12345678") && has("tokn.local"));
    press(200, 280);
    assert(takeAction() == UiAction::CancelDownload);
    serviceDisplay(true, "", "IP test");
    updateDisplay(view);
    press(80, 152);
    press(200, 210);
    assert(takeAction() == UiAction::Setup);
    serviceDisplay(true, "0123456789abcdef", "Offline");
    updateDisplay(view);
    assert(has("0123456789abcdef"));
    press(200, 280);
    assert(takeAction() == UiAction::StopSetup);

    serviceDisplay(true, "", "IP test");
    updateDisplay(view);
    press(85, 24);
    assert(has("Приветствие") && has("Пауза  5 мин"));
    capture("desk.ppm");
    press(320, 220);
    assert(has("PSRAM") && has("RC3"));
    capture("about.ppm");
    press(220, 280);
    for (int i = 0; i < 4; ++i)
        press(90, 85);
    assert(has("Пауза  1 мин"));
    view.clockUtc = 1798397130;
    for (int i = 1; i <= 2; ++i) {
        press(325, 80);
        press(90, 220);
        capture(i == 1 ? "thin.ppm" : "analog.ppm");
        press(230, 160);
        press(395, 280);
        press(100, 24);
    }
    press(220, 280);
    press(60, 280);
    lv_tick_inc(60001);
    updateDisplay(view);
    assert(has("МОСКВА"));
    auto &task = view.sessions.append();
    strcpy(task.id, "test");
    strcpy(task.tool, "codex");
    strcpy(task.state, "running");
    task.source = tokn::Desktop;
    task.timed = true;
    updateDisplay(view);
    assert(!has("МОСКВА") && has("В работе"));
    lv_tick_inc(61000);
    updateDisplay(view);
    assert(!has("МОСКВА"));
    strcpy(task.state, "idle");
    task.endMs = 91000;
    updateDisplay(view);
    assert(has("Работа завершена"));
    capture("done.ppm");
    auto &other = view.sessions.append();
    strcpy(other.tool, "opencode");
    strcpy(other.id, "pending");
    strcpy(other.state, "permission");
    other.source = tokn::Laptop;
    updateDisplay(view);
    assert(has("Нужен ответ") && has("Работа завершена"));
    press(390, 22);
    assert(has("Ждёт доступа"));
    view.sessions.count = 1;
    updateDisplay(view);
    lv_tick_inc(15001);
    updateDisplay(view);
    assert(!has("Работа завершена"));
    updateDisplay(view);
    assert(!has("Работа завершена"));
    press(411, 24);
    strcpy(task.state, "running");
    task.endMs = 0;
    updateDisplay(view);
    assert(has("МОСКВА"));
    strcpy(task.state, "error");
    task.endMs = 99000;
    updateDisplay(view);
    assert(has("Ошибка"));
    press(180, 20);
    assert(!has("Ошибка") && has("МОСКВА"));
    press(220, 140);
    view.sessions.count = 0;
    updateDisplay(view);
    assert(!has("Работа завершена"));

    press(70, 280);
    view.sessions.count = 2;
    auto &oc = view.sessions.items[0];
    strcpy(oc.tool, "opencode");
    strcpy(oc.model, "qwen");
    strcpy(oc.state, "running");
    oc.endMs = 0;
    oc.source = tokn::Laptop;
    oc.hasTokens = true;
    oc.tokens = 14200;
    strcpy(view.sessions.items[1].state, "idle");
    updateDisplay(view);
    assert(has("Qwen") && has("В работе") && !has("Осталось"));
    capture("oc-main.ppm");
    press(80, 120);
    assert(has("Qwen") && has("OpenCode"));
    strcpy(oc.state, "idle");
    oc.endMs = 110000;
    updateDisplay(view);
    assert(has("OpenCode  /") && has("Работа завершена"));
    capture("oc-done.ppm");
    auto *banner = lv_obj_get_child(lv_scr_act(), -2);
    assert(lv_obj_get_x(banner) == 16 && lv_obj_get_width(banner) == 448);
}
