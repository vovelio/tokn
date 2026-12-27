#include "display.h"
#include "core/receiver.h"
#include <cstdio>
#include <time.h>
#include <initializer_list>
#include <cstring>
#ifdef ARDUINO
#include <Preferences.h>
#include <WiFi.h>
#endif

LV_FONT_DECLARE(plex18)
LV_FONT_DECLARE(golos19)
LV_FONT_DECLARE(golos24)
LV_FONT_DECLARE(golos36)
namespace {
enum Page { Overview, Activity, Settings, Visibility, Confirm, Setup, Network, Styles, Clock, AutoClock, Desk, About, Welcome };
enum Style { Classic, Light, Bars, Dots, Rings, Terminal, StyleCount };
Style style = Classic;
enum Flag : unsigned {
    English = 1,
    Auto = 2,
    PC = 4,
    Laptop = 8,
    Codex = 16,
    OpenCode = 32,
    Polza = 64
};
constexpr unsigned defaults = PC | Laptop | Codex | OpenCode | Polza;
unsigned flags = defaults;
Page page = Overview;
UiAction action = UiAction::None;
bool paired, dirty = true, started, unavailable;
uint32_t changed;
char info[80]{}, password[32]{}, pin[9]{};
struct Palette {
    unsigned background, primary, dim, panel, accent, warning, second;
};
constexpr Palette palettes[] = {
    {0x0b141f, 0xf5f8ff, 0xadc2d4, 0x203348, 0x69e5ce, 0xffc26e, 0x95bdff},
    {0xf4f2ec, 0x181919, 0x505753, 0xdedfd9, 0x151818, 0xa43d10, 0x175c52},
    {0x10191e, 0xf3f7f7, 0xb5c5ce, 0x31414a, 0x72e0e9, 0xff903e, 0x72e0e9},
    {0x070707, 0xffffff, 0xc0c0c0, 0x303030, 0xffffff, 0xffb358, 0xffffff},
    {0x0b2928, 0xf5fffb, 0xb5d2ca, 0x284c47, 0x96edc7, 0xff9556, 0x96edc7},
    {0x19191c, 0xfff5ec, 0xc4bbb8, 0x353439, 0xff996b, 0xa3e4ba, 0xadcaff}};
unsigned bg, paper, muted, tile, mint, gold, blue;
void applyPalette() {
    const auto &p = palettes[style];
    bg = p.background;
    paper = p.primary;
    muted = p.dim;
    tile = p.panel;
    mint = p.accent;
    gold = p.warning;
    blue = p.second;
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_hex(bg), 0);
}

bool on(Flag bit) { return flags & bit; }
const char *tr(const char *ru, const char *en) { return on(English) ? en : ru; }
void go(Page next) {
    page = next;
    changed = lv_tick_get();
    dirty = true;
}
#include "desk_options.inc"

void toggle(Flag bit) {
    flags ^= bit;
    dirty = true;
#ifdef ARDUINO
    Preferences store;
    if (store.begin("tokn-ui", false)) {
        store.putUInt("options", flags);
        store.end();
    }
#endif
}

// The receiver replaces its view on every loop. Keep identifiers, never pointers into it.
struct Card {
    Flag tool;
    tokn::Source source;
    char id[49];
};
Card cards[14]{};
unsigned count, selected;
bool waiting, ocPrimary;
int ocIndex = -1;
int rankSession(const tokn::Session &s) {
    if (!strcmp(s.state, "permission"))
        return 3;
    if (s.active())
        return 2;
    return !strcmp(s.state, "error") ? 1 : 0;
}
int approval = -1;
lv_obj_t *durationLabel = nullptr;
uint64_t sessionStartMs, lastSeconds;

