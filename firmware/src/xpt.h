#pragma once
#include "touch.h"
#include "calibration.h"

class Xpt final : public Touch {
  public:
    void begin();
    bool sample(lv_point_t &point) override;
    bool calibrated() const { return ready; }
    bool calibrating() const { return overlay != nullptr; }
    void calibrate();
    void poll();
    void clear();

  private:
    pen::Mapping mapping{};
    pen::Samples samples{};
    pen::Point previous{}, filtered{};
    lv_obj_t *overlay = nullptr, *marker = nullptr, *hint = nullptr;
    uint32_t last = 0, progress = 0;
    int index = 0, stable = 0, quiet = 0;
    bool ready = false, down = false, waitRelease = false;
    void finish();
};
