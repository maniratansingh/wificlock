#include "ams_client.h"
#include "ble_companion.h"
#include "ble_companion_config.h"
#include "display_priority_manager.h"
#include <host/ble_gatt.h>
#include <host/ble_hs.h>
#include <os/os_mbuf.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>

// AMS (Apple Media Service) — Now Playing information only.
// Follows the standard Apple AMS flow used by Espressif's BLE AMS example:
// discover AMS -> enable Remote Command notifications -> wait 500 ms ->
// enable Entity Update -> write track/player/queue subscriptions -> parse
// Entity Update notifications; read Entity Attribute for truncated values.
// No remote command buttons are sent (music control buttons are not included).

enum AmsEntityId : uint8_t {
  AMS_ENTITY_PLAYER = 0,
  AMS_ENTITY_QUEUE = 1,
  AMS_ENTITY_TRACK = 2,
};

enum AmsGattOwner : uint8_t {
  AMS_OWNER_NONE = 0,
  AMS_OWNER_SUB,
  AMS_OWNER_ATTR,
};

enum AmsAttrPhase : uint8_t {
  AMS_ATTR_IDLE = 0,
  AMS_ATTR_WRITE_WAIT,
  AMS_ATTR_READ_ISSUED,
};

struct AmsEntityEvent {
  uint8_t entity;
  uint8_t attr;
  uint8_t flags;
  uint16_t len;
  uint8_t data[160];
};

struct AmsAttrReq {
  uint8_t entity;
  uint8_t attr;
};

static constexpr uint8_t AMS_ENTITY_EVENT_MAX = 12;
static constexpr uint8_t AMS_ATTR_QUEUE_MAX = 4;
static constexpr unsigned long AMS_GATT_TIMEOUT_MS = 3000UL;

static portMUX_TYPE amsMux = portMUX_INITIALIZER_UNLOCKED;

static uint16_t amsConnHandle = 0;
static uint16_t amsEntityUpdateHandle = 0;
static uint16_t amsEntityAttributeHandle = 0;
static bool amsReady = false;
static bool amsSubscribed = false;

// Incoming notification queue (written by NimBLE host task, drained by loop).
static AmsEntityEvent entityEvents[AMS_ENTITY_EVENT_MAX];
static uint8_t entityHead = 0, entityTail = 0, entityCount = 0;

// GATT procedure ownership / serialization.
static AmsGattOwner amsGattOwner = AMS_OWNER_NONE;

// Subscription writes (track, player, queue).
static uint8_t subStage = 0;
static bool subAnyFailed = false;
static volatile bool subWriteDone = true;
static volatile bool subWriteOk = false;
static unsigned long subWriteStartMs = 0;

// Entity Attribute read requests for truncated Entity Updates.
static AmsAttrReq attrQueue[AMS_ATTR_QUEUE_MAX];
static uint8_t attrHead = 0, attrTail = 0, attrCount = 0;
static AmsAttrPhase attrPhase = AMS_ATTR_IDLE;
static uint8_t pendingEntity = 0;
static uint8_t pendingAttr = 0;
static volatile bool attrWriteDone = true;
static volatile bool attrWriteOk = false;
static volatile bool attrReadDone = true;
static volatile bool attrReadOk = false;
static volatile uint16_t attrReadLength = 0;
static uint8_t attrReadBuffer[256];
static unsigned long attrPhaseStartMs = 0;

// Media metadata / playback state.
static char amsPlayerName[48] = "";
static char amsTrackTitle[96] = "";
static char amsTrackArtist[64] = "";
static char amsTrackAlbum[64] = "";
static float amsTrackDurationSec = -1.0f;
static float amsPlaybackRate = 0.0f;
static float amsElapsedSec = -1.0f;
static unsigned long amsElapsedBaseMs = 0;
static int8_t amsPlaybackState = -1;  // 0 paused, 1 playing, 2 rewinding, 3 fast-forwarding
static int amsQueueCount = -1;
static bool amsMediaDirty = false;
static bool amsMediaRelevant = false;
static unsigned long amsLastChangeMs = 0;
static String amsLastDisplayedText = "";
static int8_t amsPendingPlaybackState = -1;
static float amsPendingRate = 0.0f;
static float amsPendingElapsed = 0.0f;
static bool amsPendingHasElapsed = false;
static unsigned long amsPendingAtMs = 0;
static constexpr unsigned long AMS_STATE_SETTLE_MS = 300UL;

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static void amsReleaseToken() {
  if (amsGattOwner != AMS_OWNER_NONE) {
    amsGattOwner = AMS_OWNER_NONE;
    bleGattRelease();
  }
}

