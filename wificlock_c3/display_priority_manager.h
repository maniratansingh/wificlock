#pragma once
#include <Arduino.h>

// Notification priority classes (higher number = more important).
// Only notifications (from the iPhone notification-sharing allow) are queued.
enum BleDisplayPriority : uint8_t {
  BLE_PRIO_NOTIFICATION = 1,
  BLE_PRIO_IMPORTANT = 2,
};

void bleDisplayInit();
String bleSanitizeText(const String& input);

// Queue a temporary BLE notification message for the MAX7219 display.
// Duplicate text is suppressed. tag is the notification UID so queued copies
// can be cancelled if the iPhone reports the notification removed/updated.
bool bleDisplayEnqueue(uint8_t priority, const String& text, uint32_t durationMs,
                       uint32_t tag = 0);

// Removes any queued messages with the given priority.
void bleDisplayClearPriority(uint8_t priority);

// Removes queued messages carrying a non-zero tag (e.g. notification removed).
void bleDisplayClearTag(uint32_t tag);

// Pops the highest-priority queued message (oldest first within a priority).
bool bleDisplayTakeNext(String& text, uint32_t& durationMs, uint8_t& priority);

// Highest priority currently waiting (0 if queue empty).
uint8_t bleDisplayPeekPriority();

// Pending count (diagnostics).
uint8_t bleDisplayPendingCount();
