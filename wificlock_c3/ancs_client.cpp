#include "ancs_client.h"
#include "notification_manager.h"
#include "ble_companion.h"
#include "ble_companion_config.h"
#include <host/ble_att.h>
#include <host/ble_gatt.h>
#include <host/ble_hs.h>
#include <host/ble_hs_mbuf.h>
#include <os/os_mbuf.h>
#include <string.h>
#include <strings.h>

// ANCS (Apple Notification Center Service) client.
// Follows the standard Apple ANCS command/response format and Espressif's
// official NimBLE ANCS example flow: bond -> secure -> discover ANCS ->
// subscribe Data Source first, then Notification Source -> fetch attributes
// through the Control Point and read the fragmented Data Source responses.

static constexpr uint8_t ANCS_CMD_GET_NOTIFICATION_ATTRIBUTES = 0;
static constexpr uint8_t ANCS_CMD_GET_APP_ATTRIBUTES = 1;
static constexpr uint8_t ANCS_EVENT_ADDED = 0;
static constexpr uint8_t ANCS_EVENT_MODIFIED = 1;
static constexpr uint8_t ANCS_EVENT_REMOVED = 2;
static constexpr uint8_t ANCS_EVENT_FLAG_PREEXISTING = 0x04;

static constexpr unsigned long ANCS_DS_IDLE_MS = 500UL;
static constexpr unsigned long ANCS_WRITE_TIMEOUT_MS = 1500UL;
static constexpr unsigned long ANCS_ATTR_TIMEOUT_MS = 2500UL;
static constexpr unsigned long ANCS_APP_TIMEOUT_MS = 1500UL;

static constexpr uint8_t ANCS_INCOMING_MAX = 12;
static constexpr uint8_t ANCS_APP_CACHE_MAX = 10;
static constexpr uint16_t ANCS_DS_BUFFER_SIZE = 1536;

struct AncsIncomingEvent {
  uint32_t uid;
  uint8_t eventId;
  uint8_t flags;
  uint8_t category;
};

struct AppNameCacheEntry {
  char appId[80];
  char displayName[64];
  bool valid;
};

enum AncsReqKind : uint8_t {
  ANCS_REQ_NONE = 0,
  ANCS_REQ_NOTIF_ATTRS,
  ANCS_REQ_APP_ATTRS,
};

static portMUX_TYPE ancsMux = portMUX_INITIALIZER_UNLOCKED;

static uint16_t ancsConnHandle = 0;
static uint16_t ancsNotifHandle = 0;
static uint16_t ancsControlPointHandle = 0;
static uint16_t ancsDataHandle = 0;
static volatile bool ancsReadyFlag = false;
static volatile uint16_t ancsMtu = 23;

// Ring buffer written by the NimBLE host task, drained by the main loop.
static AncsIncomingEvent incomingEvents[ANCS_INCOMING_MAX];
static uint8_t incomingHead = 0, incomingTail = 0, incomingCount = 0;

// Pending notification-source events (main loop only).
static AncsIncomingEvent pendingRequests[BLE_ANCS_PENDING_MAX];
static uint8_t pendingHead = 0, pendingTail = 0, pendingCount = 0;

// Fragmented Data Source response assembled across notifications.
static uint8_t dsBuffer[ANCS_DS_BUFFER_SIZE];
static uint16_t dsBufferLen = 0;
static bool dsBufferPending = false;
static bool dsBufferFinalChunk = false;
static unsigned long dsBufferLastRxMs = 0;
static uint8_t dsProcessBuffer[ANCS_DS_BUFFER_SIZE];

// App display-name cache resolved through standard ANCS Get App Attributes.
static AppNameCacheEntry appNameCache[ANCS_APP_CACHE_MAX];
static uint8_t appNameCacheNext = 0;

// Control Point / attribute request state (main loop only).
static AncsReqKind attrReqKind = ANCS_REQ_NONE;
static bool attrWaitingResponse = false;
static uint32_t activeUid = 0;
static uint8_t activeEventId = 0;
static uint8_t activeFlags = 0;
static uint8_t activeCategory = 0;
static unsigned long activeReqStartMs = 0;