static bool amsAcquireToken(AmsGattOwner owner) {
  if (!bleGattTryAcquire()) return false;
  amsGattOwner = owner;
  return true;
}

static void markMediaDirty() {
  amsMediaDirty = true;
  amsLastChangeMs = millis();
}

static bool copyUtf8(char* dst, size_t dstSize, const uint8_t* src, uint16_t len) {
  if (!dst || dstSize == 0) return false;
  char tmp[166];
  size_t n = len;
  if (n >= sizeof(tmp)) n = sizeof(tmp) - 1;
  if (n && src) memcpy(tmp, src, n);
  tmp[n] = '\0';
  if (strcmp(dst, tmp) == 0) return false;
  strlcpy(dst, tmp, dstSize);
  return true;
}

static bool parseFloatValue(const char* s, float& out) {
  if (!s || !*s) return false;
  char* end = nullptr;
  float v = strtof(s, &end);
  if (end == s) return false;
  out = v;
  return true;
}

static bool parsePlaybackInfo(const uint8_t* data, uint16_t len) {
  char buf[96];
  size_t n = len;
  if (n >= sizeof(buf)) n = sizeof(buf) - 1;
  if (n && data) memcpy(buf, data, n);
  buf[n] = '\0';

  char* p = buf;
  char* comma1 = strchr(p, ',');
  if (comma1) *comma1++ = '\0';
  char* comma2 = comma1 ? strchr(comma1, ',') : nullptr;
  if (comma2) *comma2++ = '\0';

  int state = atoi(p);
  float rate = 0.0f;
  float elapsed = 0.0f;
  if (comma1) parseFloatValue(comma1, rate);
  if (comma2) parseFloatValue(comma2, elapsed);

  unsigned long now = millis();
  bool changed = false;
  if (state >= 0 && state <= 3) {
    if (state == 1 && rate <= 0.0f) rate = 1.0f;  // defensive: playing implies progression
    // Apple Music occasionally sends brief paused/playing flickers while
    // buffering or changing tracks. Debounce a state change for 300 ms so the
    // elapsed timer keeps moving smoothly; if the old state returns, cancel.
    if (amsPlaybackState >= 0 && state != (int)amsPlaybackState) {
      amsPendingPlaybackState = (int8_t)state;
      amsPendingRate = rate;
      amsPendingElapsed = elapsed;
      amsPendingHasElapsed = (comma2 != nullptr);
      amsPendingAtMs = now;
      return false;
    }
    amsPendingPlaybackState = -1;
    if (fabsf(amsPlaybackRate - rate) > 0.001f) changed = true;
    // A large elapsed jump (seek) should refresh the display; per-second tick
    // updates that match the expected progression are not display events.
    if (amsElapsedSec >= 0.0f) {
      float expected = amsElapsedSec;
      if (amsPlaybackState == 1 && amsPlaybackRate > 0.0f) {
        expected += ((float)(now - amsElapsedBaseMs) / 1000.0f) * amsPlaybackRate;
      }
      if (fabsf(elapsed - expected) > 3.0f) changed = true;
    } else {
      changed = true;
    }
    amsPlaybackState = (int8_t)state;
  }
  amsPlaybackRate = rate;
  if (comma2) {
    amsElapsedSec = elapsed;
    amsElapsedBaseMs = now;
  }
  Serial.printf("ble: AMS playback state=%d rate=%.2f elapsed=%.2f\n", state, rate, elapsed);
  return changed;
}

