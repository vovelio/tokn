#include "display.h"

namespace {
void label(const char *text, int y, uint32_t color) {
    auto *obj = lv_label_create(lv_scr_act());
    lv_label_set_text_static(obj, text);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_text_font(obj, &lv_font_montserrat_24, 0);
    lv_obj_align(obj, LV_ALIGN_TOP_MID, 0, y);
}

void cycle(lv_timer_t *timer) {
    auto *bar = static_cast<lv_obj_t *>(timer->user_data);
    lv_obj_set_x(bar, (lv_obj_get_x(bar) + 80) % board::width);
}
}

void showTestPattern() {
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
    label("LEFT     5h   62%     /     7d   79%", 190, 0xffffff);
    label("2 sessions     /     847.20 RUB", 236, 0xffffff);
    auto *marker = lv_obj_create(root);
    lv_obj_remove_style_all(marker);
    lv_obj_set_size(marker, 80, 8);
    lv_obj_set_pos(marker, 0, board::height - 8);
    lv_obj_set_style_bg_opa(marker, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(marker, lv_color_hex(0xff8833), 0);
    lv_timer_create(cycle, 1000, marker);
}
