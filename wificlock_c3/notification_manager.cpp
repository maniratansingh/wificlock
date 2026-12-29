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

  // --- Short sender/name (never scroll full message bodies) ---
  auto firstToken = [](String s, size_t maxLen) {
    s.trim();
    int sp = s.indexOf(' ');
    if (sp > 0) s = s.substring(0, sp);
    if (s.length() > maxLen) s.remove(maxLen);
    s.trim();
    return s;
  };

  String sourceTitle = title.length() ? title : subtitle;
  String sender = firstToken(sourceTitle, 8);
  if (!sender.length()) {
    String appToken = firstToken(appUpper, 8);
    sender = appToken.length() ? appToken : String("NOTIFY");
  }

  // While music is playing, notifications are suppressed so the Now Playing
  // screen stays steady; they resume showing once playback stops.
  if (amsClientIsPlaying()) {
    Serial.println("ble: notification suppressed while music is playing");
    rememberSeen(attrs.uid, hash);
    return;
  }

  // Messages are intentionally not handled at all for now: no OTP parsing,
  // no SMS/iMessage/WhatsApp/chat/mail previews. This avoids confusing or
  // garbled message text on the clock. Calls and other app notifications still
  // show as one-page compact short titles.
  bool isMessageNotification =
      appIdLower.indexOf("mobilesms") >= 0 || appIdLower.indexOf("sms") >= 0 ||
      appIdLower.indexOf("whatsapp") >= 0 || appIdLower.indexOf("mail") >= 0 ||
      appIdLower.indexOf("telegram") >= 0 || appIdLower.indexOf("signal") >= 0 ||
      appIdLower.indexOf("instagram") >= 0 || appIdLower.indexOf("slack") >= 0 ||
      appIdLower.indexOf("messenger") >= 0 || appIdLower.indexOf("wechat") >= 0 ||
      appUpper.indexOf("MESSAGES") >= 0 || appUpper.indexOf("SMS") >= 0 ||
      appUpper.indexOf("WHATSAPP") >= 0 || appUpper.indexOf("MAIL") >= 0 ||
      appUpper.indexOf("EMAIL") >= 0 || appUpper.indexOf("TELEGRAM") >= 0 ||
      appUpper.indexOf("SIGNAL") >= 0 || appUpper.indexOf("INSTAGRAM") >= 0 ||
      appUpper.indexOf("SLACK") >= 0 || appUpper.indexOf("MESSENGER") >= 0;
  if (isMessageNotification && !isIncomingCall) {
    Serial.println("ble: message notification ignored");
    rememberSeen(attrs.uid, hash);
    return;
  }

  // All BLE notifications are one-page compact pages: max 8 characters in
  // the 3x5 font fits the 32-column matrix exactly with no scrolling.
  auto fit8 = [](String s) {
    s.trim();
    if (s.length() > 8) s.remove(8);
    s.trim();
    return s;
  };

  String text;
  uint8_t priority = (isImportant || isIncomingCall) ? BLE_PRIO_IMPORTANT : BLE_PRIO_NOTIFICATION;
  if (isIncomingCall) {
    text = fit8(String("CALL ") + sender);
  } else {
    // Other apps: short sender/title first word only.
    text = fit8(sender);
  }

  rememberSeen(attrs.uid, hash);
  // Replace any queued copy of the same notification (modified/updated UID).
  bleDisplayClearTag(attrs.uid);

  const uint32_t duration = (priority == BLE_PRIO_IMPORTANT) ? BLE_IMPORTANT_SHOW_MS : BLE_NOTIFICATION_SHOW_MS;
  if (bleDisplayEnqueue(priority, text, duration, attrs.uid)) {
    Serial.printf("ble: display notification -> %s\n", text.c_str());
  }
}