static void applyPendingPlaybackState(unsigned long now) {
  if (amsPendingPlaybackState < 0 || now - amsPendingAtMs < AMS_STATE_SETTLE_MS) return;
  int8_t newState = amsPendingPlaybackState;
  float current = amsElapsedSec;
  if (amsPlaybackState == 1 && amsPlaybackRate > 0.0f && current >= 0.0f) {
    current += ((float)(now - amsElapsedBaseMs) / 1000.0f) * amsPlaybackRate;
  }
  bool changed = (amsPlaybackState != newState);
  amsPlaybackState = newState;
  amsPlaybackRate = amsPendingRate;
  if (newState == 0) {
    if (current < 0.0f && amsPendingHasElapsed) current = amsPendingElapsed;
    amsElapsedSec = current;
    amsElapsedBaseMs = now;
  } else if (amsPendingHasElapsed) {
    amsElapsedSec = amsPendingElapsed;
    amsElapsedBaseMs = amsPendingAtMs;
  }
  amsPendingPlaybackState = -1;
  Serial.printf("ble: AMS playback state applied=%d\n", (int)newState);
  if (changed) markMediaDirty();
}

static void resetMediaState() {
  amsPlayerName[0] = '\0';
  amsTrackTitle[0] = '\0';
  amsTrackArtist[0] = '\0';
  amsTrackAlbum[0] = '\0';
  amsTrackDurationSec = -1.0f;
  amsPlaybackRate = 0.0f;
  amsElapsedSec = -1.0f;
  amsElapsedBaseMs = 0;
  amsPlaybackState = -1;
  amsPendingPlaybackState = -1;
  amsPendingRate = 0.0f;
  amsPendingElapsed = 0.0f;
  amsPendingHasElapsed = false;
  amsPendingAtMs = 0;
  amsQueueCount = -1;
  amsMediaDirty = false;
  amsMediaRelevant = false;
  amsLastChangeMs = 0;
  amsLastDisplayedText = "";
  bleDisplayClearPriority(BLE_PRIO_MEDIA);
}

static void clearAttrQueue() {
  attrHead = attrTail = attrCount = 0;
  attrPhase = AMS_ATTR_IDLE;
  attrWriteDone = true;
  attrReadDone = true;
}

static void clearEntityEventQueue() {
  portENTER_CRITICAL(&amsMux);
  entityHead = entityTail = entityCount = 0;
  portEXIT_CRITICAL(&amsMux);
}

static void handleEntityValue(uint8_t entity, uint8_t attr, const uint8_t* data, uint16_t len) {
  bool changed = false;
  if (entity == AMS_ENTITY_TRACK) {
    if (attr == 0) {
      if (copyUtf8(amsTrackArtist, sizeof(amsTrackArtist), data, len)) {
        Serial.printf("ble: AMS artist: %s\n", amsTrackArtist);
        changed = true;
      }
    } else if (attr == 1) {
      if (copyUtf8(amsTrackAlbum, sizeof(amsTrackAlbum), data, len)) {
        Serial.printf("ble: AMS album: %s\n", amsTrackAlbum);
        changed = true;
      }
    } else if (attr == 2) {
      if (copyUtf8(amsTrackTitle, sizeof(amsTrackTitle), data, len)) {
        Serial.printf("ble: AMS title: %s\n", amsTrackTitle);
        changed = true;
      }
    } else if (attr == 3) {
      char buf[32];
      size_t n = len;
      if (n >= sizeof(buf)) n = sizeof(buf) - 1;
      if (n && data) memcpy(buf, data, n);
      buf[n] = '\0';
      float v = -1.0f;
      if (parseFloatValue(buf, v)) {
        if (fabsf(v - amsTrackDurationSec) > 0.05f) changed = true;
        amsTrackDurationSec = v;
        Serial.printf("ble: AMS duration: %s\n", buf);
      }
    }
  } else if (entity == AMS_ENTITY_PLAYER) {
    if (attr == 0) {
      if (copyUtf8(amsPlayerName, sizeof(amsPlayerName), data, len)) {
        Serial.printf("ble: AMS player: %s\n", amsPlayerName);
        changed = true;
      }
    } else if (attr == 1) {
      changed = parsePlaybackInfo(data, len);
    }
  } else if (entity == AMS_ENTITY_QUEUE) {
    if (attr == 1) {
      char buf[24];
      size_t n = len;
      if (n >= sizeof(buf)) n = sizeof(buf) - 1;
      if (n && data) memcpy(buf, data, n);
      buf[n] = '\0';
      int count = atoi(buf);
      if (count >= 0 && count != amsQueueCount) {
        amsQueueCount = count;
        changed = true;
        Serial.printf("ble: AMS queue count: %d\n", count);
      }
    }
  }
  if (changed) markMediaDirty();
}

