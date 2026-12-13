/**
 * main.cpp - Entry point for the Screenie firmware (M5StickC Plus2).
 *
 * All behaviour lives in App (see include/app.h and docs/ARCHITECTURE_README.md).
 *
 * Buttons (landscape):
 * - A (front): primary action / start-stop timer / activate menu item
 * - B (side):  open menu / next item
 * - Power:     back / close menu; hold to power off
 */

#include <Arduino.h>
#include "app.h"

void setup() {
    App::instance().begin();
}

void loop() {
    App::instance().tick();
}
