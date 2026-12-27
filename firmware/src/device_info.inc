void deviceInfo(const tokn::View &v) {
    title(tr("Об устройстве", "About device"));
    text(255, 13, 209, "TOKN 1.0 RC2", mint, &golos19, LV_TEXT_ALIGN_RIGHT);
    block(16, 49, 448, 1, tile);

    auto row = [](int y, const char *label, const char *value) {
        text(16, y, 208, label, muted);
        text(228, y, 236, value, paper, &golos19, LV_TEXT_ALIGN_RIGHT);
    };
    const uint64_t seconds = v.nowMs / 1000;
    char uptime[32];
    snprintf(uptime, sizeof uptime, "%02llu:%02u:%02u",
             static_cast<unsigned long long>(seconds / 3600),
             unsigned(seconds / 60 % 60), unsigned(seconds % 60));
    row(57, tr("Время работы", "Uptime"), uptime);

    char sram[40] = "-", psram[40] = "-", signal[24] = "-";
#ifdef ARDUINO
    // ESP reports the allocatable heaps, not the physical chip capacities.
    auto memory = [](char (&out)[40], unsigned available, unsigned total) {
        if (total)
            snprintf(out, sizeof out, "%u / %u %s", available / 1024, total / 1024,
                     tr("КиБ", "KiB"));
        else
            snprintf(out, sizeof out, "%s", tr("Недоступно", "Unavailable"));
    };
    memory(sram, ESP.getFreeHeap(), ESP.getHeapSize());
    memory(psram, ESP.getFreePsram(), ESP.getPsramSize());
    if (WiFi.status() == WL_CONNECTED) {
        const int rssi = WiFi.RSSI();
        if (rssi < 0)
            snprintf(signal, sizeof signal, "%d dBm", rssi);
    }
#endif
    row(95, tr("SRAM свободно", "SRAM free"), sram);
    row(133, tr("PSRAM свободно", "PSRAM free"), psram);
    row(171, tr("Сигнал Wi-Fi", "Wi-Fi signal"), signal);
    row(209, tr("Сеть", "Network"), connection());
    button(10, 257, 460, tr("Назад", "Back"));
}
