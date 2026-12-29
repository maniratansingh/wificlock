#pragma once
#include <Arduino.h>

void bleBatteryInit();
void bleBatteryOnConnected();
void bleBatteryOnDisconnected();
void bleBatteryLoop();

// Real Battery Service percentage (0..100) from the standard BLE Battery Service.
// Called only when the phone actually exposes service 0x180F / characteristic 0x2A19.
void bleBatteryOnBasLevel(uint8_t percent);

// Strict system low-battery notification from ANCS. percent is -1 when the
// notification text did not include a percentage (never fabricated).
void bleBatteryOnAncsLowBattery(int percent);

bool bleBatteryHasPercent();
int bleBatteryPercent();