static bool ancsTokenHeld = false;
static volatile bool ancsWriteDone = false;
static volatile bool ancsWriteOk = false;
static unsigned long ancsWriteStartMs = 0;

static bool waitingAppName = false;
static bool appAttrSendPending = false;
static AncsNotificationAttributes pendingNotifAttrs{};

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static void copyField(char* dst, size_t dstSize, const uint8_t* src, size_t len) {
  if (!dst || dstSize == 0) return;
  size_t n = len;
  if (n >= dstSize) n = dstSize - 1;
  if (n && src) memcpy(dst, src, n);
  dst[n] = '\0';
}

static void clearDataSourceBuffer() {
  portENTER_CRITICAL(&ancsMux);
  dsBufferLen = 0;
  dsBufferPending = false;
  dsBufferFinalChunk = false;
  dsBufferLastRxMs = 0;
  portEXIT_CRITICAL(&ancsMux);
}

static const char* findCachedAppName(const char* appId) {
  if (!appId || !appId[0]) return nullptr;
  for (uint8_t i = 0; i < ANCS_APP_CACHE_MAX; i++) {
    if (appNameCache[i].valid && strcasecmp(appNameCache[i].appId, appId) == 0) {
      return appNameCache[i].displayName;
    }
  }
  return nullptr;
}

static void storeCachedAppName(const char* appId, const char* displayName) {
  if (!appId || !appId[0] || !displayName || !displayName[0]) return;
  for (uint8_t i = 0; i < ANCS_APP_CACHE_MAX; i++) {
    if (appNameCache[i].valid && strcasecmp(appNameCache[i].appId, appId) == 0) {
      strlcpy(appNameCache[i].displayName, displayName, sizeof(appNameCache[i].displayName));
      return;
    }
  }
  AppNameCacheEntry& slot = appNameCache[appNameCacheNext];
  appNameCacheNext = (appNameCacheNext + 1) % ANCS_APP_CACHE_MAX;
  strlcpy(slot.appId, appId, sizeof(slot.appId));
  strlcpy(slot.displayName, displayName, sizeof(slot.displayName));
  slot.valid = true;
}

static void resetAncsState(bool keepConfig) {
  if (ancsTokenHeld) {
    bleGattRelease();
    ancsTokenHeld = false;
  }
  ancsWriteDone = false;
  ancsWriteOk = false;
  ancsWriteStartMs = 0;
  attrReqKind = ANCS_REQ_NONE;
  attrWaitingResponse = false;
  activeUid = 0;
  activeEventId = 0;
  activeFlags = 0;
  activeCategory = 0;
  activeReqStartMs = 0;
  waitingAppName = false;
  appAttrSendPending = false;
  memset(&pendingNotifAttrs, 0, sizeof(pendingNotifAttrs));

  portENTER_CRITICAL(&ancsMux);
  incomingHead = incomingTail = incomingCount = 0;
  pendingHead = pendingTail = pendingCount = 0;
  dsBufferLen = 0;
  dsBufferPending = false;
  dsBufferFinalChunk = false;
  dsBufferLastRxMs = 0;
  portEXIT_CRITICAL(&ancsMux);

  if (!keepConfig) {
    ancsConnHandle = 0;
    ancsNotifHandle = 0;
    ancsControlPointHandle = 0;
    ancsDataHandle = 0;
    ancsReadyFlag = false;
  }
}

static int ancsControlPointWriteCallback(uint16_t connHandle, const struct ble_gatt_error* error,
                                         struct ble_gatt_attr* attr, void* arg) {
  (void)attr;
  (void)arg;
  if (connHandle != ancsConnHandle) return 0;
  ancsWriteOk = (error == nullptr || error->status == 0);
  ancsWriteDone = true;
  return 0;
}

// Standard ATT write; falls back to Prepare Write + Execute Write (long write)
// when the request exceeds the negotiated ATT payload (e.g. app attributes
// request with a long bundle identifier while MTU is still 23).
static int ancsWriteControlPoint(const uint8_t* data, uint16_t len) {
  uint16_t mtu = ble_att_mtu(ancsConnHandle);
  uint16_t maxPayload = (mtu > 3) ? (uint16_t)(mtu - 3) : 20;
  if (len > maxPayload) {
    struct os_mbuf* om = ble_hs_mbuf_from_flat(data, len);
    if (!om) return BLE_HS_ENOMEM;
    return ble_gattc_write_long(ancsConnHandle, ancsControlPointHandle, 0, om,
                                ancsControlPointWriteCallback, nullptr);
  }
  return ble_gattc_write_flat(ancsConnHandle, ancsControlPointHandle, data, len,
                              ancsControlPointWriteCallback, nullptr);
}

