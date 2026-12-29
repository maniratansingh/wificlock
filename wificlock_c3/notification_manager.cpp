#include "notification_manager.h"
#include "ble_battery.h"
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

static uint32_t hashAttributes(const AncsNotificationAttributes& attrs) {
  uint32_t h = 2166136261u;
  const char* parts[5] = { attrs.appId, attrs.appName, attrs.title, attrs.subtitle, attrs.message };
  for (uint8_t p = 0; p < 5; p++) {
    for (const char* s = parts[p]; *s; s++) {
      h ^= (uint8_t)(*s);
      h *= 16777619u;
    }
    h ^= 0xFFu;
    h *= 16777619u;
  }
  return h;
}

static String lowerCopy(const char* s) {
  String out;
  if (!s) return out;
  while (*s) {
    char c = *s++;
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    out += c;
  }
  return out;
}

static bool isSystemBatteryAlertApp(const char* appId) {
  // Strict allow-list: only the iOS system UI (SpringBoard) may raise a
  // low-battery warning. Never infer battery state from third-party apps.
  if (!appId || !appId[0]) return false;
  return strcasecmp(appId, "com.apple.springboard") == 0;
}

static int extractPercentFromText(const String& text) {
  for (size_t i = 0; i < text.length(); i++) {
    if (text[i] == '%') {
      int end = (int)i - 1;
      while (end >= 0 && text[end] == ' ') end--;
      int start = end;
      while (start >= 0 && text[start] >= '0' && text[start] <= '9') start--;
      if (end > start) {
        int value = 0;
        for (int j = start + 1; j <= end; j++) value = value * 10 + (text[j] - '0');
        if (value >= 1 && value <= 100) return value;
      }
    }
  }
  return -1;
}

static bool detectLowBatteryNotification(const AncsNotificationAttributes& attrs, int& percentOut) {
  if (!isSystemBatteryAlertApp(attrs.appId)) return false;
  String text = lowerCopy(attrs.title) + " " + lowerCopy(attrs.subtitle) + " " + lowerCopy(attrs.message);
  bool wording = text.indexOf("low battery") >= 0 || text.indexOf("battery low") >= 0 ||
                 text.indexOf("battery is low") >= 0 || text.indexOf("battery remaining") >= 0 ||
                 text.indexOf("remaining battery") >= 0 || text.indexOf("battery level is low") >= 0 ||
                 text.indexOf("charge your iphone") >= 0;
  if (!wording) return false;
  percentOut = extractPercentFromText(text);
  return true;
}

static String resolveAppName(const AncsNotificationAttributes& attrs) {
  // 1. Display name resolved through the standard ANCS Get App Attributes command.
  if (attrs.appName[0]) {
    String resolved = bleSanitizeText(String(attrs.appName));
    if (resolved.length()) {
      if (resolved.length() > 24) resolved.remove(24);
      resolved.trim();
      if (resolved.length()) return resolved;
    }
  }

  struct AppMap { const char* id; const char* label; };
  static const AppMap maps[] = {
    {"net.whatsapp.WhatsApp", "WHATSAPP"},
    {"com.apple.MobileSMS", "MESSAGES"},
    {"com.apple.mobilemail", "EMAIL"},
    {"com.apple.mobilephone", "PHONE"},
    {"com.apple.facetime", "FACETIME"},
    {"com.apple.MobileAddressBook", "CONTACTS"},
    {"com.apple.mobileslideshow", "PHOTOS"},
    {"com.apple.camera", "CAMERA"},
    {"com.apple.Maps", "MAPS"},
    {"com.apple.mobilecal", "CALENDAR"},
    {"com.apple.reminders", "REMINDERS"},
    {"com.apple.mobilenotes", "NOTES"},
    {"com.apple.Preferences", "SETTINGS"},
    {"com.apple.AppStore", "APP STORE"},
    {"com.apple.Music", "MUSIC"},
    {"com.apple.podcasts", "PODCASTS"},
    {"com.apple.news", "NEWS"},
    {"com.apple.Health", "HEALTH"},
    {"com.apple.mobiletimer", "CLOCK"},
    {"com.apple.weather", "WEATHER"},
    {"com.apple.Passbook", "WALLET"},
    {"com.apple.shortcuts", "SHORTCUTS"},
    {"com.apple.DocumentsApp", "FILES"},
    {"com.apple.SafariViewService", "SAFARI"},
    {"com.apple.springboard", "IPHONE"},
    {"com.google.Gmail", "GMAIL"},
    {"com.microsoft.Outlook", "OUTLOOK"},
    {"com.instagram.instagram", "INSTAGRAM"},
    {"org.telegram.Telegram-iOS", "TELEGRAM"},
    {"org.whispersystems.signal", "SIGNAL"},
    {"com.tinyspeck.chatlyio", "SLACK"},
    {"com.spotify.client", "SPOTIFY"},
    {"com.apple.YouTube", "YOUTUBE"},
    {"com.google.YouTube", "YOUTUBE"},
    {"com.burbn.instagram", "INSTAGRAM"},
  };

  // 2. Known bundle identifier mapping.
  if (attrs.appId[0]) {
    for (size_t i = 0; i < sizeof(maps) / sizeof(maps[0]); i++) {
      if (strcasecmp(attrs.appId, maps[i].id) == 0) return String(maps[i].label);
    }
    // 3. Fallback: sanitized last bundle-id component.
    String fallback = String(attrs.appId);
    int dot = fallback.lastIndexOf('.');
    if (dot >= 0 && dot + 1 < (int)fallback.length()) fallback = fallback.substring(dot + 1);
    String clean = bleSanitizeText(fallback);
    if (clean.length()) {
      if (clean.length() > 24) clean.remove(24);
      return clean;
    }
  }
  return String("NOTIFICATION");
}

