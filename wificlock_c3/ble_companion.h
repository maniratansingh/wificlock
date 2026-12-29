#pragma once
#include <Arduino.h>

// Starts the NimBLE host, registers the accessory, and begins connectable
// advertising. Returns false if the BLE stack could not start (clock/Wi-Fi keep working).
bool bleCompanionInit();
void bleCompanionLoop();
bool bleCompanionIsConnected();
bool bleCompanionIsEncrypted();
void bleCompanionPrintStatus();

// Shared GATT-client procedure token. NimBLE supports one ATT procedure per
// connection at a time; all modules acquire this token before starting one and
// release it when the completion callback (or timeout) is processed.
bool bleGattTryAcquire();
void bleGattRelease();