void syncCards(const tokn::View &v) {
    Card old = cards[selected];
    count = selected = 0;
    waiting = v.waiting;
    approval = ocIndex = -1;
    int best = -1;
    bool codexData = false;
    for (const auto &q : v.quotas)
        if (!strcmp(q.provider, "codex") && q.visible)
            codexData = true;
    bool ocData = false;
    for (const auto &s : v.sessions) {
        if (!visibleSession(s))
            continue;
        if (!strcmp(s.tool, "codex"))
            codexData = true;
        else if (!strcmp(s.tool, "opencode"))
            ocData = true;
    }
    ocPrimary = ocData && (!on(Codex) || !codexData);
    for (Flag tool : {Codex, OpenCode}) {
        if (!on(tool) || (ocPrimary && tool == Codex))
            continue;
        unsigned start = count;
        for (const auto &session : v.sessions) {
            if (!visibleSession(session) || strcmp(session.tool, tool == Codex ? "codex" : "opencode"))
                continue;
            if (!v.demo && approval < 0 && !strcmp(session.state, "permission"))
                approval = int(count);
            if (tool == OpenCode && rankSession(session) > best) {
                best = rankSession(session);
                ocIndex = int(count);
            }
            auto &c = cards[count++];
            c.tool = tool;
            c.source = session.source;
            strcpy(c.id, session.id);
        }
        if (start == count)
            cards[count++] = {tool, tokn::Unknown, {}};
        if (old.tool == tool) {
            selected = start;
            for (unsigned i = start; i < count; i++)
                if (cards[i].source == old.source && !strcmp(cards[i].id, old.id))
                    selected = i;
        }
    }
    if (ocPrimary && cards[selected].source == tokn::Unknown)
        selected = unsigned(ocIndex);
}
void step(int direction) {
    if (count > 1) {
        selected = (selected + count + direction) % count;
        go(Activity);
    }
}
void input(lv_event_t *e) {
    bool hold = lv_event_get_code(e) == LV_EVENT_LONG_PRESSED;
    lv_point_t p{};
    lv_indev_get_point(lv_indev_get_act(), &p);
    lastUse = lv_tick_get();
    if (page == Welcome) {
        go(Overview);
        return;
    }
    if (notice && (page <= Activity || page == Clock || page == AutoClock) && p.y < 54 &&
        !(page <= Activity && approval >= 0 && p.x >= 260)) {
        notice = false;
        dirty = true;
        return;
    }
    if (page == About) {
        if (p.y >= 252)
            go(Desk);
        return;
    }
    if (page == Desk) {
        if (hold || p.y < 54)
            return;
        if (p.y >= 252) {
            go(Settings);
            return;
        }
        switch (((p.y - 54) / 66) * 2 + p.x / 240) {
        case 0:
            delayIndex = (delayIndex + 1) % 5;
            saveOption("idle", delayIndex);
            break;
        case 1:
            face = (face + 1) % 3;
            saveOption("face", face);
            break;
        case 2:
            alerts = !alerts;
            notice = false;
            saveOption("alerts", alerts);
            break;
        case 3:
            greet = !greet;
            saveOption("greet", greet);
            break;
        case 4:
            go(Clock);
            break;
        case 5:
            go(About);
            break;
        }
        dirty = true;
        return;
    }
    if (page == Network) {
        if (!hold && p.y >= 252) {
            action = UiAction::CancelDownload;
            go(Settings);
        } else if (!hold && !*pin && p.y >= 184 && p.y < 245)
            action = UiAction::Setup;
        else if (!hold && !*pin && p.y >= 117 && p.y < 177 && strcmp(info, "Offline"))
            action = UiAction::Download;
        return;
    }
    if (page == Confirm) {
        if (hold && p.y >= 252)
            action = UiAction::Reset;
        else
            go(Settings);
        return;
    }
    if (page == Clock || page == AutoClock) {
        go(Overview);
        return;
    }
    if (page <= Activity && p.y < 54 && (hold || (p.x >= 362 && approval < 0))) {
        go(Clock);
        return;
    }
    if (hold)
        return;
    if (page <= Activity && p.y < 54 && p.x >= 260 && approval >= 0) {
        selected = unsigned(approval);
        go(Activity);
        return;
    }
    if (page == Settings && p.y < 54) {
        go(p.x >= 240 ? Styles : Desk);
        return;
    }
    if (page == Styles) {
        if (p.y >= 252)
            go(Settings);
        else if (p.y >= 54) {
            style = Style(((p.y - 54) / 66) * 2 + p.x / 240);
#ifdef ARDUINO
            Preferences store;
            if (store.begin("tokn-ui", false)) {
                store.putUInt("style", style);
                store.end();
            }
#endif
            go(Overview);
        }
        return;
    }
    if (page == Setup) {
        if (p.y >= 252)
            action = UiAction::StopSetup;
        return;
    }
    if (page == Visibility) {
        if (p.y >= 252) {
            go(Settings);
            return;
        }
        if (p.y >= 54) {
            const Flag options[] = {PC, Laptop, Codex, OpenCode, Polza};
            int i = ((p.y - 54) / 66) * 2 + p.x / 240;
            if (i < 5)
                toggle(options[i]);
        }
        return;
    }
    if (p.y >= 252) {
        go(Page(p.x / 160));
        return;
    }
    if (page == Activity && !waiting && p.y >= 175) {
        if (p.x < 152)
            step(-1);
        else if (p.x >= 328)
            step(1);
        return;
    }
    if (page == Overview && !waiting && p.y >= 54) {
        if (ocIndex >= 0 && (ocPrimary || p.y >= 178) && p.y < 214) {
            selected = unsigned(ocIndex);
            go(Activity);
            return;
        }
        const int top = on(Codex) ? 178 : 54;
        Flag target = p.y < top ? Codex : OpenCode;
        if (target == OpenCode && p.y >= top + (on(Codex) ? 36 : 54))
            return;
        for (unsigned i = 0; i < count; i++)
            if (cards[i].tool == target) {
                selected = i;
                go(Activity);
                break;
            }
        return;
    }
    if (page != Settings || p.y < 54)
        return;
    switch (((p.y - 54) / 66) * 2 + p.x / 240) {
    case 0:
        go(Visibility);
        break;
    case 1:
        toggle(English);
        break;
    case 2:
        if (!paired)
            action = UiAction::Setup;
        else
            go(Network);
        break;
    case 3:
        action = UiAction::Calibrate;
        go(Overview);
        break;
    case 4:
        toggle(Auto);
        break;
    case 5:
        go(Confirm);
        break;
    }
}
lv_obj_t *block(int x, int y, int w, int h, unsigned color, int radius = 0) {
    auto *o = lv_obj_create(lv_scr_act());
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    if (radius)
        lv_obj_set_style_radius(o, radius, 0);
    return o;
}
lv_obj_t *text(int x, int y, int w, const char *s, unsigned color = paper,
               const lv_font_t *font = &golos19, lv_text_align_t align = LV_TEXT_ALIGN_LEFT) {
    auto *o = lv_label_create(lv_scr_act());
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    if ((style == Terminal || style == Bars) && font == &golos19 && page <= Activity)
        font = &plex18;
    lv_obj_set_style_text_font(o, font, 0);
    lv_obj_set_style_text_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(o, align, 0);
    lv_label_set_long_mode(o, LV_LABEL_LONG_CLIP);
    lv_obj_set_size(o, w, font->line_height);
    lv_obj_set_pos(o, x, y);
    lv_label_set_text(o, s);
    return o;
}
void button(int x, int y, int w, const char *s, bool active = false, unsigned ink = paper) {
    block(x, y, w, 56, active ? mint : tile, style == Classic || style == Rings ? 10 : 0);
    text(x + 2, y + 15, w - 4, s, active ? bg : ink, &golos19, LV_TEXT_ALIGN_CENTER);
}
void option(int n, const char *s, bool active = false, unsigned ink = paper) {
    button(10 + 240 * (n % 2), 59 + 66 * (n / 2), 220, s, active, ink);
}
void title(const char *s) { text(16, 10, 448, s, paper, &golos24); }
const char *state(const char *s) {
    if (!strcmp(s, "running"))
        return tr("В работе", "Running");
    if (!strcmp(s, "permission"))
        return tr("Ждёт доступа", "Permission");
    if (!strcmp(s, "error"))
        return tr("Ошибка", "Error");
    return tr("Ожидание", "Idle");
}

