#include "portal.h"
#include "network.h"
#include <cstdio>
#include <string>
#include <cstring>
#include <cstdlib>
#include <cctype>
#include <cerrno>
#ifdef ARDUINO
#include <WiFi.h>
#include <esp_system.h>
#include <mbedtls/platform_util.h>
#endif
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>

namespace tokn {
namespace {
constexpr char page[] = R"html(<!doctype html><html lang="ru"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>TOKN</title>
<style>body{max-width:29rem;margin:2rem auto;padding:0 1rem;background:#091116;color:#eef;font:17px/1.5 system-ui}
button,input,select{font:inherit;padding:.6rem}button{background:#63f5ac;color:#091116;border:0;margin:.3rem 0}
a{color:#63f5ac}select,input:not([type=checkbox]){box-sizing:border-box;width:100%%;display:block;margin-bottom:1rem}</style>
<h1>TOKN / Настройка</h1>
<p>Сохраните оба ключа. Для каждого ПК поместите его файл в ~/.config/tokn/pairing.key с правами 0600. Не отправляйте ключи другим людям.</p>
<form method="post"><input type="hidden" name="token" value="%s">
<button formaction="/desktop">Ключ desktop</button>
<button formaction="/laptop">Ключ laptop</button></form>
<h2>Wi-Fi 2,4 ГГц</h2>
<form method="post" action="/scan"><input type="hidden" name="token" value="%s">
<button>Обновить список</button></form>
<form action="/save" method="post" autocomplete="off">
<input type="hidden" name="token" value="%s">
%s
<label>Пароль<input required type="password" name="pass" minlength="8" maxlength="63"></label>
<label><input required name="confirm" type="checkbox" value="yes"> Оба ключа сохранены</label>
<p><button>Сохранить и перезапустить</button></p></form></html>)html";

constexpr char waiting[] = R"html(<!doctype html><html lang="ru"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta http-equiv="refresh" content="2;url=/"><title>TOKN</title>
<p>Ищем сети Wi-Fi 2,4 ГГц…</p><a href="/manual">Ввести имя вручную</a></html>)html";

constexpr size_t maxNetworks = 20;
struct Network {
    char name[33];
    int rssi;
};
Network networks[maxNetworks];
size_t count;
bool scanning;
bool refreshPending;
uint32_t refreshAt;

// Keep the strongest observation of each SSID, in descending signal order.
void remember(const char *name, int rssi) {
    if (!*name || strlen(name) > 32 || strpbrk(name, "\r\n"))
        return;
    size_t i = 0;
    while (i < count && strcmp(networks[i].name, name))
        ++i;
    if (i < count && networks[i].rssi >= rssi)
        return;
    if (i == maxNetworks) {
        if (networks[i - 1].rssi >= rssi)
            return;
        --i;
    } else if (i == count)
        ++count;
    while (i && networks[i - 1].rssi < rssi) {
        networks[i] = networks[i - 1];
        --i;
    }
    strcpy(networks[i].name, name);
    networks[i].rssi = rssi;
}

std::string networkField(bool manual) {
    if (manual || !count) {
        std::string html = manual ? "<a href='/'>К списку сетей</a>"
                                  : "<p>Не нашли доступных сетей с паролем.</p>";
        return html + "<label>Имя сети<input required name=ssid maxlength=32 "
                      "autocapitalize=none spellcheck=false></label>";
    }
    std::string html = "<label>Сеть<select required name=ssid>"
                       "<option value='' selected disabled>Выберите сеть</option>";
    for (size_t i = 0; i < count; ++i) {
        std::string escaped;
        for (const char *c = networks[i].name; *c; ++c) {
            switch (*c) {
            case '&': escaped += "&amp;"; break;
            case '<': escaped += "&lt;"; break;
            case '>': escaped += "&gt;"; break;
            case '"': escaped += "&quot;"; break;
            default: escaped += *c;
            }
        }
        // Submit the exact name even if a later scan reorders the list.
        html += "<option value=\"" + escaped + "\">" + escaped + "</option>";
    }
    return html + "</select></label><p><a href='/manual'>Ввести имя вручную</a></p>";
}

void beginScan() {
    if (scanning)
        return;
    count = 0;
#ifdef ARDUINO
    scanning = WiFi.scanNetworks(true, false, false, 200) == WIFI_SCAN_RUNNING;
#endif
}

int server = -1, peer = -1;
uint32_t started, opened, savedAt;
bool saved;
char password[17], token[33];
Config pending{};
char request[2560], response[12288];
size_t received, queued, sent;

#ifdef ARDUINO
void randomHex(char *dst, size_t count) {
    for (size_t i = 0; i < count; ++i)
        dst[i] = "0123456789abcdef"[esp_random() & 15];
    dst[count] = 0;
}

#endif

void drop() {
    if (peer >= 0)
        close(peer);
    peer = -1;
    received = queued = sent = 0;
    mbedtls_platform_zeroize(request, sizeof request);
    mbedtls_platform_zeroize(response, sizeof response);
}

void reply(const char *status, const char *text, int key = -1, bool manual = false) {
    int n = snprintf(response, sizeof response,
                     "HTTP/1.1 %s\r\nConnection: close\r\nCache-Control: no-store\r\n"
                     "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; "
                     "frame-ancestors 'none'; form-action 'self'\r\n"
                     "X-Content-Type-Options: nosniff\r\nReferrer-Policy: same-origin\r\n",
                     status);
    if (key >= 0) {
        n += snprintf(response + n, sizeof response - n,
                      "Content-Type: application/octet-stream\r\nContent-Length: 32\r\n"
                      "Content-Disposition: attachment; filename=\"%s.key\"\r\n\r\n",
                      key ? "laptop" : "desktop");
        memcpy(response + n, pending.keys[key].bytes, 32);
        queued = n + 32;
        return;
    }
    n += snprintf(response + n, sizeof response - n,
                  "Content-Type: text/html; charset=utf-8\r\n\r\n");
    int size = text ? snprintf(response + n, sizeof response - n, "%s", text)
                    : snprintf(response + n, sizeof response - n, page, token, token, token,
                               networkField(manual).c_str());
    if (size < 0 || size >= int(sizeof response) - n)
        return drop();
    queued = n + size;
}

bool decode(char *dst, size_t capacity, const char *s) {
    size_t i = 0;
    while (*s) {
        char c = *s++;
        if (c == '+')
            c = ' ';
        else if (c == '%') {
            if (!isxdigit((unsigned char)s[0]) || !isxdigit((unsigned char)s[1]))
                return false;
            char pair[] = {s[0], s[1], 0};
            c = strtol(pair, nullptr, 16);
            s += 2;
        }
        if (!c || i + 1 >= capacity)
            return false;
        dst[i++] = c;
    }
    dst[i] = 0;
    return true;
}

void handle() {
    char *end = strstr(request, "\r\n\r\n");
    if (!end)
        return;
    size_t head = end + 4 - request;
    // Keep headers intact until the complete body has arrived.
    bool host = false, form = false;
    int length = -1;
    char *line = strstr(request, "\r\n") + 2;
    while (line < end) {
        char *next = strstr(line, "\r\n");
        *next = 0;
        if (!strncasecmp(line, "Host:", 5)) {
            if (host || strcasecmp(line, "Host: 192.168.4.1"))
                return drop();
            host = true;
        } else if (!strncasecmp(line, "Origin:", 7)) {
            if (strcasecmp(line, "Origin: http://192.168.4.1"))
                return reply("403 Forbidden", "Откройте http://192.168.4.1/ в Safari заново.");
        } else if (!strncasecmp(line, "Content-Length:", 15)) {
            const char *s = line + 15;
            while (*s == ' ')
                ++s;
            if (length >= 0 || !*s || strlen(s) > 3 || strspn(s, "0123456789") != strlen(s))
                return drop();
            length = atoi(s);
        } else if (!strncasecmp(line, "Transfer-Encoding:", 18))
            return drop();
        else if (!strcasecmp(line, "Content-Type: application/x-www-form-urlencoded"))
            form = true;
        *next = '\r';
        line = next + 2;
    }
    if (!host)
        return drop();
    if (!strncmp(request, "GET / HTTP/1.1\r\n", 16))
        return reply("200 OK", (scanning || refreshPending) ? waiting : nullptr);
    if (!strncmp(request, "GET /manual HTTP/1.1\r\n", 22))
        return reply("200 OK", nullptr, -1, true);
    if (!form || length < 38 || length > 512 || head + length >= sizeof request)
        return drop();
    if (received < head + length)
        return;
    char *body = request + head;
    if (received != head + length || strncmp(body, "token=", 6) || memcmp(body + 6, token, 32))
        return reply("403 Forbidden", "Reload setup.");
    *strstr(request, "\r\n") = 0;
    if (!strcmp(request, "POST /desktop HTTP/1.1"))
        return reply("200 OK", nullptr, 0);
    if (!strcmp(request, "POST /laptop HTTP/1.1"))
        return reply("200 OK", nullptr, 1);
    if (!strcmp(request, "POST /scan HTTP/1.1")) {
        // Let the phone receive the response before the radio changes channels.
        if (!scanning && !refreshPending) {
            refreshPending = true;
            refreshAt = millis() + 500;
        }
        return reply("200 OK", waiting);
    }
    if (strcmp(request, "POST /save HTTP/1.1"))
        return drop();
    char *ssid = body + 38;
    char *pass = strstr(ssid, "&pass=");
    char *confirm = strstr(ssid, "&confirm=");
    if (strncmp(ssid, "&ssid=", 6) || !pass || !confirm || pass >= confirm ||
        strcmp(confirm, "&confirm=yes"))
        return drop();
    *pass = *confirm = 0;
    memset(pending.ssid, 0, sizeof pending.ssid);
    memset(pending.password, 0, sizeof pending.password);
    if (!decode(pending.ssid, sizeof pending.ssid, ssid + 6) || !pending.ssid[0] ||
        !decode(pending.password, 64, pass + 6) || strlen(pending.password) < 8)
        return reply("400 Bad Request", "Проверьте длину имени сети и пароля в байтах.");
    if (!saveConfig(pending))
        return reply("500 Error", "Не удалось записать настройки.");
    saved = true;
    savedAt = millis();
    reply("200 OK", "Настройки сохранены. TOKN перезапускается.");
}
} // namespace

#ifdef ARDUINO
const char *portalPassword() { return password; }

void stopPortal() {
    drop();
    if (server >= 0)
        close(server);
    server = -1;
    WiFi.mode(WIFI_OFF);
    WiFi.scanDelete();
    refreshPending = false;
    scanning = false;
    count = 0;
    memset(networks, 0, sizeof networks);
    mbedtls_platform_zeroize(&pending, sizeof pending);
    mbedtls_platform_zeroize(password, sizeof password);
    mbedtls_platform_zeroize(token, sizeof token);
}

bool startPortal() {
    if (server >= 0)
        return true;
    WiFi.persistent(false);
    auto fail = [](const char *step) {
        Serial.printf("TOKN setup failed=%s errno=%d heap=%u largest=%u\n",
                      step, errno, ESP.getFreeHeap(), ESP.getMaxAllocHeap());
        stopPortal();
        return false;
    };
    if (!WiFi.mode(WIFI_AP_STA))
        return fail("radio");
    randomHex(password, 16);
    randomHex(token, 32);
    pending.version = pending.paired[0] = pending.paired[1] = 1;
    esp_fill_random(pending.keys, sizeof pending.keys);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(80);
    addr.sin_addr.s_addr = inet_addr("192.168.4.1");
    if (!WiFi.softAP("TOKN-Setup", password, 1, 0, 1))
        return fail("softAP");
    server = socket(AF_INET, SOCK_STREAM, 0);
    if (server < 0)
        return fail("socket");
    if (fcntl(server, F_SETFL, O_NONBLOCK) < 0)
        return fail("nonblock");
    if (bind(server, (sockaddr *)&addr, sizeof addr) < 0)
        return fail("bind");
    if (listen(server, 2) < 0)
        return fail("listen");
    saved = false;
    started = millis();
    beginScan();
    return true;
}

void pollPortal() {
    if (server < 0)
        return;
    const uint32_t now = millis();
    if (saved && now - savedAt >= 1200) {
        ESP.restart();
        return;
    }
    if (!saved && now - started >= 600000)
        return stopPortal();
    if (refreshPending && peer < 0 && !saved && int32_t(now - refreshAt) >= 0) {
        refreshPending = false;
        beginScan();
    }
    if (scanning) {
        int found = WiFi.scanComplete();
        if (found != WIFI_SCAN_RUNNING) {
            for (int i = 0; i < found && i < 256; ++i)
                if (WiFi.encryptionType(i) != WIFI_AUTH_OPEN)
                    remember(WiFi.SSID(i).c_str(), WiFi.RSSI(i));
            WiFi.scanDelete();
            scanning = false;
        }
    }
    if (peer < 0) {
        if (saved)
            return;
        peer = accept(server, nullptr, nullptr);
        if (peer < 0)
            return;
        if (fcntl(peer, F_SETFL, O_NONBLOCK) < 0)
            return drop();
        opened = now;
    }
    if (now - opened >= 2500)
        return drop();
    if (!queued) {
        int n = recv(peer, request + received, sizeof request - received - 1, 0);
        if (n < 0 && (errno == EWOULDBLOCK || errno == EAGAIN))
            return;
        if (n <= 0 || memchr(request + received, 0, n))
            return drop();
        received += n;
        request[received] = 0;
        handle();
        if (!queued)
            return;
    }
    int n = send(peer, response + sent, queued - sent, 0);
    if (n < 0 && (errno == EWOULDBLOCK || errno == EAGAIN))
        return;
    if (n <= 0)
        return drop();
    sent += n;
    if (sent == queued)
        drop();
}
#endif
} // namespace tokn
