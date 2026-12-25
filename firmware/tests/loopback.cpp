#include "http.h"
#include <chrono>
#include <csignal>
#include <cstdio>
#include <thread>

using namespace tokn;
int main(int argc, char **) {
    signal(SIGPIPE, SIG_IGN);
    Config config{};
    for (int i = 0; i < 2; ++i) {
        config.paired[i] = 1;
        for (int j = 0; j < 32; ++j)
            config.keys[i].bytes[j] = 32 * i + j;
    }
    Receiver receiver(config, "0123456789abcdef0123456789abcdef");
    Http server;
    if (!server.start(0))
        return 1;
    if (argc > 1)
        server.allowDownload(config, 12345678, std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    printf("%u\n", unsigned(server.port()));
    fflush(stdout);
    uint64_t desktop = 0, laptop = 0;
    for (;;) {
        using namespace std::chrono;
        const auto ms = duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
        server.poll(receiver, ms, time(nullptr));
        View view;
        receiver.view(view, ms, time(nullptr));
        if (desktop != view.sources[0].seq || laptop != view.sources[1].seq) {
            desktop = view.sources[0].seq;
            laptop = view.sources[1].seq;
            printf("%llu %llu\n", (unsigned long long)desktop, (unsigned long long)laptop);
            fflush(stdout);
        }
        std::this_thread::sleep_for(milliseconds(2));
    }
}