void header(const tokn::View &v) {
    int x = 16;
    for (int i = 0; i < 2; ++i) {
        if (!on(i ? Laptop : PC))
            continue;
        block(x, 21, 11, 11, v.sources[i].online ? mint : 0x627181, 6);
        text(x + 18, 13, 104, i ? tr("Ноутбук", "Laptop") : tr("ПК", "Desktop"), muted);
        x += 126;
    }
    if (x == 16)
        text(16, 12, 120, "TOKN", mint);
    if (approval >= 0 && !v.demo) {
        block(263, 4, 201, 42, 0xffb358, 7);
        text(263, 12, 201, tr("!  Нужен ответ", "!  Approval"), 0x141414, &golos19,
             LV_TEXT_ALIGN_CENTER);
    } else {
        text(256, 13, 100,
             v.demo      ? tr("Демо", "Demo")
             : v.waiting ? tr("Нет связи", "Offline")
                         : "Live",
             v.demo ? gold : mint, &golos19, LV_TEXT_ALIGN_RIGHT);
        block(366, 4, 102, 42, tile, 8);
        text(366, 13, 102, tr("Часы", "Clock"), mint, &golos19, LV_TEXT_ALIGN_CENTER);
    }
    block(16, 50, 448, 1, tile);
}
uint64_t minutesLeft(const tokn::Quota &q) { return q.resetIn / 60 + (q.resetIn % 60 != 0); }

// A single drawing object keeps the dot matrix and segmented bars off the LVGL heap.
void drawMeter(lv_event_t *event) {
    auto *obj = lv_event_get_target(event);
    auto *ctx = lv_event_get_draw_ctx(event);
    lv_area_t area;
    lv_obj_get_coords(obj, &area);
    unsigned encoded = uintptr_t(lv_event_get_user_data(event));
    int value = encoded & 127;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = style == Dots ? LV_RADIUS_CIRCLE : 0;
    auto pixel = [&](int x, int y, int w, int h, unsigned color) {
        lv_area_t r;
        lv_area_set(&r, area.x1 + x, area.y1 + y, area.x1 + x + w - 1, area.y1 + y + h - 1);
        d.bg_color = lv_color_hex(color);
        lv_draw_rect(ctx, &d, &r);
    };
    if (style == Bars) {
        for (int i = 0; i < 50; ++i)
            pixel(i * 6, 0, 5, 16, i * 2 < value ? (encoded & 128 ? blue : gold) : tile);
    } else {
        static constexpr unsigned digits[] = {
            0b111101101101111, 0b010110010010111, 0b111001111100111, 0b111001111001111,
            0b101101111001001, 0b111100111001111, 0b111100111101111, 0b111001001001001,
            0b111101111101111, 0b111101111001111};
        for (int n = 0; n < 3; ++n) {
            unsigned mask = digits[value % 10];
            for (int bit = 0; bit < 15; ++bit)
                pixel(72 - n * 36 + (bit % 3) * 9, (bit / 3) * 9, 8, 8,
                      mask & (1u << (14 - bit)) ? paper : tile);
            value /= 10;
            if (!value)
                break;
        }
    }
}
void meter(int x, int y, int value, bool week) {
    auto *o = block(x, y, style == Dots ? 100 : 300, style == Dots ? 45 : 16, bg);
    lv_obj_add_event_cb(o, drawMeter, LV_EVENT_DRAW_MAIN,
                        reinterpret_cast<void *>(uintptr_t(value + (week ? 128 : 0))));
}
void ring(bool week, int value) {
    int r = week ? 48 : 64;
    auto *o = lv_arc_create(lv_scr_act());
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(o, 91 - r, 116 - r);
    lv_obj_set_size(o, r * 2, r * 2);
    lv_arc_set_rotation(o, 135);
    lv_arc_set_bg_angles(o, 0, 270);
    for (auto part : {LV_PART_MAIN, LV_PART_INDICATOR}) {
        lv_obj_set_style_arc_width(o, 11, part);
        lv_obj_set_style_arc_rounded(o, true, part);
        lv_obj_set_style_arc_color(o,
                                   lv_color_hex(part == LV_PART_MAIN ? tile
                                                : week               ? mint
                                                                     : gold),
                                   part);
    }
    lv_arc_set_range(o, 0, 100);
    lv_arc_set_value(o, value);
}

