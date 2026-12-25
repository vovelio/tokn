#include "http.h"
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <cstdio>
#include <cstring>
#include <strings.h>

namespace tokn {
static bool nonblocking(int fd) { return fcntl(fd, F_SETFL, O_NONBLOCK) == 0; }

bool Http::start(uint16_t number) {
    stop();
    listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener < 0)
        return false;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(number);
#ifdef ARDUINO
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
#else
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
#endif
    int yes = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
    if (!nonblocking(listener) || bind(listener, (sockaddr *)&addr, sizeof addr) ||
        listen(listener, 4)) {
        stop();
        return false;
    }
    return true;
}

uint16_t Http::port() const {
    sockaddr_in a{};
    socklen_t len = sizeof a;
    return getsockname(listener, (sockaddr *)&a, &len) ? 0 : ntohs(a.sin_port);
}

void Http::disconnect() {
    if (client >= 0)
        close(client);
    client = -1;
    if (download) {
        memset(request, 0, sizeof request);
        memset(response, 0, sizeof response);
        download = false;
    }
    used = offset = length = sent = queued = 0;
    signature = nullptr;
}

void Http::stop() {
    cancelDownload();
    disconnect();
    if (listener >= 0)
        close(listener);
    listener = -1;
}

void Http::allowDownload(const Config &config, unsigned code, uint64_t now) {
    pairing = &config;
    snprintf(pin, sizeof pin, "%08u", code % 100000000u);
    attempts = 3;
    expires = now + 120000;
}

void Http::cancelDownload() {
    pairing = nullptr;
    memset(pin, 0, sizeof pin);
    attempts = 0;
}

void Http::html(const char *status, const char *body) {
    queued = snprintf(response, sizeof response,
        "HTTP/1.1 %s\r\nConnection: close\r\nCache-Control: no-store\r\n"
        "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; "
        "frame-ancestors 'none'; form-action 'self'\r\nReferrer-Policy: same-origin\r\n"
        "Content-Type: text/html; charset=utf-8\r\n\r\n"
        "<!doctype html><html lang=ru><meta name=viewport content='width=device-width, initial-scale=1'>"
        "<title>TOKN</title><style>body{max-width:28rem;margin:2rem auto;padding:0 1rem;"
        "background:#091116;color:#eef;font:17px/1.5 system-ui}input,button{font:inherit;"
        "padding:.65rem;display:block;margin:1rem 0}button,a{color:#63f5ac}"
        "button{background:#203348;border:0}</style><h1>TOKN</h1>%s</html>", status, body);
}

void Http::keyReply() {
    const char *body = request + offset;
    int index = length == 25 && !memcmp(body + 13, "&key=desktop", 12) ? 0 : -1;
    if (length == 24 && !memcmp(body + 13, "&key=laptop", 11))
        index = 1;
    if (!pairing || index < 0 || !pairing->paired[index] || memcmp(body, "code=", 5) ||
        memcmp(body + 5, pin, 8)) {
        if (pairing && !--attempts)
            cancelDownload();
        return html("403 Forbidden", "Проверьте код на экране TOKN. <a href='/'>Повторить</a>");
    }
    queued = snprintf(response, sizeof response,
        "HTTP/1.1 200 OK\r\nConnection: close\r\nCache-Control: no-store\r\n"
        "Content-Type: application/octet-stream\r\nContent-Length: 32\r\n"
        "Content-Disposition: attachment; filename=\"%s.key\"\r\n\r\n",
        index ? "laptop" : "desktop");
    memcpy(response + queued, pairing->keys[index].bytes, 32);
    queued += 32;
    cancelDownload();
}

static char *trim(char *s) {
    s += strspn(s, " \t");
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = 0;
    return s;
}

