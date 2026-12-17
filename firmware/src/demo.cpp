#include "display.h"
#include "core/receiver.h"
#include <cstdio>
#include <cstring>

namespace {
void label(const char *text, int y, uint32_t color) {
    auto *obj = lv_label_create(lv_scr_act());
    lv_label_set_text(obj, text);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_text_font(obj, &lv_font_montserrat_24, 0);
    lv_obj_align(obj, LV_ALIGN_TOP_MID, 0, y);
}

void cycle(lv_timer_t *timer) {
    auto *bar = static_cast<lv_obj_t *>(timer->user_data);
    lv_obj_set_x(bar, (lv_obj_get_x(bar) + 80) % board::width);
}
} // namespace

static void showTestPattern(const tokn::View &view) {
    auto *root = lv_scr_act();
    lv_obj_set_style_bg_color(root, lv_color_hex(0x121417), 0);
    label("TOKN   /   DEMO", 18, 0xff8833);
    const uint32_t colors[] = {0xff0000, 0x00ff00, 0x0000ff, 0xffffff, 0x808080, 0};
    for (int i = 0; i < 6; ++i) {
        auto *bar = lv_obj_create(root);
        lv_obj_remove_style_all(bar);
        lv_obj_set_size(bar, 80, 96);
        lv_obj_set_pos(bar, i * 80, 68);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(bar, lv_color_hex(colors[i]), 0);
    }
    char line[80];
    snprintf(line, sizeof line, "LEFT     5h   %.0f%%     /     7d   %.0f%%",
             view.quotas.items[0].remaining, view.quotas.items[1].remaining);
    label(line, 190, 0xffffff);
    snprintf(line, sizeof line, "%u sessions     /     %.2f RUB", unsigned(view.sessions.count),
             view.balances.items[0].kopecks / 100.0);
    label(line, 236, 0xffffff);
    auto *marker = lv_obj_create(root);
    lv_obj_remove_style_all(marker);
    lv_obj_set_size(marker, 80, 8);
    lv_obj_set_pos(marker, 0, board::height - 8);
    lv_obj_set_style_bg_opa(marker, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(marker, lv_color_hex(0xff8833), 0);
    auto *timer = lv_timer_create(cycle, 1000, marker);
    lv_obj_add_event_cb(
        marker,
        [](lv_event_t *event) {
            lv_timer_del(static_cast<lv_timer_t *>(lv_event_get_user_data(event)));
        },
        LV_EVENT_DELETE, timer);
}

// Diagnostic binding only. LVGL is accessed solely from the Arduino loop.
void updateDisplay(const tokn::View &view) {
    static lv_obj_t *summary = nullptr;
    static char previous[160]{};
    static bool showingDemo = false;
    if (view.demo) {
        if (!showingDemo) {
            lv_obj_clean(lv_scr_act());
            summary = nullptr;
            previous[0] = 0;
            showTestPattern(view);
            showingDemo = true;
        }
        return;
    }
    showingDemo = false;
    if (!summary) {
        lv_obj_clean(lv_scr_act());
        summary = lv_label_create(lv_scr_act());
        lv_obj_set_style_text_font(summary, &lv_font_montserrat_24, 0);
        lv_obj_set_style_text_color(summary, lv_color_white(), 0);
        lv_obj_set_style_bg_color(lv_scr_act(), lv_color_hex(0x121417), 0);
    }
    char age[2][24] = {"--", "--"};
    for (int i = 0; i < 2; ++i) {
        const auto &s = view.sources[i];
        if (s.seq)
            snprintf(age[i], sizeof age[i], "%llus", (unsigned long long)(s.ageMs / 1000));
    }
    char text[160];
    snprintf(text, sizeof text,
             "TOKN   /   %s\nDesktop  %s  %s\nLaptop  %s  %s\nSessions %u   Quotas %u\nBalances %u",
             view.waiting ? "WAITING" : "LIVE", view.sources[0].online ? "ON" : "OFF", age[0],
             view.sources[1].online ? "ON" : "OFF", age[1], unsigned(view.sessions.count),
             unsigned(view.quotas.count), unsigned(view.balances.count));
    if (strcmp(previous, text)) {
        strcpy(previous, text);
        lv_label_set_text(summary, text);
        lv_obj_center(summary);
    }
}