void quota(const tokn::View &v, int x, bool week) {
    const tokn::Quota *q = nullptr;
    for (const auto &r : v.quotas)
        if (!strcmp(r.provider, "codex") && r.window == (week ? 604800 : 18000) && r.visible) {
            q = &r;
            break;
        }
    char val[24] = "--", timer[64] = "";
    const char *label = week ? tr("Неделя", "Week") : tr("5 часов", "5 hours");
    int value = q ? int(q->remaining + 0.5) : 0;
    if (q) {
        snprintf(val, sizeof val, "%d%%%s", value, q->stale ? "*" : "");
        unsigned m = unsigned(minutesLeft(*q));
        if (m >= 1440)
            snprintf(timer, sizeof timer, tr("Сброс %uд %02u:%02u", "Reset %ud %02u:%02u"),
                     m / 1440, m / 60 % 24, m % 60);
        else
            snprintf(timer, sizeof timer, tr("Сброс %uч %02uм", "Reset %uh %02um"), m / 60, m % 60);
    }
    const bool warn = q && !q->stale && value <= 20;
    const unsigned ink = value <= 5 ? (style == Light ? 0x990020 : 0xff627a)
                       : value <= 10 ? (style == Light ? 0xb03800 : 0xff944d)
                                     : (style == Light ? 0x925300 : 0xffd166);
    int y = week ? 118 : 54;
    if (style == Bars || style == Dots || style == Rings) {
        if (style == Rings) {
            ring(week, value);
            if (week)
                text(49, 102, 84, "Codex", paper, &golos19, LV_TEXT_ALIGN_CENTER);
            text(179, y, 159, label, week ? mint : gold);
            text(329, y, 135, val, warn ? ink : paper, &golos24, LV_TEXT_ALIGN_RIGHT);
            text(179, y + 28, 285, timer, muted);
        } else if (style == Dots) {
            if (q) {
                meter(16, y + 5, value, week);
                text(122, y + 15, 55, q->stale ? "%*" : "%", warn ? ink : paper, &golos24);
            } else
                text(60, y + 5, 84, val, warn ? ink : paper, &golos36);
            text(181, y, 282,
                 week ? tr("Codex / Неделя", "Codex / Week")
                      : tr("Codex / 5 часов", "Codex / 5 hours"),
                 paper);
            text(181, y + 27, 282, timer, muted);
        } else {
            text(16, y, 222,
                 week ? tr("Codex / Неделя", "Codex / Week")
                      : tr("Codex / 5 часов", "Codex / 5 hours"));
            text(231, y, 233, timer, muted, &golos19, LV_TEXT_ALIGN_RIGHT);
            text(16, y + 23, 128, val, warn ? ink : week ? blue : gold, &golos24);
            meter(164, y + 31, value, week);
        }
        return;
    }
    if (style == Terminal) {
        int row = week ? 142 : 108;
        text(16, row, 122, week ? tr("  Неделя", "  Week") : tr("  5 часов", "  5 hours"), muted);
        text(142, row, 92, val, warn ? ink : gold);
        text(236, row, 228, timer, blue, &golos19, LV_TEXT_ALIGN_RIGHT);
        return;
    }
    text(x, 79, 128, val, warn ? ink : paper, &golos36);
    text(x + 121, 92, 93, label, muted, &golos19, LV_TEXT_ALIGN_RIGHT);
    block(x, 125, 214, 6, tile, 3);
    if (q && value)
        block(x, 125, (value * 214 + 50) / 100, 6, warn ? ink : week ? blue : mint, 3);
    text(x, 137, 214, timer, muted);
}
const char *connection() { return !strcmp(info, "Offline") ? tr("Нет сети", "Offline") : info; }
void formatTokens(char *out, size_t capacity, uint64_t n) {
    if (n < 1000) {
        snprintf(out, capacity, "%llu", (unsigned long long)n);
        return;
    }
    const char *unit = "KMBT";
    double amount = n / 1000.;
    while (amount >= 999.95 && unit[1]) {
        amount /= 1000.;
        ++unit;
    }
    snprintf(out, capacity, "%.1f%c", amount, *unit);
    if (!on(English)) {
        char *point = strchr(out, '.');
        if (point)
            *point = ',';
    }
}

void showDuration(lv_obj_t *label, uint64_t seconds) {
    char value[32];
    snprintf(value, sizeof value, "~%02llu:%02u:%02u", (unsigned long long)(seconds / 3600),
             unsigned(seconds / 60 % 60), unsigned(seconds % 60));
    lv_label_set_text(label, value);
    lastSeconds = seconds;
}

// Fixed Moscow civil time. Keep transport and quota timestamps in UTC.
bool moscow(uint64_t utc, tm &local) {
    if (!utc)
        return false;
    time_t seconds = time_t(utc + 3 * 3600);
    return gmtime_r(&seconds, &local) != nullptr;
}

void digit(int x, unsigned value) {
    // Seven rounded strokes, starting at the top and moving clockwise.
    static const unsigned masks[] = {63, 6, 91, 79, 102, 109, 125, 7, 127, 111};
    static const int strokes[][4] = {
        {11, 0, 60, 13}, {69, 11, 13, 51}, {69, 71, 13, 51}, {11, 120, 60, 13},
        {0, 71, 13, 51}, {0, 11, 13, 51}, {11, 60, 60, 13}};
    for (unsigned i = 0; i < 7; ++i) {
        const auto &s = strokes[i];
        if (masks[value] & (1u << i))
            block(x + s[0], 76 + s[1], s[2], s[3], paper, 6);
    }
}

#include "clock_faces.inc"

