// Display preferences live in the existing UI namespace, cleared by factory reset.
constexpr unsigned delays[] = {1, 5, 15, 30, 0};
unsigned delayIndex = 1, face = 0;
bool alerts = true, greet = true, showGreeting = false;
uint32_t lastUse = 0, noticeAt = 0;
bool notice = false, failed = false, focusActive = false;
char noticeLine[112]{};

void saveOption(const char *key, unsigned value) {
#ifdef ARDUINO
    Preferences store;
    if (store.begin("tokn-ui", false)) {
        store.putUInt(key, value);
        store.end();
    }
#endif
}

bool visibleSession(const tokn::Session &s) {
    return on(s.source == tokn::Desktop ? PC : Laptop) &&
           on(!strcmp(s.tool, "codex") ? Codex : OpenCode);
}

// endMs is assigned only by the receiver on a continuous, same-session
// transition from running/permission to inactive. Offline and expiry have none.
void updateDesk(const tokn::View &v) {
    static uint64_t latest = 0;
    static bool dismissed = false, offlineClock = false;
    bool busy = false;
    if (!v.demo) {
        uint64_t newest = latest;
        unsigned finished = 0;
        bool error = false;
        const tokn::Session *item = nullptr;
        for (const auto &s : v.sessions) {
            if (s.endMs > newest)
                newest = s.endMs;
            if (!visibleSession(s))
                continue;
            busy |= s.active();
            if (s.timed && !s.active() && s.endMs > latest) {
                ++finished;
                error |= !strcmp(s.state, "error");
                item = &s;
            }
        }
        latest = newest;
        if (finished) {
            lastUse = lv_tick_get();
            if (alerts) {
                failed = error;
                const char *result = error ? tr("Ошибка", "Error") :
                                             tr("Работа завершена", "Task ended");
                if (finished > 1)
                    snprintf(noticeLine, sizeof noticeLine, "%s  x%u", result, finished);
                else
                    snprintf(noticeLine, sizeof noticeLine, "%s   /   %s   /   %s",
                             !strcmp(item->tool, "codex") ? "Codex" : "OpenCode",
                             item->source == tokn::Desktop ? tr("ПК", "PC") : tr("Ноутбук", "Laptop"),
                             result);
                noticeAt = lastUse;
                notice = dirty = true;
            }
        }
    }
    if (notice && (lv_tick_elaps(noticeAt) >= 15000 || v.demo || v.waiting)) {
        notice = false;
        dirty = true;
    }
    if (busy || v.demo || v.waiting || page > Activity)
        lastUse = lv_tick_get();
    if (!v.waiting)
        dismissed = false;
    if (page == AutoClock && (busy || v.demo || (offlineClock && !v.waiting))) {
        focusActive = busy;
        go(busy ? Activity : Overview);
    }
    if (page == AutoClock && v.waiting) {
        offlineClock = true;
        dismissed = true;
    }
    const unsigned minutes = delays[delayIndex];
    if (page <= Activity && !unavailable &&
        ((v.waiting && !dismissed) || (!v.waiting && !v.demo && !busy && minutes &&
                                      lv_tick_elaps(lastUse) >= minutes * 60000u))) {
        offlineClock = dismissed = v.waiting;
        go(AutoClock);
    }
}
