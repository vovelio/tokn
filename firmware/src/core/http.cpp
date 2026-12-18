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
    used = offset = length = sent = queued = 0;
    signature = nullptr;
}

void Http::stop() {
    disconnect();
    if (listener >= 0)
        close(listener);
    listener = -1;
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
    if (!get && strcmp(request, "POST /v1/state HTTP/1.1") &&
        strcmp(request, "POST /v1/state HTTP/1.0"))
        return 404;
    bool json = false, sized = false;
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
            json = !strcasecmp(trim(value), "application/json");
            if (!json)
                return 400;
        } else if (!strcasecmp(line, "X-TOKN-Signature")) {
            if (signature)
                return 401;
            signature = value;
        }
        line = next;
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
            if (!code && offset && used >= offset + length)
                code = receiver.accept(request + offset, length, signature, ms, utc);
            if (!code)
                return;
            reply(code, receiver.bootId());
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
