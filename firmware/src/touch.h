#pragma once
#include <lvgl.h>
#include "board.h"

// Implementations report calibrated screen coordinates in the active orientation.
struct Touch {
    virtual bool sample(lv_point_t &point) = 0;
    virtual ~Touch() = default;
};

struct NoTouch final : Touch {
    bool sample(lv_point_t &) override { return false; }
};

inline void readTouch(lv_indev_drv_t *driver, lv_indev_data_t *data) {
    auto &source = *static_cast<Touch *>(driver->user_data);
    lv_point_t p{};
    data->state = LV_INDEV_STATE_RELEASED;
    if (source.sample(p) && p.x >= 0 && p.x < board::width &&
        p.y >= 0 && p.y < board::height) {
        data->point = p;
        data->state = LV_INDEV_STATE_PRESSED;
    }
}
