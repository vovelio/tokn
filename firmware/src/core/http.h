#pragma once
#include "receiver.h"

namespace tokn {
// Single-threaded HTTP/1.x subset for the agent. One request per connection.
class Http {
  public:
    bool start(uint16_t port);
    void stop();
    void allowDownload(const Config &config, unsigned code, uint64_t now);
    void cancelDownload();
    const char *downloadCode() const { return pin; }
    uint16_t port() const;
    void poll(Receiver &receiver, uint64_t ms, uint64_t utc);

  private:
    static constexpr size_t maxHeaders = 2048;
    int listener = -1, client = -1;
    uint64_t opened = 0;
    char request[maxHeaders + maxBody + 1], response[2048];
    const char *signature = nullptr;
    size_t used = 0, offset = 0, length = 0, sent = 0, queued = 0;
    const Config *pairing = nullptr;
    char pin[9]{};
    unsigned attempts = 0;
    uint64_t expires = 0;
    bool download = false;
    void keyReply();
    void html(const char *status, const char *body);
    int headers();
    void reply(int status, const char *boot);
    void disconnect();
};
} // namespace tokn
