#include "display.h"

namespace {
constexpr size_t capacity = board::width * board::rows;
lv_color_t buffer[capacity];
lv_disp_draw_buf_t draw;
lv_disp_drv_t screen;
lv_indev_drv_t pointer;

void flush(lv_disp_drv_t *driver, const lv_area_t *area, lv_color_t *pixels) {
    auto &panel = *static_cast<Ili9488 *>(driver->user_data);
    panel.write(*area, pixels, capacity);
    lv_disp_flush_ready(driver);
}
}

void startDisplay(Ili9488 &panel, Touch &touch) {
    panel.init(board::rotated180);
    lv_disp_draw_buf_init(&draw, buffer, nullptr, capacity);
    lv_disp_drv_init(&screen);
    screen.hor_res = board::width;
    screen.ver_res = board::height;
    screen.user_data = &panel;
    screen.draw_buf = &draw;
    screen.flush_cb = flush;
    lv_disp_drv_register(&screen);

    lv_indev_drv_init(&pointer);
    pointer.type = LV_INDEV_TYPE_POINTER;
    pointer.user_data = &touch;
    pointer.read_cb = readTouch;
    lv_indev_drv_register(&pointer);
}
