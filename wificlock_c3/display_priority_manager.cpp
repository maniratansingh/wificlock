#include "display_priority_manager.h"
#include "ble_companion_config.h"

struct BleDisplayItem {
  String text;
  String aux;
  uint32_t durationMs;
  uint32_t tag;
  uint8_t priority;
  uint8_t kind;
  uint8_t playbackState;
  uint8_t progress;
};

static BleDisplayItem displayQueue[BLE_DISPLAY_QUEUE_SIZE];
static uint8_t displayQueueCount = 0;

void bleDisplayInit() {
  displayQueueCount = 0;
  for (uint8_t i = 0; i < BLE_DISPLAY_QUEUE_SIZE; i++) {
    displayQueue[i].text = "";
    displayQueue[i].aux = "";
    displayQueue[i].durationMs = 0;
    displayQueue[i].tag = 0;
    displayQueue[i].priority = 0;
    displayQueue[i].kind = BLE_DISPLAY_TEXT;
    displayQueue[i].playbackState = 0;
    displayQueue[i].progress = 255;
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
  BleDisplayItem& item = displayQueue[displayQueueCount];
  item.text = "";
  item.aux = "";
  item.durationMs = 0;
  item.tag = 0;
  item.priority = 0;
  item.kind = BLE_DISPLAY_TEXT;
  item.playbackState = 0;
  item.progress = 255;
}

bool bleDisplayEnqueue(uint8_t priority, const String& text, uint32_t durationMs,
                       uint32_t tag) {
  String clean = bleSanitizeText(text);
  if (!clean.length()) return false;

  // Suppress exact duplicate text already waiting.
  for (uint8_t i = 0; i < displayQueueCount; i++) {
    if (displayQueue[i].kind == BLE_DISPLAY_TEXT &&
        displayQueue[i].text == clean && displayQueue[i].priority == priority) return false;
  }

  if (displayQueueCount >= BLE_DISPLAY_QUEUE_SIZE) {
    // Drop the lowest-priority oldest entry to make room for a more important notification.
    uint8_t dropIndex = 0;
    for (uint8_t i = 1; i < displayQueueCount; i++) {
      if (displayQueue[i].priority < displayQueue[dropIndex].priority) dropIndex = i;
    }
    if (displayQueue[dropIndex].priority >= priority) return false;
    removeDisplayItem(dropIndex);
  }

  BleDisplayItem& item = displayQueue[displayQueueCount++];
  item.text = clean;
  item.aux = "";
  item.durationMs = durationMs;
  item.tag = tag;
  item.priority = priority;
  item.kind = BLE_DISPLAY_TEXT;
  item.playbackState = 0;
  item.progress = 255;
  return true;
}

bool bleDisplayEnqueueMedia(uint8_t priority, const String& title,
                            const String& duration, uint8_t playbackState,
                            uint8_t progressPct, uint32_t durationMs) {
  String cleanTitle = bleSanitizeText(title);
  if (!cleanTitle.length()) return false;
  String cleanDuration = bleSanitizeText(duration);

  // Suppress identical media state already waiting.
  for (uint8_t i = 0; i < displayQueueCount; i++) {
    const BleDisplayItem& item = displayQueue[i];
    if (item.kind == BLE_DISPLAY_MEDIA && item.priority == priority &&
        item.text == cleanTitle && item.aux == cleanDuration &&
        item.playbackState == playbackState && item.progress == progressPct) {
      return false;
    }
  }

  if (displayQueueCount >= BLE_DISPLAY_QUEUE_SIZE) {
    uint8_t dropIndex = 0;
    for (uint8_t i = 1; i < displayQueueCount; i++) {
      if (displayQueue[i].priority < displayQueue[dropIndex].priority) dropIndex = i;
    }
    if (displayQueue[dropIndex].priority >= priority) return false;
    removeDisplayItem(dropIndex);
  }

  BleDisplayItem& item = displayQueue[displayQueueCount++];
  item.text = cleanTitle;
  item.aux = cleanDuration;
  item.durationMs = durationMs;
  item.tag = 0;
  item.priority = priority;
  item.kind = BLE_DISPLAY_MEDIA;
  item.playbackState = playbackState;
  item.progress = progressPct;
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

bool bleDisplayTakeNext(String& text, uint32_t& durationMs, uint8_t& priority,
                        uint8_t* kind, String* aux,
                        uint8_t* playbackState, uint8_t* progress) {
  if (displayQueueCount == 0) return false;
  uint8_t best = 0;
  for (uint8_t i = 1; i < displayQueueCount; i++) {
    if (displayQueue[i].priority > displayQueue[best].priority) best = i;
  }
  text = displayQueue[best].text;
  durationMs = displayQueue[best].durationMs;
  priority = displayQueue[best].priority;
  if (kind) *kind = displayQueue[best].kind;
  if (aux) *aux = displayQueue[best].aux;
  if (playbackState) *playbackState = displayQueue[best].playbackState;
  if (progress) *progress = displayQueue[best].progress;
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
