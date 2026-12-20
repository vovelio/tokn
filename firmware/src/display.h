#pragma once
#include "ili9488.h"
#include "touch.h"

void startDisplay(Ili9488 &panel, Touch &touch);

namespace tokn { struct View; }
void updateDisplay(const tokn::View &view);

enum class UiAction { None, Setup, Calibrate, Reset, StopSetup };
UiAction takeAction();
void serviceDisplay(bool configured, const char *password, const char *status);
