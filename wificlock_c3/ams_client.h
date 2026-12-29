#pragma once
#include <Arduino.h>

void amsClientInit();
void amsClientConfigure(uint16_t connHandle, uint16_t remoteCommandHandle,
                        uint16_t entityUpdateHandle, uint16_t entityAttributeHandle);
void amsClientOnSubscribed();
void amsClientOnDisconnected();
void amsClientLoop();

// Called from BLE GAP notification callback (copy bytes; do not block).
void amsClientOnEntityUpdate(const uint8_t* data, uint16_t len);

bool amsClientIsReady();
