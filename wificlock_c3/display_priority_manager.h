#pragma once
#include <Arduino.h>

// Priority classes (higher number = more important):
// 4 critical battery > 3 important notification/call > 2 notification > 1 media.
enum BleDisplayPriority : uint8_t {
  BLE_PRIO_MEDIA = 1,
  BLE_PRIO_NOTIFICATION = 2,
  BLE_PRIO_IMPORTANT = 3,
  BLE_PRIO_BATTERY = 4,
};

void bleDisplayInit();
String bleSanitizeText(const String& input);

// Queue a temporary BLE message for the MAX7219 display. When replaceSamePriority
// is true, any already-queued message of the same priority is replaced (used by
// media metadata bursts and battery reminders). Duplicate text is suppressed.
// tag can be used to cancel queued messages later (ANCS notification UID).
bool bleDisplayEnqueue(uint8_t priority, const String& text, uint32_t durationMs,
                       bool replaceSamePriority = false, uint32_t tag = 0);

// Removes any queued messages with the given priority (e.g. media stopped).
void bleDisplayClearPriority(uint8_t priority);

// Removes queued messages carrying a non-zero tag (e.g. notification removed).
void bleDisplayClearTag(uint32_t tag);

// Pops the highest-priority queued message (oldest first within a priority).
bool bleDisplayTakeNext(String& text, uint32_t& durationMs, uint8_t& priority);

// Highest priority currently waiting (0 if queue empty).
uint8_t bleDisplayPeekPriority();

// Pending count (diagnostics).
uint8_t bleDisplayPendingCount();
