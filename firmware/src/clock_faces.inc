// One LVGL object per face. Store minutes in the callback, never a pointer to the caller's tm.
void drawClockFace(lv_event_t *event) {
    auto *ctx = lv_event_get_draw_ctx(event);
    lv_area_t bounds;
    lv_obj_get_coords(lv_event_get_target(event), &bounds);
    const unsigned data = uintptr_t(lv_event_get_user_data(event));
    const int minutes = data & 0x7ff;
    const int cx = bounds.x1 + 240, cy = bounds.y1 + 88;
    lv_draw_line_dsc_t pen;
    lv_draw_line_dsc_init(&pen);
    pen.round_start = pen.round_end = 1;
    auto line = [&](int x, int y, int u, int v, int width, unsigned color) {
        const lv_point_t a{lv_coord_t(cx + x), lv_coord_t(cy + y)};
        const lv_point_t b{lv_coord_t(cx + u), lv_coord_t(cy + v)};
        pen.color = lv_color_hex(color);
        pen.width = width;
        lv_draw_line(ctx, &pen, &a, &b);
    };
    auto dot = [&](int x, int y, int r, unsigned color) {
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.radius = LV_RADIUS_CIRCLE;
        d.bg_color = lv_color_hex(color);
        lv_area_t box;
        lv_area_set(&box, cx + x - r, cy + y - r, cx + x + r, cy + y + r);
        lv_draw_rect(ctx, &d, &box);
    };
    if (data & 0x800) {
        auto radial = [&](int degrees, int inner, int outer, int width, unsigned color) {
            const int dx = lv_trigo_sin(degrees), dy = -lv_trigo_cos(degrees);
            line(dx * inner / LV_TRIGO_SIN_MAX, dy * inner / LV_TRIGO_SIN_MAX,
                 dx * outer / LV_TRIGO_SIN_MAX, dy * outer / LV_TRIGO_SIN_MAX, width, color);
        };
        for (int i = 0; i < 60; ++i) {
            if (i % 15 == 0)
                radial(i * 6, 69, 82, 5, mint);
            else if (i % 5 == 0)
                radial(i * 6, 73, 82, 3, paper);
            else
                radial(i * 6, 79, 82, 2, muted);
        }
        radial((minutes % 720) / 2, 0, 44, 8, paper);
        radial((minutes % 60) * 6, -10, 64, 4, mint);
        dot(0, 0, 6, mint);
        dot(0, 0, 3, bg);
        return;
    }

    // Monoline numerals on a 60 x 120 grid. Arc radii include half the stroke.
    lv_draw_arc_dsc_t arc;
    lv_draw_arc_dsc_init(&arc);
    arc.width = 6;
    arc.rounded = 1;
    auto number = [&](int x, int n, unsigned color) {
        arc.color = lv_color_hex(color);
        auto curve = [&](int y, int from, int to) {
            const lv_point_t center{lv_coord_t(cx + x), lv_coord_t(cy + y)};
            lv_draw_arc(ctx, &arc, &center, 33, from, to);
        };
        auto stroke = [&](int a, int b, int c, int d) {
            line(x + a, b, x + c, d, arc.width, color);
        };
        switch (n) {
        case 0:
            curve(-30, 180, 360);
            curve(30, 0, 180);
            stroke(-30, -30, -30, 30);
            stroke(30, -30, 30, 30);
            break;
        case 1:
            stroke(-20, -40, 4, -60);
            stroke(4, -60, 4, 60);
            break;
        case 2:
            curve(-30, 180, 36);
            stroke(24, -12, -30, 60);
            stroke(-30, 60, 30, 60);
            break;
        case 3:
            curve(-30, 200, 90);
            curve(30, 270, 160);
            break;
        case 4:
            stroke(12, -60, -32, 20);
            stroke(-32, 20, 32, 20);
            stroke(18, -22, 18, 60);
            break;
        case 5:
            stroke(28, -60, -26, -60);
            stroke(-26, -60, -30, 0);
            stroke(-30, 0, 0, 0);
            curve(30, 270, 160);
            break;
        case 6:
            curve(-30, 180, 340);
            stroke(-30, -30, -30, 30);
            curve(30, 0, 360);
            break;
        case 7:
            stroke(-30, -60, 30, -60);
            stroke(30, -60, -20, 60);
            break;
        case 8:
            curve(-30, 0, 360);
            curve(30, 0, 360);
            break;
        case 9:
            curve(-30, 0, 360);
            stroke(30, -30, 30, 30);
            curve(30, 0, 160);
            break;
        }
    };
    number(-150, minutes / 600, paper);
    number(-62, minutes / 60 % 10, paper);
    dot(0, -21, 4, muted);
    dot(0, 21, 4, muted);
    number(62, minutes % 60 / 10, mint);
    number(150, minutes % 10, mint);
}

void alternateFace(unsigned face, const tm &t) {
    const uintptr_t data = (t.tm_hour * 60 + t.tm_min) | (face == 2 ? 0x800 : 0);
    auto *o = block(0, 50, 480, 177, bg);
    lv_obj_add_event_cb(o, drawClockFace, LV_EVENT_DRAW_MAIN, reinterpret_cast<void *>(data));
}
