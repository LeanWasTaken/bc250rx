#pragma once

#include <cstdint>

namespace board {

// Brings up GPIO and the CYW43 architecture layer (the Pico W LED is wired to
// the CYW43, so both belong together). Returns false if CYW43 init fails.
bool init();

// True while the BOOTSEL button is held. Briefly floats the QSPI CS line with
// interrupts disabled, so call it from the main context only.
bool bootsel_pressed();

void led(bool on);

// Milliseconds since boot; wraps after about 49.7 days.
uint32_t now_ms();

// Drives the power-button optocoupler (active high).
void power_pulse_set(bool on);

// Raw, undebounced level of the BC250 "running" sense input (active high).
bool power_sense_raw();

}  // namespace board
