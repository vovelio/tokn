#pragma once

namespace tokn {
// Call only on explicit local request, while the station and receiver are off.
bool startPortal();
void pollPortal();
void stopPortal();
const char *portalPassword(); // Empty once the ten-minute window closes.
} // namespace tokn