void deskClock(const tokn::View &v) {
    static const char *days[] = {"Воскресенье", "Понедельник", "Вторник", "Среда",
                                  "Четверг", "Пятница", "Суббота"};
    static const char *months[] = {"января", "февраля", "марта", "апреля", "мая", "июня",
                                    "июля", "августа", "сентября", "октября", "ноября", "декабря"};
    static const char *daysEn[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday",
                                   "Friday", "Saturday"};
    static const char *monthsEn[] = {"January", "February", "March", "April", "May", "June",
                                     "July", "August", "September", "October", "November", "December"};
    text(0, 22, 480, tr("МОСКВА", "MOSCOW"), mint, &golos19, LV_TEXT_ALIGN_CENTER);
    tm t{};
    if (moscow(v.clockUtc, t)) {
        if (face)
            alternateFace(face, t);
        else {
            digit(36, t.tm_hour / 10);
            digit(134, t.tm_hour % 10);
            digit(264, t.tm_min / 10);
            digit(362, t.tm_min % 10);
            block(232, 110, 16, 16, mint, 8);
            block(232, 159, 16, 16, mint, 8);
        }
        char date[96];
        snprintf(date, sizeof date, "%s, %d %s", tr(days[t.tm_wday], daysEn[t.tm_wday]),
                 t.tm_mday, tr(months[t.tm_mon], monthsEn[t.tm_mon]));
        text(0, 232, 480, date, paper, &golos24, LV_TEXT_ALIGN_CENTER);
    } else {
        text(0, 116, 480, tr("Синхронизация часов", "Syncing clock"), paper, &golos24,
             LV_TEXT_ALIGN_CENTER);
        text(0, 162, 480, tr("Нужен Wi-Fi с интернетом", "Connect Wi-Fi to the internet"),
             muted, &golos19, LV_TEXT_ALIGN_CENTER);
    }
    text(0, 281, 480, tr("Коснитесь для возврата", "Tap to return"), muted, &golos19,
         LV_TEXT_ALIGN_CENTER);
}

