#include "display.h"
#include "core/receiver.h"
#include <cstdio>
#include <initializer_list>
#include <cstring>
#ifdef ARDUINO
#include <Preferences.h>
#endif

LV_FONT_DECLARE(golos19)
LV_FONT_DECLARE(golos24)
LV_FONT_DECLARE(golos36)
namespace {
enum Page { Overview, Activity, Settings, Visibility, Confirm, Setup, Network };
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
constexpr unsigned bg = 0x0b141f, paper = 0xf5f8ff, muted = 0xadc2d4, tile = 0x203348,
                   mint = 0x69e5ce, gold = 0xffc26e, blue = 0x95bdff;

bool on(Flag bit) { return flags & bit; }
const char *tr(const char *ru, const char *en) { return on(English) ? en : ru; }
void go(Page next) {
    page = next;
    changed = lv_tick_get();
    dirty = true;
}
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
bool waiting;
void syncCards(const tokn::View &v) {
    Card old = cards[selected];
    count = selected = 0;
    waiting = v.waiting;
    for (Flag tool : {Codex, OpenCode}) {
        if (!on(tool))
            continue;
        unsigned start = count;
        for (const auto &session : v.sessions) {
            if (strcmp(session.tool, tool == Codex ? "codex" : "opencode"))
                continue;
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
    if (hold)
        return;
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
        const int top = on(Codex) ? 165 : 54;
        Flag target = p.y < top ? Codex : OpenCode;
        if (target == OpenCode && p.y >= top + (on(Codex) ? 40 : 54))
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
void text(int x, int y, int w, const char *s, unsigned color = paper,
          const lv_font_t *font = &golos19, lv_text_align_t align = LV_TEXT_ALIGN_LEFT) {
    auto *o = lv_label_create(lv_scr_act());
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_text_font(o, font, 0);
    lv_obj_set_style_text_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(o, align, 0);
    lv_label_set_long_mode(o, LV_LABEL_LONG_CLIP);
    lv_obj_set_size(o, w, font->line_height);
    lv_obj_set_pos(o, x, y);
    lv_label_set_text(o, s);
}
void button(int x, int y, int w, const char *s, bool active = false, unsigned ink = paper) {
    block(x, y, w, 56, active ? mint : tile, 10);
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
    text(265, 13, 198,
         v.demo      ? tr("Демо", "Demo")
         : v.waiting ? tr("Нет связи", "Offline")
                     : "Live",
         v.demo ? gold : mint, &golos19, LV_TEXT_ALIGN_RIGHT);
    block(16, 50, 448, 1, tile);
}
void quota(const tokn::View &v, int x, bool week) {
    const tokn::Quota *q = nullptr;
    for (const auto &r : v.quotas)
        if (!strcmp(r.provider, "codex") && r.window == (week ? 604800 : 18000) && r.visible) {
            q = &r;
            break;
        }
    char val[24] = "--";
    if (q)
        snprintf(val, sizeof val, "%.0f%%%s", q->remaining, q->stale ? "*" : "");
    text(x, 98, 126, val, paper, &golos36);
    text(x + 118, 112, 96, week ? tr("Неделя", "Week") : tr("5 часов", "5 hours"), muted, &golos19,
         LV_TEXT_ALIGN_RIGHT);
    block(x, 147, 214, 9, tile, 4);
    if (q && q->remaining > 0) {
        int width = int(q->remaining * 2.14 + 0.5);
        block(x, 147, width < 1 ? 1 : width, 9, week ? blue : mint, 4);
    }
}
const char *connection() { return !strcmp(info, "Offline") ? tr("Нет сети", "Offline") : info; }
void dashboard(const tokn::View &v) {
    header(v);
    if (v.waiting) {
        text(16, 86, 448, tr("Ждём данные", "Waiting for data"), paper, &golos24);
        text(16, 126, 448, connection(), muted);
        char clock[32];
        snprintf(clock, sizeof clock, "%02u:%02u UTC", unsigned(v.utc / 3600 % 24),
                 unsigned(v.utc / 60 % 60));
        text(16, 159, 448, v.utc ? clock : tr("Синхронизация часов", "Syncing clock"), mint);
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
            if (s.source == card.source && !strcmp(s.id, card.id)) {
                item = &s;
                break;
            }
        if (item) {
            text(192, 65, 272, state(item->state), !strcmp(item->state, "running") ? mint : gold,
                 &golos19, LV_TEXT_ALIGN_RIGHT);
            const char *model = !strcmp(item->model, "gpt")    ? "GPT"
                                : !strcmp(item->model, "qwen") ? "Qwen"
                                                               : item->model;
            text(16, 98, 448, *model ? model : tr("Модель неизвестна", "Unknown model"), paper,
                 &golos24);
            const char *src = item->source == tokn::Desktop
                                  ? (on(PC) ? tr("ПК", "Desktop") : "")
                                  : (on(Laptop) ? tr("Ноутбук", "Laptop") : "");
            char details[96];
            if (item->hasTokens)
                snprintf(details, sizeof details, "%s%s%llu %s", src, *src ? "   /   " : "",
                         (unsigned long long)item->tokens, tr("токенов", "tokens"));
            else
                snprintf(details, sizeof details, "%s", src);
            text(16, 139, 448, details, muted);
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
    int y = 66;
    if (on(Codex)) {
        text(16, 59, 448, tr("Codex   /   Осталось", "Codex   /   Remaining"), paper, &golos24);
        quota(v, 16, false);
        quota(v, 250, true);
        y = 173;
    }
    if (on(OpenCode)) {
        const char *status = nullptr;
        for (const auto &s : v.sessions)
            if (!strcmp(s.tool, "opencode")) {
                status = s.state;
                if (!strcmp(status, "permission"))
                    break;
            }
        text(16, y, 150, "OpenCode");
        text(170, y, 294, status ? state(status) : tr("Нет сессий", "No sessions"),
             status ? gold : muted, &golos19, LV_TEXT_ALIGN_RIGHT);
        y += on(Codex) ? 37 : 54;
    }
    if (on(Polza)) {
        char money[64] = "--";
        for (const auto &b : v.balances)
            if (!strcmp(b.provider, "polza")) {
                snprintf(money, sizeof money, "%.2f %s%s", b.kopecks / 100., tr("руб.", "RUB"),
                         b.stale ? "*" : "");
                break;
            }
        text(16, y, 128, "Polza.ai");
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
void build(const tokn::View &v) {
    lv_obj_clean(lv_scr_act());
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
        title(tr("Настройки", "Settings"));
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
        flags = store.getUInt("options", defaults);
        store.end();
    }
#endif
}
void resetUI() {
#ifdef ARDUINO
    Preferences store;
    if (store.begin("tokn-ui", false)) {
        store.clear();
        store.end();
    }
#endif
    flags = defaults;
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
        go(Overview);
    }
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
                q.window != before.window || q.stale != before.stale ||
                strcmp(q.provider, before.provider))
                dirty = true;
        }
    }
    if (dirty) {
        last = v;
        syncCards(v);
        build(v);
        dirty = false;
    }
}