static void enqueueEntityEvent(uint8_t entity, uint8_t attr, uint8_t flags,
                               const uint8_t* data, uint16_t len) {
  AmsEntityEvent evt{};
  evt.entity = entity;
  evt.attr = attr;
  evt.flags = flags;
  if (len > sizeof(evt.data)) {
    // Our local buffer is smaller than the value; refetch the full value.
    evt.flags |= 0x01;
    len = sizeof(evt.data);
  }
  evt.len = len;
  if (len && data) memcpy(evt.data, data, len);

  portENTER_CRITICAL(&amsMux);
  if (entityCount >= AMS_ENTITY_EVENT_MAX) {
    entityHead = (entityHead + 1) % AMS_ENTITY_EVENT_MAX;
    entityCount--;
  }
  entityEvents[entityTail] = evt;
  entityTail = (entityTail + 1) % AMS_ENTITY_EVENT_MAX;
  entityCount++;
  portEXIT_CRITICAL(&amsMux);
}

static void enqueueAttrRequest(uint8_t entity, uint8_t attr) {
  if (attrPhase != AMS_ATTR_IDLE && pendingEntity == entity && pendingAttr == attr) return;
  for (uint8_t i = 0; i < attrCount; i++) {
    uint8_t idx = (attrHead + i) % AMS_ATTR_QUEUE_MAX;
    if (attrQueue[idx].entity == entity && attrQueue[idx].attr == attr) return;
  }
  if (attrCount >= AMS_ATTR_QUEUE_MAX) {
    attrHead = (attrHead + 1) % AMS_ATTR_QUEUE_MAX;
    attrCount--;
  }
  attrQueue[attrTail].entity = entity;
  attrQueue[attrTail].attr = attr;
  attrTail = (attrTail + 1) % AMS_ATTR_QUEUE_MAX;
  attrCount++;
}

// ---------------------------------------------------------------------------
// GATT callbacks (NimBLE host task)
// ---------------------------------------------------------------------------

static int amsSubWriteCallback(uint16_t connHandle, const struct ble_gatt_error* error,
                               struct ble_gatt_attr* attr, void* arg) {
  (void)attr;
  (void)arg;
  if (connHandle != amsConnHandle) return 0;
  subWriteOk = (error == nullptr || error->status == 0);
  subWriteDone = true;
  return 0;
}

static int amsAttrWriteCallback(uint16_t connHandle, const struct ble_gatt_error* error,
                                struct ble_gatt_attr* attr, void* arg) {
  (void)attr;
  (void)arg;
  if (connHandle != amsConnHandle) return 0;
  attrWriteOk = (error == nullptr || error->status == 0);
  attrWriteDone = true;
  return 0;
}

static int amsAttrReadCallback(uint16_t connHandle, const struct ble_gatt_error* error,
                               struct ble_gatt_attr* attr, void* arg) {
  (void)arg;
  if (connHandle != amsConnHandle) return 0;
  if (error && error->status != 0) {
    attrReadOk = false;
    attrReadLength = 0;
    attrReadDone = true;
    return 0;
  }
  attrReadOk = true;
  uint16_t len = 0;
  if (attr && attr->om) {
    len = OS_MBUF_PKTLEN(attr->om);
    if (len > sizeof(attrReadBuffer)) len = sizeof(attrReadBuffer);
    if (len > 0) os_mbuf_copydata(attr->om, 0, len, attrReadBuffer);
  }
  attrReadLength = len;
  attrReadDone = true;
  return 0;
}

