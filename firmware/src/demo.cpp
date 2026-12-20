#include "display.h"
#include "core/receiver.h"
#include <cstdio>
#include <cstring>

namespace {
const uint8_t menu[] = {
#include "menu.inc"
};

// T05 preview is a separate, explicitly synthetic screen. Decode only
// into the current LVGL stripe, with no full-screen allocation in PSRAM.
bool cursorOn;
constexpr lv_area_t cursorArea{170, 283, 180, 302};
void paint(lv_event_t *event) {
    auto *ctx = lv_event_get_draw_ctx(event);
    const auto &clip = *ctx->clip_area;
    const auto &buf = *ctx->buf_area;
    auto *dst = static_cast<lv_color_t *>(ctx->buf);
    unsigned pos = 0;
    for (size_t i = 192; i < sizeof menu; i += 2) {
        unsigned end = pos + menu[i];
        if (end <= unsigned(clip.y1) * 480) {
            pos = end;
            continue;
        }
        if (pos >= unsigned(clip.y2 + 1) * 480)
            break;
        const auto *c = menu + menu[i + 1] * 3;
        auto color = lv_color_make(c[0], c[1], c[2]);
        for (; pos < end; ++pos) {
            int x = pos % 480, y = pos / 480;
            if (x >= clip.x1 && x <= clip.x2 && y >= clip.y1 && y <= clip.y2)
                dst[(y - buf.y1) * lv_area_get_width(&buf) + x - buf.x1] =
                    cursorOn && x >= cursorArea.x1 && x <= cursorArea.x2 && y >= cursorArea.y1 &&
                            y <= cursorArea.y2
                        ? lv_color_hex(0x63f5ac)
                        : color;
        }
    }
}

enum Page { Menu, Overview, Activity, Settings, Confirm, Setup, Init };
Page page = Init, drawn = Init;
UiAction action = UiAction::None;
bool paired, demo, automatic = true;
uint32_t changed, blink;
lv_obj_t *lines[6];
char info[80]{}, password[32]{};

void go(Page next) {
    page = next;
    changed = lv_tick_get();
}

void input(lv_event_t *e) {
    bool hold = lv_event_get_code(e) == LV_EVENT_LONG_PRESSED;
    lv_point_t p{};
    lv_indev_get_point(lv_indev_get_act(), &p);
    if (page == Setup) {
        if (hold)
            action = UiAction::StopSetup;
    } else if (page == Confirm) {
        if (hold && p.y >= 240)
            action = UiAction::Reset;
        else
            go(Settings);
    } else if (page == Settings) {
        if (p.y < 60 || p.y >= 258)
            go(demo ? Menu : Overview);
        else if (p.y < 110 && !paired)
            action = UiAction::Setup;
        else if (p.y >= 110 && p.y < 160) {
            action = UiAction::Calibrate;
            go(Overview);
        } else if (p.y >= 160 && p.y < 210)
            automatic = !automatic;
        else if (p.y >= 210)
            go(Confirm);
    } else if (hold)
        go(Settings);
    else
        go(page == Menu ? Overview : page == Overview ? Activity : demo ? Menu : Overview);
}

void line(int i, const char *s) {
    if (strcmp(lv_label_get_text(lines[i]), s))
        lv_label_set_text(lines[i], s);
}

void build() {
    auto *root = lv_scr_act();
    if (drawn == Init) {
        lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_bg_color(root, lv_color_hex(0x091116), 0);
        lv_obj_add_event_cb(root, input, LV_EVENT_SHORT_CLICKED, nullptr);
        lv_obj_add_event_cb(root, input, LV_EVENT_LONG_PRESSED, nullptr);
    }
    lv_obj_clean(root);
    drawn = page;
    if (page == Menu) {
        auto *image = lv_obj_create(root);
        lv_obj_remove_style_all(image);
        lv_obj_clear_flag(image, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(image, 480, 320);
        lv_obj_add_event_cb(image, paint, LV_EVENT_DRAW_MAIN, nullptr);
        cursorOn = true;
        blink = lv_tick_get();
        return;
    }
    for (int i = 0; i < 6; ++i) {
        auto *obj = lines[i] = lv_label_create(root);
        lv_label_set_text(obj, "");
        lv_obj_set_width(obj, 450);
        lv_label_set_long_mode(obj, LV_LABEL_LONG_CLIP);
        lv_obj_set_height(obj, 34);
        lv_obj_set_style_text_font(obj, &lv_font_montserrat_24, 0);
        lv_obj_set_style_text_color(obj,
                                    lv_color_hex(i == 0   ? 0x63f5ac
                                                 : i == 5 ? 0x75d9ff
                                                          : 0xedf6fa),
                                    0);
        lv_obj_set_pos(obj, 15, 16 + i * 50);
    }
}

void age(int i, const char *name, const tokn::Status &s) {
    char text[64];
    if (s.seq)
        snprintf(text, sizeof text, "%s  %s  %llus", name, s.online ? "ON" : "OFF",
                 (unsigned long long)(s.ageMs / 1000));
    else
        snprintf(text, sizeof text, "%s  %s", name, s.online ? "ON" : "--");
    line(i, text);
}
} // namespace

UiAction takeAction() {
    auto a = action;
    action = UiAction::None;
    return a;
}

void serviceDisplay(bool configured, const char *pass, const char *status) {
    paired = configured;
    snprintf(info, sizeof info, "%s", status);
    if (*pass && page != Setup)
        go(Setup);
    if (!*pass && page == Setup)
        go(Settings);
    snprintf(password, sizeof password, "%s", pass);
}

void updateDisplay(const tokn::View &v) {
    if (page == Init || (demo != v.demo && page <= Activity))
        go(v.demo ? Menu : Overview);
    if (v.waiting && page == Activity)
        go(Overview);
    demo = v.demo;
    if (page == Confirm && lv_tick_elaps(changed) > 10000)
        go(Settings);
    if (automatic && page <= Activity && lv_tick_elaps(changed) >= 12000 && !v.waiting)
        go(page == Menu ? Overview : page == Overview ? Activity : demo ? Menu : Overview);
    if (page != drawn)
        build();
    char text[96];
    if (page == Menu) {
        if (lv_tick_elaps(blink) >= 550) {
            blink = lv_tick_get();
            cursorOn = !cursorOn;
            _lv_inv_area(lv_disp_get_default(),
                         &cursorArea); // LVGL 8.4 exact rectangle (no transform margin)
        }
    } else if (page == Settings) {
        line(0, "$ settings");
        line(1, paired ? info : "> Wi-Fi setup");
        line(2, "> Calibrate touch");
        line(3, automatic ? "> Auto pages   ON" : "> Auto pages   OFF");
        line(4, "> Reset settings");
        line(5, "< Back");
    } else if (page == Setup) {
        line(0, "$ Wi-Fi setup");
        line(1, "Join TOKN-Setup");
        line(2, password);
        line(3, "http://192.168.4.1/");
        line(5, "Hold to cancel");
    } else if (page == Confirm) {
        line(0, "$ Reset Wi-Fi, keys and touch?");
        line(2, "Tap to cancel");
        line(5, "Hold here to erase");
    } else if (v.waiting) {
        line(0, "$ WAITING");
        age(1, "Desktop", v.sources[0]);
        age(2, "Laptop", v.sources[1]);
        if (v.utc)
            snprintf(text, sizeof text, "%02u:%02u UTC", unsigned(v.utc / 3600 % 24),
                     unsigned(v.utc / 60 % 60));
        else
            strcpy(text, "Clock pending");
        line(3, text);
        line(4, info);
        line(5, "Hold for settings");
    } else if (page == Activity) {
        line(0, demo ? "$ activity  [DEMO]" : "$ activity");
        const size_t groups = (v.sessions.count + 3) / 4;
        size_t first = groups ? 4 * ((lv_tick_elaps(changed) / 4000) % groups) : 0;
        for (size_t i = 0; i < 4; i++) {
            if (first + i >= v.sessions.count)
                line(i + 1, i == 0 ? "No sessions" : "");
            else {
                const auto &s = v.sessions.items[first + i];
                snprintf(text, sizeof text, "%s  %s  %s",
                         s.source == tokn::Desktop ? "PC" : "Laptop", s.tool, s.state);
                line(i + 1, text);
            }
        }
        line(5, "Tap for next   /   Hold for setup");
    } else {
        line(0, demo ? "$ overview  [DEMO]" : "$ overview  LIVE");
        age(1, "Desktop", v.sources[0]);
        age(2, "Laptop", v.sources[1]);

        char shortQ[16] = "--", longQ[16] = "--";
        for (const auto &q : v.quotas) {
            if (strcmp(q.provider, "codex") || !q.visible ||
                (q.window != 18000 && q.window != 604800))
                continue;
            snprintf(q.window == 18000 ? shortQ : longQ, 16, "%.0f%%%s", q.remaining,
                     q.stale ? "*" : "");
        }
        snprintf(text, sizeof text, "Codex   5h %s    7d %s", shortQ, longQ);
        line(3, text);
        strcpy(text, "Polza   --");
        for (const auto &b : v.balances)
            if (!strcmp(b.provider, "polza")) {
                snprintf(text, sizeof text, "Polza   %.2f RUB%s", b.kopecks / 100.0,
                         b.stale ? "*" : "");
                break;
            }
        line(4, text);
        line(5, "Tap for activity   /   Hold for setup");
    }
}
