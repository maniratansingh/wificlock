#pragma once
#include <Arduino.h>

void ancsClientInit();
void ancsClientConfigure(uint16_t connHandle, uint16_t notificationSourceHandle,
                         uint16_t controlPointHandle, uint16_t dataSourceHandle);
void ancsClientOnSubscribed();
void ancsClientOnDisconnected();
void ancsClientSetMtu(uint16_t mtu);

// Called from the BLE GAP notification callback (copy bytes; do not block).
void ancsClientOnNotificationSource(const uint8_t* data, uint16_t len);
void ancsClientOnDataSource(const uint8_t* data, uint16_t len);

void ancsClientLoop();
bool ancsClientIsReady();