void dashboard(const tokn::View &v) {
    header(v);
    if (v.waiting) {
        text(16, 86, 448, tr("Ждём данные", "Waiting for data"), paper, &golos24);
        text(16, 126, 448, connection(), muted);
        char clock[32];
        tm t{};
        if (moscow(v.clockUtc, t))
            snprintf(clock, sizeof clock, "%02d:%02d %s", t.tm_hour, t.tm_min, tr("МСК", "MSK"));
        else
            snprintf(clock, sizeof clock, "%s", tr("Синхронизация часов", "Syncing clock"));
        text(16, 159, 448, clock, mint);
        for (int i = 0; i < 2; ++i) {
            if (!on(i ? Laptop : PC) || !v.sources[i].seq)
                continue;
            char age[48];
            snprintf(age, sizeof age, "%s   %llus",
                     i ? tr("Ноутбук", "Laptop") : tr("ПК", "Desktop"),
                     (unsigned long long)(v.sources[i].ageMs / 1000));
            text(16 + i * 230, 204, 217, age, muted);
        }
        return;
    }
    if (page == Activity) {
        if (!count) {
            text(16, 112, 448, tr("Включите Codex или OpenCode", "Enable Codex or OpenCode"),
                 muted);
            return;
        }
        const Card &card = cards[selected];
        const auto *name = card.tool == Codex ? "Codex" : "OpenCode";
        text(16, 60, 172, name, card.tool == Codex ? mint : blue, &golos24);
        const tokn::Session *item = nullptr;
        for (const auto &s : v.sessions)
            if (s.source == card.source && !strcmp(s.id, card.id) &&
                !strcmp(s.tool, card.tool == Codex ? "codex" : "opencode")) {
                item = &s;
                break;
            }
        if (item) {
            const bool needsReply = !strcmp(item->state, "permission");
            const char *status =
                !strcmp(item->state, "idle") ? tr("Неактивна", "Idle") : state(item->state);
            if (needsReply)
                block(250, 58, 214, 36, 0xffb358, 5);
            text(250, 63, 206, status,
                 needsReply       ? 0x141414
                 : item->active() ? mint
                                  : muted,
                 &golos19, needsReply ? LV_TEXT_ALIGN_CENTER : LV_TEXT_ALIGN_RIGHT);
            const char *model = !strcmp(item->model, "gpt")    ? "GPT"
                                : !strcmp(item->model, "qwen") ? "Qwen"
                                : !strcmp(item->model, "unknown") || !*item->model
                                    ? tr("Модель не указана", "Model unavailable")
                                    : item->model;
            auto *modelLabel = text(16, 93, 448, model, paper, &golos24);
            lv_label_set_long_mode(modelLabel, LV_LABEL_LONG_SCROLL_CIRCULAR);
            const char *src = item->source == tokn::Desktop
                                  ? (on(PC) ? tr("ПК", "Desktop") : "")
                                  : (on(Laptop) ? tr("Ноутбук", "Laptop") : "");
            char details[96], amount[32];
            const size_t len = strlen(item->id);
            snprintf(details, sizeof details, "%s%s#%s", src, *src ? "  " : "",
                     item->id + (len > 6 ? len - 6 : 0));
            text(16, 135, 192, details, muted, &plex18);
            if (item->hasTokens) {
                formatTokens(amount, sizeof amount, item->tokens);
                snprintf(details, sizeof details, "%s %s", amount, tr("ток.", "tok"));
                text(206, 135, 136, details, blue, &golos19, LV_TEXT_ALIGN_CENTER);
            }
            if (item->timed) {
                auto *label = text(345, 135, 119, "", muted, &plex18, LV_TEXT_ALIGN_RIGHT);
                sessionStartMs = item->startMs;
                showDuration(label, ((item->active() ? v.nowMs : item->endMs) - sessionStartMs) / 1000);
                if (item->active())
                    durationLabel = label;
            }
        } else
            text(16, 109, 448, tr("Нет активных сессий", "No active sessions"), muted);
        char pos[24];
        snprintf(pos, sizeof pos, "%u / %u", selected + 1, count);
        text(154, 198, 172, pos, muted, &golos19, LV_TEXT_ALIGN_CENTER);
        if (count > 1) {
            button(8, 183, 144, tr("<   Назад", "<   Prev"));
            button(328, 183, 144, tr("Далее   >", "Next   >"));
        }
        return;
    }
    const tokn::Session *oc = nullptr;
    if (ocIndex >= 0) {
        const auto &card = cards[ocIndex];
        for (const auto &s : v.sessions)
            if (s.source == card.source && !strcmp(s.tool, "opencode") && !strcmp(s.id, card.id))
                oc = &s;
    }
    int y = 66;
    if (ocPrimary && oc) {
        text(16, 64, 190, "OpenCode", mint, &golos24);
        text(210, 68, 254, state(oc->state), gold, &golos19, LV_TEXT_ALIGN_RIGHT);
        const char *name = !strcmp(oc->model, "qwen") ? "Qwen" :
                           !strcmp(oc->model, "unknown") || !*oc->model ?
                               tr("Модель не указана", "Model unavailable") : oc->model;
        auto *label = text(16, 109, 448, name, paper, &golos24);
        lv_label_set_long_mode(label, LV_LABEL_LONG_SCROLL_CIRCULAR);
        text(16, 160, 190, oc->source == tokn::Desktop ? tr("ПК", "Desktop") :
             tr("Ноутбук", "Laptop"), muted);
        if (oc->hasTokens) {
            char amount[32], details[64];
            formatTokens(amount, sizeof amount, oc->tokens);
            snprintf(details, sizeof details, "%s %s", amount, tr("ток.", "tok"));
            text(206, 160, 258, details, blue, &golos19, LV_TEXT_ALIGN_RIGHT);
        }
        block(16, 201, 448, 1, tile);
        y = 215;
    } else if (on(Codex)) {
        if (style == Classic || style == Light)
            text(16, 52, 448, tr("Codex   /   Осталось", "Codex   /   Remaining"), mint);
        if (style == Terminal) {
            text(16, 54, 448, "tokn:~$ status", mint);
            text(16, 81, 448, tr("  Codex / Осталось", "  Codex / Remaining"), paper);
        }
        quota(v, 16, false);
        quota(v, 250, true);
        y = 181;
    }
    if (on(OpenCode) && !ocPrimary) {
        const char *status = oc ? oc->state : nullptr;
        text(16, y, 150, style == Terminal ? "  OpenCode" : "OpenCode");
        text(170, y, 294, status ? state(status) : tr("Нет сессий", "No sessions"),
             status ? gold : muted, &golos19, LV_TEXT_ALIGN_RIGHT);
        y += on(Codex) ? 34 : 54;
    }
    if (on(Polza) && (!ocPrimary || v.balances.count)) {
        char money[64] = "--";
        for (const auto &b : v.balances)
            if (!strcmp(b.provider, "polza")) {
                snprintf(money, sizeof money, "%.2f %s%s", b.kopecks / 100., tr("руб.", "RUB"),
                         b.stale ? "*" : "");
                break;
            }
        text(16, y, 140, style == Terminal ? "[$] Polza.ai" : "Polza.ai");
        text(144, y, 320, money, blue, &golos19, LV_TEXT_ALIGN_RIGHT);
    }
    if (!(flags & (Codex | OpenCode | Polza)))
        text(16, 112, 448, tr("Выберите данные в настройках", "Choose data in Settings"), muted);
}
void qr(int x, const char *label, const char *value, const char *fallback) {
    text(x, 3, 240, label, paper, &golos19, LV_TEXT_ALIGN_CENTER);
    block(x + 24, 33, 192, 192, 0xffffff);
    auto *code = lv_qrcode_create(lv_scr_act(), 144, lv_color_black(), lv_color_white());
    lv_obj_clear_flag(code, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(code, x + 48, 57);
    if (lv_qrcode_update(code, value, strlen(value)) != LV_RES_OK) {
        lv_obj_del(code);
        text(x + 24, 111, 192, tr("Введите вручную", "Enter manually"), bg, &golos19,
             LV_TEXT_ALIGN_CENTER);
    }
    text(x, 226, 240, fallback, mint, &golos19, LV_TEXT_ALIGN_CENTER);
}
#include "device_info.inc"

void buildPage(const tokn::View &v);
void build(const tokn::View &v) {
    if (page == Welcome) {
        durationLabel = nullptr;
        lv_obj_clean(lv_scr_act());
        applyPalette();
        text(0, 68, 480, "T O K N", mint, &golos36, LV_TEXT_ALIGN_CENTER);
        block(205, 132, 70, 4, mint, 2);
        text(0, 166, 480, "Женя, с наступающим!", paper, &golos24, LV_TEXT_ALIGN_CENTER);
        return;
    }
    buildPage(v);
    if (notice && (page <= Activity || page == Clock || page == AutoClock)) {
        const bool compact = page <= Activity && approval >= 0;
        constexpr int inset = 16;
        const int width = (compact ? 264 : 480) - 2 * inset;
        const char *brief = failed ? tr("Ошибка", "Error") : tr("Работа завершена", "Task ended");
        block(0, 0, compact ? 260 : 480, 52, bg);
        block(inset, 3, width, 48, failed ? gold : mint, 10);
        text(inset + 12, 14, width - 24, compact ? brief : noticeLine, bg, &golos19,
             LV_TEXT_ALIGN_CENTER);
    }
}
void buildPage(const tokn::View &v) {
    durationLabel = nullptr;
    lv_obj_clean(lv_scr_act());
    applyPalette();
    if (page == Clock || page == AutoClock) {
        deskClock(v);
        return;
    }
    if (page == About) {
        deviceInfo(v);
        return;
    }
    if (page == Desk) {
        title(tr("Часы и оповещения", "Clock and alerts"));
        char idle[64];
        if (delays[delayIndex])
            snprintf(idle, sizeof idle, tr("Пауза  %u мин", "Idle  %u min"), delays[delayIndex]);
        else
            snprintf(idle, sizeof idle, "%s", tr("Пауза  Выкл", "Idle  Off"));
        option(0, idle);
        option(1, face == 0 ? tr("Цифровые", "Digital") :
                  face == 1 ? tr("Минимализм", "Minimal") : tr("Стрелки", "Analog"));
        option(2, tr("Уведомления", "Alerts"), alerts);
        option(3, tr("Приветствие", "Greeting"), greet);
        option(4, tr("Открыть часы", "Show clock"));
        option(5, tr("Об устройстве", "About device"));
        button(10, 257, 460, tr("Назад", "Back"));
        return;
    }
    if (page == Styles) {
        title(tr("Оформление", "Appearance"));
        const char *names[] = {tr("Основной", "Default"),     tr("A   Светлый", "A   Light"),
                               tr("B   Шкалы", "B   Bars"),   tr("C   Матрица", "C   Matrix"),
                               tr("D   Кольца", "D   Rings"), "E   CLI"};
        for (int i = 0; i < StyleCount; i++)
            option(i, names[i], i == style);
        button(10, 257, 460, tr("Назад", "Back"));
        return;
    }
    if (page == Visibility) {
        title(tr("Показывать на экране", "Show on screen"));
        option(0, tr("ПК", "Desktop"), on(PC));
        option(1, tr("Ноутбук", "Laptop"), on(Laptop));
        option(2, "Codex", on(Codex));
        option(3, "OpenCode", on(OpenCode));
        option(4, "Polza.ai", on(Polza));
        button(10, 257, 460, tr("Готово", "Done"));
        return;
    }
    if (page == Confirm) {
        title(tr("Сброс настроек", "Reset settings"));
        text(16, 82, 450,
             tr("Удалить сеть, ключи и калибровку?", "Erase Wi-Fi, keys and calibration?"));
        text(16, 145, 450, tr("Коснитесь здесь для отмены", "Tap here to cancel"), mint);
        button(10, 257, 460, tr("Удерживайте для сброса", "Hold to reset"), false, gold);
        return;
    }
    if (page == Setup) {
        // A temporary hex passphrase, never the owner's network credentials.
        char wifi[80];
        snprintf(wifi, sizeof wifi, "WIFI:T:WPA;S:TOKN-Setup;P:%s;;", password);
        qr(0, "1   TOKN-Setup", wifi, password);
        qr(240, tr("2   Настройка", "2   Setup"), "http://192.168.4.1/", "192.168.4.1");
        button(10, 257, 460, tr("Закрыть точку доступа", "Stop access point"));
        return;
    }
    if (page == Network) {
        title("Wi-Fi");
        text(16, 65, 448, connection(), mint, &golos24);
        if (*pin) {
            text(16, 110, 448, "http://tokn.local/", paper, &golos24);
            text(16, 150, 448, pin, mint, &golos36);
            text(16, 207, 448, tr("Один ключ за 2 минуты", "One key within 2 minutes"), muted);
        } else {
            if (!strcmp(info, "Offline"))
                text(16, 128, 448, tr("Проверьте сеть 2,4 ГГц", "Check your 2.4 GHz network"));
            else
                button(10, 118, 460, tr("Получить ключ", "Download key"), true);
            button(10, 187, 460, tr("Изменить сеть", "Change network"));
        }
        button(10, 257, 460, tr("Назад", "Back"));
        return;
    }
    if (page == Settings) {
        block(10, 4, 220, 48, tile, 6);
        text(10, 14, 220, tr("Часы и оповещения", "Clock and alerts"), mint, &golos19, LV_TEXT_ALIGN_CENTER);
        block(250, 4, 220, 48, tile, 6);
        text(250, 14, 220, tr("Оформление", "Appearance"), mint, &golos19, LV_TEXT_ALIGN_CENTER);
        option(0, tr("Что показывать", "Show / hide"));
        option(1, tr("Язык   /   English", "Language   /   Рус"));
        option(2, paired ? (!strcmp(info, "Offline") ? tr("Wi-Fi   Нет сети", "Wi-Fi   Offline")
                                                     : tr("Wi-Fi   В сети", "Wi-Fi   Online"))
                  : !strcmp(info, "AP error") ? tr("Wi-Fi   Ошибка", "Wi-Fi   Error")
                                              : "Wi-Fi");
        option(3, tr("Калибровка", "Calibrate"));
        option(4, on(Auto) ? tr("Авто   Вкл", "Auto   On") : tr("Авто   Выкл", "Auto   Off"),
               on(Auto));
        option(5, tr("Сброс", "Reset"), false, gold);
    } else
        dashboard(v);
    if (unavailable) {
        button(8, 257, 464, tr("Коснитесь для калибровки", "Tap to calibrate"), true);
        return;
    }
    button(8, 257, 144, tr("Обзор", "Overview"), page == Overview);
    button(168, 257, 144, tr("Модели", "Models"), page == Activity);
    button(328, 257, 144, tr("Настройки", "Settings"), page == Settings);
}
} // namespace
bool englishUI() { return on(English); }
void initUI() {
#ifdef ARDUINO
    Preferences store;
    if (store.begin("tokn-ui", true)) {
        face = store.getUInt("face", 0) % 3;
        delayIndex = store.getUInt("idle", 1) % 5;
        alerts = store.getUInt("alerts", 1);
        greet = store.getUInt("greet", 1);
        flags = store.getUInt("options", defaults);
        unsigned savedStyle = store.getUInt("style", Classic);
        if (savedStyle < StyleCount)
            style = Style(savedStyle);
        store.end();
    }
#endif
    showGreeting = greet;
}
void resetUI() {
#ifdef ARDUINO
    Preferences store;
    if (store.begin("tokn-ui", false)) {
        store.clear();
        store.end();
    }
#endif
    style = Classic;
    flags = defaults;
    face = 0;
    delayIndex = 1;
    alerts = greet = true;
    notice = false;
    dirty = true;
}
void touchAvailable(bool ready) {
    if (unavailable != !ready) {
        unavailable = !ready;
        dirty = true;
    }
}
UiAction takeAction() {
    auto a = action;
    action = UiAction::None;
    return a;
}
void serviceDisplay(bool configured, const char *pass, const char *status, const char *code) {
    if (strcmp(pin, code)) {
        snprintf(pin, sizeof pin, "%s", code);
        dirty = true;
    }
    if (paired != configured || strcmp(info, status) || strcmp(password, pass))
        dirty = true;
    paired = configured;
    snprintf(info, sizeof info, "%s", status);
    snprintf(password, sizeof password, "%s", pass);
    if (*pass && page != Setup)
        go(Setup);
    if (!*pass && page == Setup)
        go(Settings);
}
void updateDisplay(const tokn::View &v) {
    if (!started) {
        started = true;
        auto *root = lv_scr_act();
        lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_bg_color(root, lv_color_hex(bg), 0);
        lv_obj_add_event_cb(root, input, LV_EVENT_SHORT_CLICKED, nullptr);
        lv_obj_add_event_cb(root, input, LV_EVENT_LONG_PRESSED, nullptr);
        lastUse = lv_tick_get();
        go(showGreeting ? Welcome : Overview);
        if (showGreeting) {
            greet = showGreeting = false;
            saveOption("greet", 0);
        }
    }
    if (page == Welcome && lv_tick_elaps(changed) >= 4500)
        go(Overview);
    updateDesk(v);
    if (page == Confirm && lv_tick_elaps(changed) > 10000)
        go(Settings);
    if (on(Auto) && page <= Activity && !v.waiting && lv_tick_elaps(changed) >= 12000) {
        if (page == Overview && count) {
            selected = 0;
            go(Activity);
        } else if (page == Activity && selected + 1 < count)
            step(1);
        else
            go(Overview);
    }
    static tokn::View last{};
    if (page == About && last.nowMs / 5000 != v.nowMs / 5000)
        dirty = true;
    if ((page == Clock || page == AutoClock) && last.clockUtc / 60 != v.clockUtc / 60)
        dirty = true;

    if (page <= Activity &&
        (last.demo != v.demo || last.waiting != v.waiting ||
         (v.waiting && (last.utc / 60 != v.utc / 60 ||
                        last.sources[0].ageMs / 1000 != v.sources[0].ageMs / 1000 ||
                        last.sources[1].ageMs / 1000 != v.sources[1].ageMs / 1000)) ||
         last.sources[0].online != v.sources[0].online ||
         last.sources[1].online != v.sources[1].online ||
         memcmp(&last.sessions, &v.sessions, sizeof v.sessions) ||
         memcmp(&last.balances, &v.balances, sizeof v.balances)))
        dirty = true;
    if (page <= Activity) {

        if (last.quotas.count != v.quotas.count)
            dirty = true;
        for (size_t i = 0; i < v.quotas.count; i++) {
            const auto &q = v.quotas.items[i], &before = last.quotas.items[i];
            if (q.visible != before.visible || q.remaining != before.remaining ||
                minutesLeft(q) != minutesLeft(before) || q.window != before.window ||
                q.stale != before.stale || strcmp(q.provider, before.provider))
                dirty = true;
        }
    }
    if (dirty) {
        last = v;
        syncCards(v);
        if (focusActive) {
            focusActive = false;
            for (const auto &s : v.sessions) {
                if (!visibleSession(s) || !s.active())
                    continue;
                for (unsigned i = 0; i < count; ++i)
                    if (cards[i].source == s.source && !strcmp(cards[i].id, s.id) &&
                        cards[i].tool == (!strcmp(s.tool, "codex") ? Codex : OpenCode))
                        selected = i;
                if (!strcmp(s.state, "permission"))
                    break;
            }
        }
        build(v);
        dirty = false;
    } else if (durationLabel && v.nowMs >= sessionStartMs) {
        const auto seconds = (v.nowMs - sessionStartMs) / 1000;
        if (seconds != lastSeconds)
            showDuration(durationLabel, seconds);
    }
}
