#include "notification_manager.h"
#include "ams_client.h"
#include "ble_companion_config.h"
#include "display_priority_manager.h"
#include <string.h>
#include <strings.h>

struct SeenNotification {
  uint32_t uid;
  uint32_t hash;
  bool active;
};

static constexpr uint8_t SEEN_MAX = 16;
static SeenNotification seenNotifications[SEEN_MAX];
static uint8_t seenWriteIndex = 0;

static constexpr uint8_t REMOVED_MAX = 8;
static uint32_t removedUids[REMOVED_MAX];
static unsigned long removedAtMs[REMOVED_MAX];
static uint8_t removedIndex = 0;

void notificationManagerInit() {
  notificationManagerResetSession();
}

void notificationManagerResetSession() {
  memset(seenNotifications, 0, sizeof(seenNotifications));
  seenWriteIndex = 0;
  memset(removedUids, 0, sizeof(removedUids));
  memset(removedAtMs, 0, sizeof(removedAtMs));
  removedIndex = 0;
}

static SeenNotification* findSeen(uint32_t uid) {
  for (uint8_t i = 0; i < SEEN_MAX; i++) {
    if (seenNotifications[i].active && seenNotifications[i].uid == uid) return &seenNotifications[i];
  }
  return nullptr;
}

static void rememberSeen(uint32_t uid, uint32_t hash) {
  SeenNotification* existing = findSeen(uid);
  if (existing) {
    existing->hash = hash;
    existing->active = true;
    return;
  }
  SeenNotification& slot = seenNotifications[seenWriteIndex];
  seenWriteIndex = (seenWriteIndex + 1) % SEEN_MAX;
  slot.uid = uid;
  slot.hash = hash;
  slot.active = true;
}

static void forgetSeen(uint32_t uid) {
  SeenNotification* existing = findSeen(uid);
  if (existing) existing->active = false;
}

static bool wasRecentlyRemoved(uint32_t uid) {
  for (uint8_t i = 0; i < REMOVED_MAX; i++) {
    if (removedUids[i] == uid && removedAtMs[i] != 0 && millis() - removedAtMs[i] < 30000UL) {
      return true;
    }
  }
  return false;
}

static uint32_t hashTitle(const char* title) {
  uint32_t h = 2166136261u;
  if (title) {
    for (const char* s = title; *s; s++) {
      h ^= (uint8_t)(*s);
      h *= 16777619u;
    }
  }
  return h;
}


static String callCode(const String& raw) {
  String full = bleSanitizeText(raw);
  String words[8];
  int wc = 0;
  String cur = "";
  for (int i = 0; i < (int)full.length(); i++) {
    char c = full[i];
    if (isalnum((unsigned char)c)) {
      if (cur.length() < 24) cur += c;
    } else if (c == '\'') {
      continue;
    } else if (cur.length()) {
      if (wc < 8) words[wc++] = cur;
      cur = "";
    }
  }
  if (cur.length() && wc < 8) words[wc++] = cur;
  String code = "";
  if (wc >= 3) {
    for (int i = 0; i < 3 && i < wc; i++) code += words[i][0];
  } else if (wc == 2) {
    code += words[0][0];
    code += words[1][0];
  } else if (wc == 1) {
    for (int i = 0; i < 3 && i < (int)words[0].length(); i++) code += words[0][i];
  }
  if (!code.length()) code = "UNKNOWN";
  if (code.length() > 3) code.remove(3);
  return code;
}

void notificationManagerHandleRemoved(uint32_t uid) {
  removedUids[removedIndex] = uid;
  removedAtMs[removedIndex] = millis();
  removedIndex = (removedIndex + 1) % REMOVED_MAX;
  forgetSeen(uid);
  bleDisplayClearTag(uid);
}

// Only incoming/missed call titles are handled. Message bodies, OTPs and all
// other notification attributes are never requested from the iPhone.
void notificationManagerHandleAttributes(const AncsNotificationAttributes& attrs) {
  if (wasRecentlyRemoved(attrs.uid)) return;

  const bool isCall = (attrs.categoryId == 1 || attrs.categoryId == 2);
  const uint32_t hash = hashTitle(attrs.title);
  SeenNotification* seen = findSeen(attrs.uid);
  const bool isPreExisting = (attrs.eventFlags & 0x04) != 0;
  const bool isSilent = (attrs.eventFlags & 0x01) != 0;

  if (isPreExisting) {
    rememberSeen(attrs.uid, hash);
    return;
  }
  if (attrs.eventId == 0 && seen) return;
  if (attrs.eventId == 1 && seen && seen->hash == hash) return;
  if (isSilent) {
    rememberSeen(attrs.uid, hash);
    return;
  }
  if (!isCall) {
    Serial.println("ble: notification ignored (only calls shown)");
    rememberSeen(attrs.uid, hash);
    return;
  }
  if (amsClientIsPlaying()) {
    Serial.println("ble: call suppressed while music is playing");
    rememberSeen(attrs.uid, hash);
    return;
  }

  String text = String("CALL ") + callCode(String(attrs.title));
  if (text.length() > 8) text.remove(8);
  text.trim();

  rememberSeen(attrs.uid, hash);
  bleDisplayClearTag(attrs.uid);
  if (bleDisplayEnqueue(BLE_PRIO_IMPORTANT, text, BLE_IMPORTANT_SHOW_MS, attrs.uid)) {
    Serial.printf("ble: display call -> %s\n", text.c_str());
  }
}