static void flushPendingNotificationWithFallback() {
  if (!waitingAppName) return;
  waitingAppName = false;
  appAttrSendPending = false;
  if (attrReqKind == ANCS_REQ_APP_ATTRS) {
    attrReqKind = ANCS_REQ_NONE;
    attrWaitingResponse = false;
    clearDataSourceBuffer();
  }
  Serial.printf("ble: ANCS app name unavailable for %s; using fallback\n",
                pendingNotifAttrs.appId[0] ? pendingNotifAttrs.appId : "(unknown)");
  notificationManagerHandleAttributes(pendingNotifAttrs);
}

static void handleControlPointWriteFailure() {
  AncsReqKind kind = attrReqKind;
  if (kind == ANCS_REQ_NOTIF_ATTRS) {
    Serial.println("ble: ANCS notification attribute request rejected; dropping");
    attrWaitingResponse = false;
    attrReqKind = ANCS_REQ_NONE;
    clearDataSourceBuffer();
  } else if (kind == ANCS_REQ_APP_ATTRS) {
    Serial.println("ble: ANCS app attribute request rejected; using fallback");
    attrWaitingResponse = false;
    attrReqKind = ANCS_REQ_NONE;
    clearDataSourceBuffer();
    flushPendingNotificationWithFallback();
  } else {
    attrWaitingResponse = false;
    attrReqKind = ANCS_REQ_NONE;
  }
}

// Returns 0 = busy (retry), 1 = sent, -1 = hard failure.
static int sendNotificationAttrsRequest(const AncsIncomingEvent& req) {
  if (!bleGattTryAcquire()) return 0;
  ancsTokenHeld = true;
  clearDataSourceBuffer();

  activeUid = req.uid;
  activeEventId = req.eventId;
  activeFlags = req.flags;
  activeCategory = req.category;
  activeReqStartMs = millis();
  attrReqKind = ANCS_REQ_NOTIF_ATTRS;
  attrWaitingResponse = true;

  uint8_t cmd[40];
  uint16_t idx = 0;
  cmd[idx++] = ANCS_CMD_GET_NOTIFICATION_ATTRIBUTES;
  cmd[idx++] = (uint8_t)(req.uid & 0xFF);
  cmd[idx++] = (uint8_t)((req.uid >> 8) & 0xFF);
  cmd[idx++] = (uint8_t)((req.uid >> 16) & 0xFF);
  cmd[idx++] = (uint8_t)((req.uid >> 24) & 0xFF);
  cmd[idx++] = 0;  // AppIdentifier
  cmd[idx++] = 1; cmd[idx++] = 100; cmd[idx++] = 0;   // Title (max 100)
  cmd[idx++] = 2; cmd[idx++] = 100; cmd[idx++] = 0;   // Subtitle (max 100)
  cmd[idx++] = 3; cmd[idx++] = 160; cmd[idx++] = 0;   // Message (max 160)
  cmd[idx++] = 4;  // MessageSize
  cmd[idx++] = 5;  // Date
  cmd[idx++] = 6;  // PositiveActionLabel
  cmd[idx++] = 7;  // NegativeActionLabel

  ancsWriteDone = false;
  ancsWriteOk = false;
  ancsWriteStartMs = millis();
  int rc = ancsWriteControlPoint(cmd, idx);
  if (rc != 0) {
    Serial.printf("ble: ANCS attribute request write failed rc=%d\n", rc);
    bleGattRelease();
    ancsTokenHeld = false;
    attrWaitingResponse = false;
    attrReqKind = ANCS_REQ_NONE;
    clearDataSourceBuffer();
    return -1;
  }
  return 1;
}

