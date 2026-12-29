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

struct AmsNowPlaying {
  bool active;
  char title[96];
  char player[48];
  int8_t playbackState;
  float durationSec;
  float elapsedSec;
  unsigned long elapsedBaseMs;
  float rate;
};

bool amsClientGetNowPlaying(AmsNowPlaying& out);
bool amsClientMediaActive();
bool amsClientIsPlaying();
