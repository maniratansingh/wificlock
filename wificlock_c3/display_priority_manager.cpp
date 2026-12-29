#include "display_priority_manager.h"
#include "ble_companion_config.h"

struct BleDisplayItem {
  String text;
  uint32_t durationMs;
  uint32_t tag;
  uint8_t priority;
};

static BleDisplayItem displayQueue[BLE_DISPLAY_QUEUE_SIZE];
static uint8_t displayQueueCount = 0;

void bleDisplayInit() {
  displayQueueCount = 0;
  for (uint8_t i = 0; i < BLE_DISPLAY_QUEUE_SIZE; i++) {
    displayQueue[i].text = "";
    displayQueue[i].durationMs = 0;
    displayQueue[i].tag = 0;
    displayQueue[i].priority = 0;
  }
}

String bleSanitizeText(const String& input) {
  String out;
  out.reserve(input.length());
  for (size_t i = 0; i < input.length(); i++) {
    unsigned char c = (unsigned char)input[i];
    if (c >= 'a' && c <= 'z') c = c - 'a' + 'A';
    if (c >= 0x80) continue;  // drop non-ASCII (emoji etc.) on the 32x8 matrix
    bool allowed = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                   c == ' ' || c == '-' || c == '.' || c == ':' || c == '/' ||
                   c == '(' || c == ')' || c == '%' || c == ',' || c == '\'' ||
                   c == '!' || c == '?' || c == '&' || c == '+';
    if (!allowed) c = ' ';
    out += (char)c;
  }
  out.trim();
  while (out.indexOf("  ") >= 0) out.replace("  ", " ");
  if (out.length() > BLE_TEXT_MAX_LEN) out.remove(BLE_TEXT_MAX_LEN);
  return out;
}

static void removeDisplayItem(uint8_t index) {
  for (uint8_t i = index; i + 1 < displayQueueCount; i++) {
    displayQueue[i] = displayQueue[i + 1];
  }
  displayQueueCount--;
  displayQueue[displayQueueCount].text = "";
  displayQueue[displayQueueCount].durationMs = 0;
  displayQueue[displayQueueCount].tag = 0;
  displayQueue[displayQueueCount].priority = 0;
}

bool bleDisplayEnqueue(uint8_t priority, const String& text, uint32_t durationMs,
                       bool replaceSamePriority, uint32_t tag) {
  String clean = bleSanitizeText(text);
  if (!clean.length()) return false;

  if (replaceSamePriority) {
    for (int i = (int)displayQueueCount - 1; i >= 0; i--) {
      if (displayQueue[i].priority == priority) removeDisplayItem((uint8_t)i);
    }
  }

  // Suppress exact duplicate text already waiting.
  for (uint8_t i = 0; i < displayQueueCount; i++) {
    if (displayQueue[i].text == clean && displayQueue[i].priority == priority) return false;
  }

  if (displayQueueCount >= BLE_DISPLAY_QUEUE_SIZE) {
    // Drop the lowest-priority oldest entry to make room for a more important event.
    uint8_t dropIndex = 0;
    for (uint8_t i = 1; i < displayQueueCount; i++) {
      if (displayQueue[i].priority < displayQueue[dropIndex].priority) dropIndex = i;
    }
    if (displayQueue[dropIndex].priority >= priority) return false;
    removeDisplayItem(dropIndex);
  }

  BleDisplayItem& item = displayQueue[displayQueueCount++];
  item.text = clean;
  item.durationMs = durationMs;
  item.tag = tag;
  item.priority = priority;
  return true;
}

void bleDisplayClearPriority(uint8_t priority) {
  for (int i = (int)displayQueueCount - 1; i >= 0; i--) {
    if (displayQueue[i].priority == priority) removeDisplayItem((uint8_t)i);
  }
}

void bleDisplayClearTag(uint32_t tag) {
  if (tag == 0) return;
  for (int i = (int)displayQueueCount - 1; i >= 0; i--) {
    if (displayQueue[i].tag == tag) removeDisplayItem((uint8_t)i);
  }
}

bool bleDisplayTakeNext(String& text, uint32_t& durationMs, uint8_t& priority) {
  if (displayQueueCount == 0) return false;
  uint8_t best = 0;
  for (uint8_t i = 1; i < displayQueueCount; i++) {
    if (displayQueue[i].priority > displayQueue[best].priority) best = i;
  }
  text = displayQueue[best].text;
  durationMs = displayQueue[best].durationMs;
  priority = displayQueue[best].priority;
  removeDisplayItem(best);
  return true;
}

uint8_t bleDisplayPeekPriority() {
  uint8_t best = 0;
  for (uint8_t i = 0; i < displayQueueCount; i++) {
    if (displayQueue[i].priority > best) best = displayQueue[i].priority;
  }
  return best;
}

uint8_t bleDisplayPendingCount() {
  return displayQueueCount;
}