void notificationManagerHandleRemoved(uint32_t uid) {
  removedUids[removedIndex] = uid;
  removedAtMs[removedIndex] = millis();
  removedIndex = (removedIndex + 1) % REMOVED_MAX;
  forgetSeen(uid);
  bleDisplayClearTag(uid);
  Serial.printf("ble: ANCS removed uid=%lu\n", (unsigned long)uid);
}

void notificationManagerHandleAttributes(const AncsNotificationAttributes& attrs) {
  if (wasRecentlyRemoved(attrs.uid)) {
    Serial.printf("ble: ignoring stale attributes for removed uid=%lu\n", (unsigned long)attrs.uid);
    return;
  }

  const uint32_t hash = hashAttributes(attrs);
  SeenNotification* seen = findSeen(attrs.uid);
  const bool isPreExisting = (attrs.eventFlags & 0x04) != 0;   // EventFlagPreExisting
  const bool isSilent = (attrs.eventFlags & 0x01) != 0;         // EventFlagSilent
  const bool isImportant = (attrs.eventFlags & 0x02) != 0;      // EventFlagImportant
  const bool isIncomingCall = attrs.categoryId == 1;            // CategoryIDIncomingCall

  Serial.printf("ble: ANCS %s uid=%lu cat=%u flags=0x%02x app=%s name=%s\n",
                attrs.eventId == 1 ? "modified" : "added",
                (unsigned long)attrs.uid, attrs.categoryId, attrs.eventFlags,
                attrs.appId[0] ? attrs.appId : "(none)",
                attrs.appName[0] ? attrs.appName : "(fallback)");
  if (attrs.title[0]) Serial.printf("ble:   title=%s\n", attrs.title);
  if (attrs.subtitle[0]) Serial.printf("ble:   subtitle=%s\n", attrs.subtitle);
  if (attrs.message[0]) Serial.printf("ble:   message=%s\n", attrs.message);
  if (attrs.date[0]) Serial.printf("ble:   date=%s\n", attrs.date);
  if (attrs.positiveAction[0] || attrs.negativeAction[0]) {
    Serial.printf("ble:   actions=+%s / -%s\n",
                  attrs.positiveAction[0] ? attrs.positiveAction : "-",
                  attrs.negativeAction[0] ? attrs.negativeAction : "-");
  }

  // Low battery system alert detection must run before display suppression so
  // the dedicated top-priority warning is generated. Pre-existing notifications
  // are ignored to avoid stale warnings after reconnecting.
  if (!isPreExisting) {
    int percent = -1;
    if (detectLowBatteryNotification(attrs, percent)) {
      Serial.printf("ble: iOS system low battery alert (percent=%d)\n", percent);
      bleBatteryOnAncsLowBattery(percent);
      return; // dedicated battery warning takes over
    }
  }

  if (isPreExisting) {
    Serial.println("ble: skip pre-existing notification (no history replay)");
    rememberSeen(attrs.uid, hash);
    return;
  }

  if (attrs.eventId == 0 && seen) {
    Serial.println("ble: duplicate notification UID ignored");
    return;
  }
  if (attrs.eventId == 1 && seen && seen->hash == hash) {
    Serial.println("ble: modified notification unchanged; ignored");
    return;
  }
  if (isSilent) {
    Serial.println("ble: silent notification suppressed from display");
    rememberSeen(attrs.uid, hash);
    return;
  }

  String appUpper = resolveAppName(attrs);
  String title = bleSanitizeText(String(attrs.title));
  String subtitle = bleSanitizeText(String(attrs.subtitle));
  String message = bleSanitizeText(String(attrs.message));
  String appIdLower = lowerCopy(attrs.appId);

  String text;
  if (isIncomingCall) {
    text = "INCOMING CALL";
    if (title.length()) text += ": " + title;
  } else if (appIdLower.indexOf("mail") >= 0 || appUpper.indexOf("MAIL") >= 0 ||
             appUpper.indexOf("EMAIL") >= 0 || appUpper.indexOf("GMAIL") >= 0 ||
             appUpper.indexOf("OUTLOOK") >= 0) {
    text = appUpper + ": ";
    text += title.length() ? title : "NEW EMAIL";
    String subject = subtitle.length() ? subtitle : message;
    if (subject.length()) text += " - " + subject;
  } else if (appUpper == "WHATSAPP" || appUpper == "MESSAGES" || appUpper == "SIGNAL" ||
             appUpper == "TELEGRAM" || appUpper == "INSTAGRAM" || appUpper == "SLACK") {
    text = appUpper + ": ";
    text += title.length() ? title : "NEW MESSAGE";
    String body = message.length() ? message : subtitle;
    if (body.length()) text += " - " + body;
  } else {
    text = appUpper + ": ";
    String primary = title.length() ? title : (subtitle.length() ? subtitle : message);
    if (!primary.length()) primary = "NEW NOTIFICATION";
    text += primary;
    String body = title.length() && message.length() ? message : "";
    if (body.length()) text += " - " + body;
  }

  rememberSeen(attrs.uid, hash);
  // Replace any queued copy of the same notification (modified/updated UID).
  bleDisplayClearTag(attrs.uid);

  const uint8_t priority = (isImportant || isIncomingCall) ? BLE_PRIO_IMPORTANT : BLE_PRIO_NOTIFICATION;
  const uint32_t duration = (isImportant || isIncomingCall) ? BLE_IMPORTANT_SHOW_MS : BLE_NOTIFICATION_SHOW_MS;
  if (bleDisplayEnqueue(priority, text, duration, false, attrs.uid)) {
    Serial.printf("ble: display notification -> %s\n", text.c_str());
  }
}
