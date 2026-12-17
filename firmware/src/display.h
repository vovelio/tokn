#pragma once
#include "ili9488.h"
#include "touch.h"

void startDisplay(Ili9488 &panel, Touch &touch);

namespace tokn { struct View; }
void updateDisplay(const tokn::View &view);
