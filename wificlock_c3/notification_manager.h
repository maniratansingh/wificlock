#pragma once
#include <Arduino.h>

// ANCS parsed notification attributes + source event metadata.
struct AncsNotificationAttributes {
  uint32_t uid;
  uint8_t eventId;       // 0 added, 1 modified, 2 removed
  uint8_t eventFlags;    // bit0 silent, bit1 important, bit2 pre-existing, ...
  uint8_t categoryId;
  char appId[80];
  char appName[64];      // resolved via ANCS Get App Attributes (DisplayName)
  char title[128];
  char subtitle[128];
  char message[200];
  char date[40];
  char positiveAction[40];
  char negativeAction[40];
};

void notificationManagerInit();
void notificationManagerResetSession();
void notificationManagerHandleRemoved(uint32_t uid);
void notificationManagerHandleAttributes(const AncsNotificationAttributes& attrs);