// Returns 0 = busy (retry), 1 = sent, -1 = hard failure.
static int sendAppAttributesRequest(const char* appId) {
  if (!bleGattTryAcquire()) return 0;
  ancsTokenHeld = true;
  clearDataSourceBuffer();

  uint8_t cmd[84];
  uint16_t idx = 0;
  cmd[idx++] = ANCS_CMD_GET_APP_ATTRIBUTES;
  size_t idLen = appId ? strlen(appId) : 0;
  if (idLen > 76) idLen = 76;
  if (idLen) memcpy(&cmd[idx], appId, idLen);
  idx += (uint16_t)idLen;
  cmd[idx++] = 0;  // AppIdentifier null terminator
  cmd[idx++] = 0;  // AttributeIDDisplayName

  attrReqKind = ANCS_REQ_APP_ATTRS;
  attrWaitingResponse = true;
  activeReqStartMs = millis();
  appAttrSendPending = false;

  ancsWriteDone = false;
  ancsWriteOk = false;
  ancsWriteStartMs = millis();
  int rc = ancsWriteControlPoint(cmd, idx);
  if (rc != 0) {
    Serial.printf("ble: ANCS app attribute request write failed rc=%d\n", rc);
    bleGattRelease();
    ancsTokenHeld = false;
    attrWaitingResponse = false;
    attrReqKind = ANCS_REQ_NONE;
    clearDataSourceBuffer();
    return -1;
  }
  return 1;
}

// ---------------------------------------------------------------------------
// Data Source response parsing
// ---------------------------------------------------------------------------

static bool parseNotificationAttributes(const uint8_t* data, uint16_t len,
                                        AncsNotificationAttributes& attrs) {
  if (!data || len < 5 || data[0] != ANCS_CMD_GET_NOTIFICATION_ATTRIBUTES) return false;
  attrs.uid = (uint32_t)data[1] | ((uint32_t)data[2] << 8) |
              ((uint32_t)data[3] << 16) | ((uint32_t)data[4] << 24);
  uint16_t offset = 5;
  while (offset + 3 <= len) {
    uint8_t attrId = data[offset];
    uint16_t attrLen = (uint16_t)data[offset + 1] | ((uint16_t)data[offset + 2] << 8);
    offset += 3;
    if ((uint32_t)offset + attrLen > len) {
      Serial.printf("ble: ANCS attribute %u truncated (needed %u, have %u)\n",
                    attrId, attrLen, (unsigned)(len - offset));
      attrLen = (uint16_t)(len - offset);
    }
    const uint8_t* val = data + offset;
    switch (attrId) {
      case 0: copyField(attrs.appId, sizeof(attrs.appId), val, attrLen); break;
      case 1: copyField(attrs.title, sizeof(attrs.title), val, attrLen); break;
      case 2: copyField(attrs.subtitle, sizeof(attrs.subtitle), val, attrLen); break;
      case 3: copyField(attrs.message, sizeof(attrs.message), val, attrLen); break;
      case 4: break;  // MessageSize (string) - not needed for display
      case 5: copyField(attrs.date, sizeof(attrs.date), val, attrLen); break;
      case 6: copyField(attrs.positiveAction, sizeof(attrs.positiveAction), val, attrLen); break;
      case 7: copyField(attrs.negativeAction, sizeof(attrs.negativeAction), val, attrLen); break;
      default: break;
    }
    offset = (uint16_t)(offset + attrLen);
  }
  return true;
}

static void handleNotificationAttrsResponse(const uint8_t* data, uint16_t len) {
  if (!attrWaitingResponse || attrReqKind != ANCS_REQ_NOTIF_ATTRS) {
    Serial.println("ble: ANCS notification attributes response ignored (no request)");
    return;
  }
  AncsNotificationAttributes attrs{};
  if (!parseNotificationAttributes(data, len, attrs) || attrs.uid != activeUid) {
    Serial.printf("ble: ANCS notification attributes malformed/uid mismatch (active=%lu)\n",
                  (unsigned long)activeUid);
    attrWaitingResponse = false;
    attrReqKind = ANCS_REQ_NONE;
    clearDataSourceBuffer();
    return;
  }
  attrs.eventId = activeEventId;
  attrs.eventFlags = activeFlags;
  attrs.categoryId = activeCategory;

  attrWaitingResponse = false;
  attrReqKind = ANCS_REQ_NONE;

  const char* cached = findCachedAppName(attrs.appId);
  if (cached) {
    strlcpy(attrs.appName, cached, sizeof(attrs.appName));
    notificationManagerHandleAttributes(attrs);
    return;
  }
  if (attrs.appId[0]) {
    pendingNotifAttrs = attrs;
    waitingAppName = true;
    appAttrSendPending = true;
    return;
  }
  notificationManagerHandleAttributes(attrs);
}