// ---------------------------------------------------------------------------
// Now Playing display formatting
// ---------------------------------------------------------------------------

static String formatDuration(float seconds) {
  if (seconds < 0) return "";
  int total = (int)(seconds + 0.5f);
  int h = total / 3600;
  int m = (total % 3600) / 60;
  int s = total % 60;
  char buf[20];
  if (h > 0) snprintf(buf, sizeof(buf), "%d:%02d:%02d", h, m, s);
  else snprintf(buf, sizeof(buf), "%d:%02d", m, s);
  return String(buf);
}

// ---------------------------------------------------------------------------
// GATT operation start helpers (main loop, token free)
// ---------------------------------------------------------------------------

static bool startNextSubscriptionWrite(unsigned long now) {
  static const uint8_t trackCmd[] = { AMS_ENTITY_TRACK, 0, 1, 2, 3 };
  static const uint8_t playerCmd[] = { AMS_ENTITY_PLAYER, 0, 1, 2 };
  static const uint8_t queueCmd[] = { AMS_ENTITY_QUEUE, 0, 1, 2, 3 };
  if (subStage >= 3 || !amsEntityUpdateHandle || !amsConnHandle) return false;
  const uint8_t* cmd = nullptr;
  uint16_t len = 0;
  if (subStage == 0) { cmd = trackCmd; len = sizeof(trackCmd); }
  else if (subStage == 1) { cmd = playerCmd; len = sizeof(playerCmd); }
  else { cmd = queueCmd; len = sizeof(queueCmd); }

  if (!amsAcquireToken(AMS_OWNER_SUB)) return false;
  subWriteDone = false;
  subWriteOk = false;
  subWriteStartMs = now;
  int rc = ble_gattc_write_flat(amsConnHandle, amsEntityUpdateHandle, cmd, len,
                                amsSubWriteCallback, nullptr);
  if (rc != 0) {
    Serial.printf("ble: AMS subscribe write %u failed rc=%d\n", subStage, rc);
    amsReleaseToken();
    subAnyFailed = true;
    subStage++;
    if (subStage >= 3) {
      amsSubscribed = true;
      Serial.println("ble: AMS entity subscriptions failed");
    }
    return false;
  }
  return true;
}

