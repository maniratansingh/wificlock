#pragma once
#include <Arduino.h>

// ANCS call event metadata. Only the call title is requested from the iPhone;
// message/subtitle/OTP/action attributes are intentionally absent.
struct AncsNotificationAttributes {
  uint32_t uid;
  uint8_t eventId;       // 0 added, 1 modified, 2 removed
  uint8_t eventFlags;    // bit0 silent, bit1 important, bit2 pre-existing, ...
  uint8_t categoryId;    // 1 incoming call, 2 missed call
  char appId[80];
  char appName[64];
  char title[128];
};

void notificationManagerInit();
void notificationManagerResetSession();
void notificationManagerHandleRemoved(uint32_t uid);
void notificationManagerHandleAttributes(const AncsNotificationAttributes& attrs);