static void handleAppAttrsResponse(const uint8_t* data, uint16_t len) {
  if (!attrWaitingResponse || attrReqKind != ANCS_REQ_APP_ATTRS) {
    Serial.println("ble: ANCS app attributes response ignored (no request)");
    return;
  }
  if (len < 3) {
    Serial.println("ble: ANCS app attributes response malformed");
    attrWaitingResponse = false;
    attrReqKind = ANCS_REQ_NONE;
    clearDataSourceBuffer();
    flushPendingNotificationWithFallback();
    return;
  }

  size_t pos = 1;
  size_t idStart = 1;
  while (pos < len && data[pos] != 0) pos++;
  if (pos >= len) {
    Serial.println("ble: ANCS app attributes missing app id terminator");
    attrWaitingResponse = false;
    attrReqKind = ANCS_REQ_NONE;
    clearDataSourceBuffer();
    flushPendingNotificationWithFallback();
    return;
  }
  char appId[80] = {0};
  size_t idLen = pos - idStart;
  if (idLen >= sizeof(appId)) idLen = sizeof(appId) - 1;
  if (idLen) memcpy(appId, data + idStart, idLen);
  appId[idLen] = '\0';
  pos++;  // skip null terminator

  char displayName[64] = {0};
  while (pos + 3 <= len) {
    uint8_t attrId = data[pos];
    uint16_t attrLen = (uint16_t)data[pos + 1] | ((uint16_t)data[pos + 2] << 8);
    pos += 3;
    if ((uint32_t)pos + attrLen > len) attrLen = (uint16_t)(len - pos);
    if (attrId == 0) {
      copyField(displayName, sizeof(displayName), data + pos, attrLen);
    }
    pos += attrLen;
  }
  if (displayName[0]) storeCachedAppName(appId, displayName);

  attrWaitingResponse = false;
  attrReqKind = ANCS_REQ_NONE;

  if (waitingAppName) {
    bool matched = strcasecmp(pendingNotifAttrs.appId, appId) == 0;
    if (matched && displayName[0]) {
      copyField(pendingNotifAttrs.appName, sizeof(pendingNotifAttrs.appName),
                (const uint8_t*)displayName, strlen(displayName));
    } else if (!matched) {
      Serial.println("ble: ANCS app attributes id mismatch; using fallback");
    }
    waitingAppName = false;
    appAttrSendPending = false;
    notificationManagerHandleAttributes(pendingNotifAttrs);
  }
}