int Http::headers() {
    char *end = strstr(request, "\r\n\r\n");
    if (!end)
        return used >= maxHeaders ? 400 : 0;
    offset = end + 4 - request;
    if (offset > maxHeaders)
        return 400;
    *end = 0;
    char *line = strstr(request, "\r\n");
    if (line) {
        *line = 0;
        line += 2;
    }
    const bool get =
        !strcmp(request, "GET /v1/boot HTTP/1.1") || !strcmp(request, "GET /v1/boot HTTP/1.0");
    const bool home = !strcmp(request, "GET / HTTP/1.1");
    download = !strcmp(request, "POST /key HTTP/1.1");
    if (!get && !home && !download && strcmp(request, "POST /v1/state HTTP/1.1") &&
        strcmp(request, "POST /v1/state HTTP/1.0"))
        return 404;
    bool json = false, sized = false;
    const char *host = nullptr, *origin = nullptr;
    while (line) {
        char *next = strstr(line, "\r\n");
        if (next) {
            *next = 0;
            next += 2;
        }
        char *value = strchr(line, ':');
        if (!value || value == line || strpbrk(line, "\r\n"))
            return 400;
        *value++ = 0;
        if (strpbrk(line, " \t"))
            return 400;
        value = trim(value);
        if (download && !strcasecmp(line, "Host")) {
            if (host) return 400;
            host = value;
        }
        if (download && !strcasecmp(line, "Origin")) {
            if (origin) return 400;
            origin = value;
        }
        if (!strcasecmp(line, "Transfer-Encoding"))
            return 400;
        if (!strcasecmp(line, "Content-Length")) {
            if (sized || !*value)
                return 400;
            sized = true;
            for (; *value; ++value) {
                if (*value < '0' || *value > '9')
                    return 400;
                length = length * 10 + (*value - '0');
                if (length > maxBody)
                    return 413;
            }
        } else if (!strcasecmp(line, "Content-Type")) {
            if (json)
                return 400;
            char *param = strchr(value, ';');
            if (param) {
                *param++ = 0;
                if (strcasecmp(trim(param), "charset=utf-8"))
                    return 400;
            }
            json = !strcasecmp(trim(value), download ? "application/x-www-form-urlencoded" : "application/json");
            if (!json)
                return 400;
        } else if (!strcasecmp(line, "X-TOKN-Signature")) {
            if (signature)
                return 401;
            signature = value;
        }
        line = next;
    }
    if (home)
        return length ? 400 : 1000;
    if (download) {
        sockaddr_in local{};
        socklen_t len = sizeof local;
        if (!host || !origin || strncasecmp(origin, "http://", 7) || strcasecmp(origin + 7, host) ||
            getsockname(client, (sockaddr *)&local, &len) ||
            (strcasecmp(host, "tokn.local") && strcmp(host, inet_ntoa(local.sin_addr))))
            return 400;
    }
    if (get)
        return length ? 400 : 200;
    return sized && json && length ? 0 : 400;
}

void Http::reply(int status, const char *boot) {
    char body[64]{};
    if (status == 200)
        snprintf(body, sizeof body, "{\"boot_id\":\"%s\"}", boot);
    const char *reason = status == 200   ? "OK"
                         : status == 204 ? "No Content"
                         : status == 401 ? "Unauthorized"
                         : status == 404 ? "Not Found"
                         : status == 409 ? "Conflict"
                         : status == 413 ? "Payload Too Large"
                                         : "Bad Request";
    char meta[96]{};
    if (status != 204)
        snprintf(meta, sizeof meta, "Content-Type: application/json\r\nContent-Length: %u\r\n",
                 unsigned(strlen(body)));
    queued = snprintf(response, sizeof response,
                      "HTTP/1.1 %d %s\r\nConnection: close\r\nCache-Control: no-store\r\n%s\r\n%s",
                      status, reason, meta, body);
}

void Http::poll(Receiver &receiver, uint64_t ms, uint64_t utc) {
    if (pairing && ms >= expires)
        cancelDownload();
    if (listener < 0)
        return;
    if (client < 0) {
        client = accept(listener, nullptr, nullptr);
        if (client < 0)
            return;
        if (!nonblocking(client))
            return disconnect();
        opened = ms;
    }
    if (ms - opened >= 1500)
        return disconnect();
    if (!queued) {
        const int n = recv(client, request + used, sizeof request - 1 - used, 0);
        if (n < 0 && (errno == EWOULDBLOCK || errno == EAGAIN))
            return;
        if (n < 0)
            return disconnect();
        if (!n || memchr(request + used, 0, n))
            reply(400, receiver.bootId());
        else {
            used += n;
            request[used] = 0;
            int code = offset ? 0 : headers();
            if (code == 1000) {
                html("200 OK", R"html(<p>На TOKN откройте «Настройки → Wi-Fi → Получить ключ».</p>
<form action="/key" method="post" autocomplete="off">
<label>Код с экрана<input name="code" inputmode="numeric" pattern="[0-9]{8}" maxlength="8" required></label>
<button name="key" value="desktop">Скачать ключ ПК</button>
<button name="key" value="laptop">Скачать ключ ноутбука</button></form>
<p>Один код действует 2 минуты для одной загрузки. Используйте только доверенную домашнюю сеть. Передача по HTTP без шифрования.</p>)html");
            } else if (code)
                reply(code, receiver.bootId());
            else if (!offset || used < offset + length)
                return;
            else if (download)
                keyReply();
            else
                reply(receiver.accept(request + offset, length, signature, ms, utc), receiver.bootId());
        }
    }
    const int n = send(client, response + sent, queued - sent, 0);
    if (n < 0 && (errno == EWOULDBLOCK || errno == EAGAIN))
        return;
    if (n <= 0)
        return disconnect();
    sent += n;
    if (sent == queued)
        disconnect();
}
} // namespace tokn