static bool startNextAttrRequest(unsigned long now) {
  if (attrPhase != AMS_ATTR_IDLE || attrCount == 0 || !amsEntityAttributeHandle) return false;
  uint8_t entity = attrQueue[attrHead].entity;
  uint8_t attr = attrQueue[attrHead].attr;
  attrHead = (attrHead + 1) % AMS_ATTR_QUEUE_MAX;
  attrCount--;

  if (!amsAcquireToken(AMS_OWNER_ATTR)) {
    // Token busy: put request back at the head (queue has room since we just popped).
    attrHead = (attrHead + AMS_ATTR_QUEUE_MAX - 1) % AMS_ATTR_QUEUE_MAX;
    attrQueue[attrHead].entity = entity;
    attrQueue[attrHead].attr = attr;
    attrCount++;
    return false;
  }

  pendingEntity = entity;
  pendingAttr = attr;
  attrPhase = AMS_ATTR_WRITE_WAIT;
  attrWriteDone = false;
  attrWriteOk = false;
  attrPhaseStartMs = now;
  uint8_t cmd[2] = { entity, attr };
  int rc = ble_gattc_write_flat(amsConnHandle, amsEntityAttributeHandle, cmd, sizeof(cmd),
                                amsAttrWriteCallback, nullptr);
  if (rc != 0) {
    Serial.printf("ble: AMS entity attribute write failed rc=%d\n", rc);
    amsReleaseToken();
    attrPhase = AMS_ATTR_IDLE;
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

void amsClientInit() {
  amsConnHandle = 0;
  amsEntityUpdateHandle = 0;
  amsEntityAttributeHandle = 0;
  amsReady = false;
  amsSubscribed = false;
  amsGattOwner = AMS_OWNER_NONE;
  subStage = 0;
  subAnyFailed = false;
  subWriteDone = true;
  clearEntityEventQueue();
  clearAttrQueue();
  resetMediaState();
}

void amsClientConfigure(uint16_t connHandle, uint16_t remoteCommandHandle,
                        uint16_t entityUpdateHandle, uint16_t entityAttributeHandle) {
  (void)remoteCommandHandle;
  amsConnHandle = connHandle;
  amsEntityUpdateHandle = entityUpdateHandle;
  amsEntityAttributeHandle = entityAttributeHandle;
  amsReady = false;
}

void amsClientOnSubscribed() {
  amsReleaseToken();
  amsReady = true;
  amsSubscribed = false;
  subStage = 0;
  subAnyFailed = false;
  subWriteDone = true;
  clearAttrQueue();
  Serial.println("ble: AMS media info enabled, subscribing to entities");
}

void amsClientOnDisconnected() {
  amsReleaseToken();
  amsReady = false;
  amsSubscribed = false;
  amsConnHandle = 0;
  amsEntityUpdateHandle = 0;
  amsEntityAttributeHandle = 0;
  subStage = 0;
  subAnyFailed = false;
  subWriteDone = true;
  clearEntityEventQueue();
  clearAttrQueue();
  resetMediaState();
}

bool amsClientIsReady() {
  return amsReady;
}

void amsClientOnEntityUpdate(const uint8_t* data, uint16_t len) {
  if (!data || len < 3) return;
  enqueueEntityEvent(data[0], data[1], data[2], data + 3, (uint16_t)(len - 3));
}

void amsClientLoop() {
  if (!amsReady || !amsConnHandle) return;
  unsigned long now = millis();
  applyPendingPlaybackState(now);

  // 1. Poll current GATT operation completion / timeout.
  if (amsGattOwner == AMS_OWNER_SUB) {
    if (subWriteDone) {
      subWriteDone = false;
      bool ok = subWriteOk;
      amsReleaseToken();
      if (!ok) {
        subAnyFailed = true;
        Serial.printf("ble: AMS subscribe write %u rejected\n", subStage);
      }
      subStage++;
      if (subStage >= 3) {
        amsSubscribed = true;
        if (subAnyFailed) Serial.println("ble: AMS entity subscriptions completed with errors");
        else Serial.println("ble: AMS entity updates subscribed (track/player/queue)");
      }
    } else if (now - subWriteStartMs > AMS_GATT_TIMEOUT_MS) {
      Serial.printf("ble: AMS subscribe write %u timeout\n", subStage);
      subWriteDone = false;
      subAnyFailed = true;
      amsReleaseToken();
      subStage++;
      if (subStage >= 3) {
        amsSubscribed = true;
        Serial.println("ble: AMS entity subscriptions timed out");
      }
    }
  } else if (amsGattOwner == AMS_OWNER_ATTR) {
    if (attrPhase == AMS_ATTR_WRITE_WAIT) {
      if (attrWriteDone) {
        attrWriteDone = false;
        if (attrWriteOk) {
          attrPhase = AMS_ATTR_READ_ISSUED;
          attrReadDone = false;
          attrReadOk = false;
          attrReadLength = 0;
          attrPhaseStartMs = millis();
          int rc = ble_gattc_read(amsConnHandle, amsEntityAttributeHandle,
                                  amsAttrReadCallback, nullptr);
          if (rc != 0) {
            Serial.printf("ble: AMS entity attribute read request failed rc=%d\n", rc);
            amsReleaseToken();
            attrPhase = AMS_ATTR_IDLE;
          }
        } else {
          Serial.println("ble: AMS entity attribute request rejected");
          amsReleaseToken();
          attrPhase = AMS_ATTR_IDLE;
        }
      } else if (now - attrPhaseStartMs > AMS_GATT_TIMEOUT_MS) {
        Serial.println("ble: AMS entity attribute write timeout");
        attrWriteDone = false;
        amsReleaseToken();
        attrPhase = AMS_ATTR_IDLE;
      }
    } else if (attrPhase == AMS_ATTR_READ_ISSUED) {
      if (attrReadDone) {
        attrReadDone = false;
        bool ok = attrReadOk;
        uint16_t len = attrReadLength;
        if (ok && len > 0) {
          uint8_t local[256];
          if (len > sizeof(local)) len = sizeof(local);
          memcpy(local, attrReadBuffer, len);
          handleEntityValue(pendingEntity, pendingAttr, local, len);
        } else {
          Serial.printf("ble: AMS entity attribute read failed (entity=%u attr=%u)\n",
                        pendingEntity, pendingAttr);
        }
        amsReleaseToken();
        attrPhase = AMS_ATTR_IDLE;
      } else if (now - attrPhaseStartMs > AMS_GATT_TIMEOUT_MS) {
        Serial.println("ble: AMS entity attribute read timeout");
        attrReadDone = false;
        amsReleaseToken();
        attrPhase = AMS_ATTR_IDLE;
      }
    }
  }

  // 2. Drain Entity Update notifications.
  for (;;) {
    AmsEntityEvent evt{};
    bool have = false;
    portENTER_CRITICAL(&amsMux);
    if (entityCount > 0) {
      evt = entityEvents[entityHead];
      entityHead = (entityHead + 1) % AMS_ENTITY_EVENT_MAX;
      entityCount--;
      have = true;
    }
    portEXIT_CRITICAL(&amsMux);
    if (!have) break;

    if (evt.flags & 0x01) {  // EntityUpdateFlagTruncated
      enqueueAttrRequest(evt.entity, evt.attr);
    } else {
      handleEntityValue(evt.entity, evt.attr, evt.data, evt.len);
    }
  }

  // 3. Start one new GATT procedure when the shared token is free.
  if (amsGattOwner == AMS_OWNER_NONE) {
    if (!amsSubscribed && subStage < 3) {
      startNextSubscriptionWrite(now);
    } else if (attrPhase == AMS_ATTR_IDLE && attrCount > 0) {
      startNextAttrRequest(now);
    }
  }

  // 4. Debounced media state update. Music is rendered as a persistent
  // Now Playing screen by the main display engine whenever amsMediaRelevant
  // is true; normal notifications are suppressed there.
  if (amsMediaDirty && millis() - amsLastChangeMs >= BLE_MEDIA_SETTLE_MS) {
    amsMediaDirty = false;
    bool hasMetadata = amsTrackTitle[0] || amsPlayerName[0] || amsTrackArtist[0];
    bool stopped = (amsQueueCount == 0) || !hasMetadata;
    if (!stopped) {
      if (!amsMediaRelevant) {
        Serial.printf("ble: Now Playing screen ON -> %s\n",
                      amsTrackTitle[0] ? amsTrackTitle : amsPlayerName);
      }
      amsMediaRelevant = true;
    } else {
      if (amsMediaRelevant) Serial.println("ble: Now Playing screen OFF");
      amsMediaRelevant = false;
      amsLastDisplayedText = "";
      bleDisplayClearPriority(BLE_PRIO_MEDIA);
    }
  }
}

bool amsClientMediaActive() {
  return amsMediaRelevant;
}

bool amsClientIsPlaying() {
  return amsMediaRelevant && amsPlaybackState == 1;
}

bool amsClientGetNowPlaying(AmsNowPlaying& out) {
  memset(&out, 0, sizeof(out));
  out.active = amsMediaRelevant;
  out.playbackState = amsPlaybackState;
  out.durationSec = amsTrackDurationSec;
  out.elapsedSec = amsElapsedSec;
  out.elapsedBaseMs = amsElapsedBaseMs;
  out.rate = amsPlaybackRate;
  strlcpy(out.title, amsTrackTitle[0] ? amsTrackTitle : amsPlayerName, sizeof(out.title));
  strlcpy(out.player, amsPlayerName, sizeof(out.player));
  return out.active;
}