static void processDataSourceResponse(const uint8_t* data, uint16_t len) {
  if (!data || len == 0) return;
  if (data[0] == ANCS_CMD_GET_NOTIFICATION_ATTRIBUTES) {
    handleNotificationAttrsResponse(data, len);
  } else if (data[0] == ANCS_CMD_GET_APP_ATTRIBUTES) {
    handleAppAttrsResponse(data, len);
  } else {
    Serial.printf("ble: ANCS unknown data source command %u (len=%u)\n", data[0], len);
  }
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

void ancsClientInit() {
  ancsConnHandle = 0;
  ancsNotifHandle = 0;
  ancsControlPointHandle = 0;
  ancsDataHandle = 0;
  ancsReadyFlag = false;
  ancsMtu = 23;
  memset(appNameCache, 0, sizeof(appNameCache));
  appNameCacheNext = 0;
  resetAncsState(false);
}

void ancsClientConfigure(uint16_t connHandle, uint16_t notificationSourceHandle,
                         uint16_t controlPointHandle, uint16_t dataSourceHandle) {
  ancsConnHandle = connHandle;
  ancsNotifHandle = notificationSourceHandle;
  ancsControlPointHandle = controlPointHandle;
  ancsDataHandle = dataSourceHandle;
  ancsReadyFlag = false;
}

void ancsClientOnSubscribed() {
  resetAncsState(true);
  ancsReadyFlag = true;
  notificationManagerResetSession();
  Serial.printf("ble: ANCS subscribed (notif=0x%04x cp=0x%04x data=0x%04x)\n",
                ancsNotifHandle, ancsControlPointHandle, ancsDataHandle);
}

void ancsClientOnDisconnected() {
  resetAncsState(false);
  notificationManagerResetSession();
}

void ancsClientSetMtu(uint16_t mtu) {
  if (mtu >= 23) ancsMtu = mtu;
}

bool ancsClientIsReady() {
  return ancsReadyFlag;
}

void ancsClientOnNotificationSource(const uint8_t* data, uint16_t len) {
  if (!data || len < 8) return;
  AncsIncomingEvent evt{};
  evt.eventId = data[0];
  evt.flags = data[1];
  evt.category = data[2];
  // data[3] = CategoryCount
  evt.uid = (uint32_t)data[4] | ((uint32_t)data[5] << 8) |
            ((uint32_t)data[6] << 16) | ((uint32_t)data[7] << 24);

  portENTER_CRITICAL(&ancsMux);
  if (incomingCount >= ANCS_INCOMING_MAX) {
    incomingHead = (incomingHead + 1) % ANCS_INCOMING_MAX;
    incomingCount--;
  }
  incomingEvents[incomingTail] = evt;
  incomingTail = (incomingTail + 1) % ANCS_INCOMING_MAX;
  incomingCount++;
  portEXIT_CRITICAL(&ancsMux);
}

void ancsClientOnDataSource(const uint8_t* data, uint16_t len) {
  if (!data || len == 0) return;
  uint16_t mtu = ancsMtu;
  uint16_t payloadLimit = (mtu > 3) ? (uint16_t)(mtu - 3) : 20;
  // Same completion heuristic as Espressif's NimBLE ANCS example: a
  // notification shorter than the negotiated ATT payload is the final chunk.
  bool finalChunk = (len < payloadLimit);
  bool overflow = false;

  portENTER_CRITICAL(&ancsMux);
  if ((uint32_t)dsBufferLen + len > sizeof(dsBuffer)) {
    overflow = true;
    dsBufferLen = 0;
    dsBufferPending = false;
    dsBufferFinalChunk = false;
  } else {
    memcpy(dsBuffer + dsBufferLen, data, len);
    dsBufferLen = (uint16_t)(dsBufferLen + len);
    dsBufferLastRxMs = millis();
    dsBufferPending = true;
    dsBufferFinalChunk = finalChunk;
  }
  portEXIT_CRITICAL(&ancsMux);
  if (overflow) Serial.println("ble: ANCS data source overflow; dropped");
}

void ancsClientLoop() {
  if (!ancsReadyFlag || !ancsConnHandle || !ancsControlPointHandle) return;
  unsigned long now = millis();

  // 1. Drain new notification-source events from the BLE callback queue.
  for (;;) {
    AncsIncomingEvent evt{};
    bool have = false;
    portENTER_CRITICAL(&ancsMux);
    if (incomingCount > 0) {
      evt = incomingEvents[incomingHead];
      incomingHead = (incomingHead + 1) % ANCS_INCOMING_MAX;
      incomingCount--;
      have = true;
    }
    portEXIT_CRITICAL(&ancsMux);
    if (!have) break;

    if (evt.eventId == ANCS_EVENT_REMOVED) {
      notificationManagerHandleRemoved(evt.uid);
      continue;
    }
    if (evt.eventId != ANCS_EVENT_ADDED && evt.eventId != ANCS_EVENT_MODIFIED) continue;
    if (evt.flags & ANCS_EVENT_FLAG_PREEXISTING) continue;  // no history replay / extra traffic

    bool duplicate = false;
    for (uint8_t i = 0; i < pendingCount; i++) {
      AncsIncomingEvent& p = pendingRequests[(pendingHead + i) % BLE_ANCS_PENDING_MAX];
      if (p.uid == evt.uid && p.eventId == evt.eventId) {
        duplicate = true;
        break;
      }
    }
    if (!duplicate && attrWaitingResponse && attrReqKind == ANCS_REQ_NOTIF_ATTRS &&
        activeUid == evt.uid && activeEventId == evt.eventId) {
      duplicate = true;
    }
    if (!duplicate && waitingAppName && pendingNotifAttrs.uid == evt.uid &&
        pendingNotifAttrs.eventId == evt.eventId) {
      duplicate = true;
    }
    if (duplicate) continue;

    if (pendingCount >= BLE_ANCS_PENDING_MAX) {
      pendingHead = (pendingHead + 1) % BLE_ANCS_PENDING_MAX;
      pendingCount--;
    }
    pendingRequests[pendingTail] = evt;
    pendingTail = (pendingTail + 1) % BLE_ANCS_PENDING_MAX;
    pendingCount++;
  }

  // 2. Control Point write callback / timeout.
  if (ancsTokenHeld) {
    if (ancsWriteDone) {
      ancsWriteDone = false;
      bool ok = ancsWriteOk;
      bleGattRelease();
      ancsTokenHeld = false;
      if (!ok) handleControlPointWriteFailure();
    } else if (now - ancsWriteStartMs > ANCS_WRITE_TIMEOUT_MS) {
      Serial.println("ble: ANCS control point write timeout");
      ancsWriteDone = false;
      bleGattRelease();
      ancsTokenHeld = false;
      handleControlPointWriteFailure();
    }
  }

  // 3. Finalize an assembled Data Source response.
  uint16_t responseLen = 0;
  portENTER_CRITICAL(&ancsMux);
  if (dsBufferPending) {
    // Read millis() inside the critical section: a fragment received just
    // before this check may be newer than the loop-start timestamp.
    unsigned long dsNow = millis();
    bool idle = (dsNow >= dsBufferLastRxMs) && (dsNow - dsBufferLastRxMs >= ANCS_DS_IDLE_MS);
    bool ready = dsBufferFinalChunk || idle;
    if (ready) {
      responseLen = dsBufferLen;
      if (responseLen > sizeof(dsProcessBuffer)) responseLen = sizeof(dsProcessBuffer);
      if (responseLen > 0) memcpy(dsProcessBuffer, dsBuffer, responseLen);
      dsBufferLen = 0;
      dsBufferPending = false;
      dsBufferFinalChunk = false;
      dsBufferLastRxMs = 0;
    }
  }
  portEXIT_CRITICAL(&ancsMux);
  if (responseLen > 0) processDataSourceResponse(dsProcessBuffer, responseLen);

  // 4. Response timeouts (only once the write callback is done).
  if (attrWaitingResponse && !ancsTokenHeld) {
    if (attrReqKind == ANCS_REQ_NOTIF_ATTRS && !waitingAppName) {
      if (millis() - activeReqStartMs > ANCS_ATTR_TIMEOUT_MS) {
        Serial.println("ble: ANCS notification attributes timeout");
        attrWaitingResponse = false;
        attrReqKind = ANCS_REQ_NONE;
        clearDataSourceBuffer();
      }
    } else if (attrReqKind == ANCS_REQ_APP_ATTRS && waitingAppName) {
      if (millis() - activeReqStartMs > ANCS_APP_TIMEOUT_MS) {
        Serial.println("ble: ANCS app attributes timeout; using fallback");
        attrWaitingResponse = false;
        attrReqKind = ANCS_REQ_NONE;
        clearDataSourceBuffer();
        flushPendingNotificationWithFallback();
      }
    }
  }

  // 5. Resolve app display name for a fetched notification (standard ANCS).
  if (waitingAppName && appAttrSendPending && !ancsTokenHeld) {
    int result = sendAppAttributesRequest(pendingNotifAttrs.appId);
    if (result < 0) {
      flushPendingNotificationWithFallback();
    }
  }

  // 6. Send the next pending notification attribute request.
  if (!attrWaitingResponse && !waitingAppName && !ancsTokenHeld && pendingCount > 0) {
    AncsIncomingEvent req = pendingRequests[pendingHead];
    int result = sendNotificationAttrsRequest(req);
    if (result == 1 || result < 0) {
      pendingHead = (pendingHead + 1) % BLE_ANCS_PENDING_MAX;
      pendingCount--;
    }
  }
}
