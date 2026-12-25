#pragma once
#include "core/receiver.h"

namespace tokn {
// Local provisioning API. Changes take effect after restart.
bool saveConfig(const Config &config);
bool clearConfig();
bool configured();
void startNetwork();
void pauseNetwork();
void downloadKey(bool enable);
const char *downloadCode();
void copyPairing(Config &out);
void pollNetwork(View &view);
} // namespace tokn
