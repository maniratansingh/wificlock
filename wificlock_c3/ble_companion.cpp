#include "ble_companion.h"
#include "ble_companion_config.h"
#include "display_priority_manager.h"
#include "ams_client.h"
#include "ancs_client.h"
#include "notification_manager.h"
#include "ble_battery.h"

#include <Arduino.h>
#include <string.h>
#include <nvs_flash.h>

#include <nimble/nimble_port.h>
#include <nimble/nimble_port_freertos.h>
#include <host/ble_hs.h>
#include <host/ble_gap.h>
#include <host/ble_gatt.h>
#include <host/ble_store.h>
#include <host/ble_uuid.h>
#include <host/ble_att.h>
#include <host/util/util.h>
#include <os/os_mbuf.h>
#include <services/gap/ble_svc_gap.h>
#include <services/gatt/ble_svc_gatt.h>
#include <nimble/ble.h>

extern "C" void ble_store_config_init(void);

// ---------------------------------------------------------------------------
// Apple ANCS/AMS + standard GATT UUIDs (little-endian as required by NimBLE)
// ---------------------------------------------------------------------------

static const ble_uuid128_t ANCS_SERVICE_UUID = BLE_UUID128_INIT(
  0xD0, 0x00, 0x2D, 0x12, 0x1E, 0x4B, 0x0F, 0xA4,
  0x99, 0x4E, 0xCE, 0xB5, 0x31, 0xF4, 0x05, 0x79);
static const ble_uuid128_t ANCS_NOTIFICATION_SOURCE_UUID = BLE_UUID128_INIT(
  0xBD, 0x1D, 0xA2, 0x99, 0xE6, 0x25, 0x58, 0x8C,
  0xD9, 0x42, 0x01, 0x63, 0x0D, 0x12, 0xBF, 0x9F);
static const ble_uuid128_t ANCS_CONTROL_POINT_UUID = BLE_UUID128_INIT(
  0xD9, 0xD9, 0xAA, 0xFD, 0xBD, 0x9B, 0x21, 0x98,
  0xA8, 0x49, 0xE1, 0x45, 0xF3, 0xD8, 0xD1, 0x69);
static const ble_uuid128_t ANCS_DATA_SOURCE_UUID = BLE_UUID128_INIT(
  0xFB, 0x7B, 0x7C, 0xCE, 0x6A, 0xB3, 0x44, 0xBE,
  0xB5, 0x4B, 0xD6, 0x24, 0xE9, 0xC6, 0xEA, 0x22);

static const ble_uuid128_t AMS_SERVICE_UUID = BLE_UUID128_INIT(
  0xDC, 0xF8, 0x55, 0xAD, 0x02, 0xC5, 0xF4, 0x8E,
  0x3A, 0x43, 0x36, 0x0F, 0x2B, 0x50, 0xD3, 0x89);
static const ble_uuid128_t AMS_REMOTE_COMMAND_UUID = BLE_UUID128_INIT(
  0xC2, 0x51, 0xCA, 0xF7, 0x56, 0x0E, 0xDF, 0xB8,
  0x8A, 0x4A, 0xB1, 0x57, 0xD8, 0x81, 0x3C, 0x9B);
static const ble_uuid128_t AMS_ENTITY_UPDATE_UUID = BLE_UUID128_INIT(
  0x02, 0xC1, 0x96, 0xBA, 0x92, 0xBB, 0x0C, 0x9A,
  0x1F, 0x41, 0x8D, 0x80, 0xCE, 0xAB, 0x7C, 0x2F);
static const ble_uuid128_t AMS_ENTITY_ATTRIBUTE_UUID = BLE_UUID128_INIT(
  0xD7, 0xD5, 0xBB, 0x70, 0xA8, 0xA3, 0xAB, 0xA6,
  0xD8, 0x46, 0xAB, 0x23, 0x8C, 0xF3, 0xB2, 0xC6);

static const ble_uuid16_t GATT_SERVICE_CHANGED_SERVICE_UUID = BLE_UUID16_INIT(0x1801);
static const ble_uuid16_t GATT_SERVICE_CHANGED_CHAR_UUID = BLE_UUID16_INIT(0x2A05);
static const ble_uuid16_t BATTERY_SERVICE_UUID = BLE_UUID16_INIT(0x180F);
static const ble_uuid16_t BATTERY_LEVEL_CHAR_UUID = BLE_UUID16_INIT(0x2A19);
static const ble_uuid16_t CCCD_UUID = BLE_UUID16_INIT(0x2902);

// ---------------------------------------------------------------------------
// Timing constants
// ---------------------------------------------------------------------------

static constexpr unsigned long BLE_SECURITY_TIMEOUT_MS = 60000UL;
static constexpr unsigned long BLE_GATT_OP_TIMEOUT_MS = 4000UL;
static constexpr unsigned long BLE_CCCD_WRITE_TIMEOUT_MS = 2000UL;
static constexpr unsigned long BLE_BATTERY_READ_INTERVAL_MS = 60000UL;

// ---------------------------------------------------------------------------
// Shared state
// ---------------------------------------------------------------------------

static uint8_t ownAddrType = BLE_OWN_ADDR_PUBLIC;
static volatile uint16_t connHandle = BLE_HS_CONN_HANDLE_NONE;
static volatile bool bleConnected = false;
static volatile bool bleEncrypted = false;
static volatile bool bleInitializedFlag = false;
static volatile unsigned long connectStartedMs = 0;
static volatile bool disconnectCleanupPending = false;
static volatile bool connectCleanupPending = false;
static volatile uint16_t lastDisconnectReason = 0;
static volatile bool serviceDiscoveryRequested = false;
static volatile bool serviceChangedPending = false;
static volatile unsigned long serviceChangedAtMs = 0;
static volatile bool securityTerminatePending = false;
static volatile bool advPending = false;
static volatile unsigned long advPendingAtMs = 0;
static volatile int batteryNotifyPercent = -1;

// Scratch buffer for GATT notifications; only the NimBLE host task calls
// gapEventHandler, so a single static buffer avoids using host-task stack.
static uint8_t notifyRxBuf[512];

static bool gattTokenInUse = false;

bool bleGattTryAcquire() {
  if (gattTokenInUse) return false;
  // While rediscovery is pending, stop starting new ATT procedures so the
  // current one can finish and the token drains cleanly before reset.
  if (serviceDiscoveryRequested || serviceChangedPending) return false;
  gattTokenInUse = true;
  return true;
}

void bleGattRelease() {
  gattTokenInUse = false;
}

static bool timeReached(unsigned long now, unsigned long target) {
  return (long)(now - target) >= 0;
}

// ---------------------------------------------------------------------------
// Discovered GATT handles
// ---------------------------------------------------------------------------

static volatile uint16_t serviceChangedHandle = 0;
static volatile uint16_t ancsNotifHandle = 0;
static volatile uint16_t ancsControlHandle = 0;
static volatile uint16_t ancsDataHandle = 0;
static volatile uint16_t amsRemoteHandle = 0;
static volatile uint16_t amsEntityUpdateHandle = 0;
static volatile uint16_t amsEntityAttrHandle = 0;
static volatile uint16_t batteryLevelHandle = 0;
static volatile uint8_t batteryLevelProps = 0;

// ---------------------------------------------------------------------------
// Service discovery state machine
// ---------------------------------------------------------------------------

enum DiscService : uint8_t {
  DSVC_SERVICE_CHANGED = 0,
  DSVC_ANCS,
  DSVC_AMS,
  DSVC_BATTERY,
  DSVC_DONE,
};

enum DiscPhase : uint8_t {
  DPHASE_SERVICE = 0,
  DPHASE_CHARS,
};

static volatile DiscService discSvc = DSVC_DONE;
static DiscPhase discPhase = DPHASE_SERVICE;
static bool discSvcStarted = false;
static bool discChrStarted = false;
static bool discTokenHeld = false;
static unsigned long discOpStartMs = 0;
static uint16_t discSvcStart = 0;
static uint16_t discSvcEnd = 0;

static volatile bool svcDiscDone = false;
static volatile int16_t svcDiscStatus = -1;
static volatile bool svcFound = false;
static volatile uint16_t svcFoundStart = 0;
static volatile uint16_t svcFoundEnd = 0;
static volatile bool chrDiscDone = false;
static volatile int16_t chrDiscStatus = -1;

// ---------------------------------------------------------------------------
// CCCD subscription state machine
// ---------------------------------------------------------------------------

enum CccdTag : uint8_t {
  CCCD_TAG_SERVICE_CHANGED = 0,
  CCCD_TAG_ANCS_DATA,
  CCCD_TAG_ANCS_NOTIF,
  CCCD_TAG_AMS_REMOTE,
  CCCD_TAG_AMS_ENTITY,
  CCCD_TAG_BATTERY,
};

struct CccdJob {
  uint16_t charValHandle;
  uint16_t svcEndHandle;
  uint16_t cccdValue;
  uint8_t tag;
  uint32_t delayMs;
};

enum CccdPhase : uint8_t {
  CCCD_IDLE = 0,
  CCCD_DISC,
  CCCD_WRITE,
};

static CccdJob cccdJobs[8];
static uint8_t cccdHead = 0, cccdTail = 0, cccdCount = 0;
static CccdJob currentCccdJob{};
static CccdPhase cccdPhase = CCCD_IDLE;
static bool cccdTokenHeld = false;
static unsigned long cccdOpStartMs = 0;
static unsigned long cccdDelayUntilMs = 0;
static volatile bool cccdDscDone = false;
static volatile uint16_t cccdDscHandle = 0;
static volatile bool cccdWriteDoneFlag = false;
static volatile bool cccdWriteOkFlag = false;

static uint8_t ancsSubDone = 0;
static uint8_t ancsSubOk = 0;
static uint8_t amsSubDone = 0;
static uint8_t amsSubOk = 0;

// ---------------------------------------------------------------------------
// Battery Service read state
// ---------------------------------------------------------------------------

static bool batteryTokenHeld = false;
static bool batteryReadInFlight = false;
static unsigned long batteryLastReadMs = 0;
static unsigned long batteryReadStartMs = 0;
static volatile bool batteryReadDoneFlag = true;
static volatile bool batteryReadOkFlag = false;
static volatile uint8_t batteryReadValue = 0;

// ---------------------------------------------------------------------------
// Reset helpers (main loop only)
// ---------------------------------------------------------------------------

static void resetGattDiscoveryState() {
  if (cccdTokenHeld) {
    cccdTokenHeld = false;
    bleGattRelease();
  }
  if (batteryTokenHeld) {
    batteryTokenHeld = false;
    bleGattRelease();
  }
  serviceChangedHandle = 0;
  ancsNotifHandle = 0;
  ancsControlHandle = 0;
  ancsDataHandle = 0;
  amsRemoteHandle = 0;
  amsEntityUpdateHandle = 0;
  amsEntityAttrHandle = 0;
  batteryLevelHandle = 0;
  batteryLevelProps = 0;

  cccdHead = cccdTail = cccdCount = 0;
  cccdPhase = CCCD_IDLE;
  cccdDelayUntilMs = 0;
  cccdOpStartMs = 0;
  cccdDscDone = false;
  cccdDscHandle = 0;
  cccdWriteDoneFlag = false;
  cccdWriteOkFlag = false;
  ancsSubDone = ancsSubOk = 0;
  amsSubDone = amsSubOk = 0;

  batteryReadInFlight = false;
  batteryReadDoneFlag = true;
  batteryReadOkFlag = false;
  batteryReadValue = 0;
  batteryLastReadMs = 0;
  batteryReadStartMs = 0;
  batteryNotifyPercent = -1;
}

static void enqueueCccdJob(uint16_t charValHandle, uint16_t svcEndHandle,
                           uint16_t cccdValue, uint8_t tag, uint32_t delayMs) {
  if (!charValHandle) return;
  if (cccdCount >= 8) {
    Serial.println("ble: CCCD queue full; dropping job");
    return;
  }
  CccdJob& job = cccdJobs[cccdTail];
  job.charValHandle = charValHandle;
  job.svcEndHandle = svcEndHandle;
  job.cccdValue = cccdValue;
  job.tag = tag;
  job.delayMs = delayMs;
  cccdTail = (cccdTail + 1) % 8;
  cccdCount++;
}

// ---------------------------------------------------------------------------
// GATT discovery callbacks (NimBLE host task)
// ---------------------------------------------------------------------------

static int serviceDiscCallback(uint16_t conn, const struct ble_gatt_error* error,
                               const struct ble_gatt_svc* svc, void* arg) {
  (void)arg;
  if (conn != connHandle) return 0;
  if (error && error->status == 0 && svc) {
    svcFound = true;
    svcFoundStart = svc->start_handle;
    svcFoundEnd = svc->end_handle;
    return 0;
  }
  if (error && error->status == BLE_HS_EDONE) {
    svcDiscStatus = 0;
    svcDiscDone = true;
    return 0;
  }
  svcDiscStatus = error ? (int16_t)error->status : (int16_t)-1;
  svcDiscDone = true;
  return 0;
}

static int chrDiscCallback(uint16_t conn, const struct ble_gatt_error* error,
                           const struct ble_gatt_chr* chr, void* arg) {
  (void)arg;
  if (conn != connHandle) return 0;
  if (error && error->status == 0 && chr) {
    switch (discSvc) {
      case DSVC_SERVICE_CHANGED:
        if (ble_uuid_cmp(&chr->uuid.u, &GATT_SERVICE_CHANGED_CHAR_UUID.u) == 0) {
          serviceChangedHandle = chr->val_handle;
        }
        break;
      case DSVC_ANCS:
        if ((chr->properties & BLE_GATT_CHR_PROP_NOTIFY) &&
            ble_uuid_cmp(&chr->uuid.u, &ANCS_NOTIFICATION_SOURCE_UUID.u) == 0) {
          ancsNotifHandle = chr->val_handle;
        } else if ((chr->properties & BLE_GATT_CHR_PROP_NOTIFY) &&
                   ble_uuid_cmp(&chr->uuid.u, &ANCS_DATA_SOURCE_UUID.u) == 0) {
          ancsDataHandle = chr->val_handle;
        } else if ((chr->properties & BLE_GATT_CHR_PROP_WRITE) &&
                   ble_uuid_cmp(&chr->uuid.u, &ANCS_CONTROL_POINT_UUID.u) == 0) {
          ancsControlHandle = chr->val_handle;
        }
        break;
      case DSVC_AMS:
        if ((chr->properties & BLE_GATT_CHR_PROP_NOTIFY) &&
            ble_uuid_cmp(&chr->uuid.u, &AMS_REMOTE_COMMAND_UUID.u) == 0) {
          amsRemoteHandle = chr->val_handle;
        } else if ((chr->properties & BLE_GATT_CHR_PROP_NOTIFY) &&
                   ble_uuid_cmp(&chr->uuid.u, &AMS_ENTITY_UPDATE_UUID.u) == 0) {
          amsEntityUpdateHandle = chr->val_handle;
        } else if (ble_uuid_cmp(&chr->uuid.u, &AMS_ENTITY_ATTRIBUTE_UUID.u) == 0) {
          amsEntityAttrHandle = chr->val_handle;
        }
        break;
      case DSVC_BATTERY:
        if (ble_uuid_cmp(&chr->uuid.u, &BATTERY_LEVEL_CHAR_UUID.u) == 0) {
          batteryLevelHandle = chr->val_handle;
          batteryLevelProps = chr->properties;
        }
        break;
      default:
        break;
    }
    return 0;
  }
  if (error && error->status == BLE_HS_EDONE) {
    chrDiscStatus = 0;
    chrDiscDone = true;
    return 0;
  }
  chrDiscStatus = error ? (int16_t)error->status : (int16_t)-1;
  chrDiscDone = true;
  return 0;
}

static int cccdDscCallback(uint16_t conn, const struct ble_gatt_error* error,
                           uint16_t chrValHandle, const struct ble_gatt_dsc* dsc,
                           void* arg) {
  (void)chrValHandle;
  (void)arg;
  if (conn != connHandle) return 0;
  if (error && error->status == 0 && dsc) {
    if (cccdDscHandle == 0 && ble_uuid_cmp(&dsc->uuid.u, &CCCD_UUID.u) == 0) {
      cccdDscHandle = dsc->handle;
    }
    return 0;
  }
  if (error && error->status == BLE_HS_EDONE) {
    cccdDscDone = true;
    return 0;
  }
  if (error) cccdDscDone = true;
  return 0;
}

static int cccdWriteCallback(uint16_t conn, const struct ble_gatt_error* error,
                             struct ble_gatt_attr* attr, void* arg) {
  (void)attr;
  (void)arg;
  if (conn != connHandle) return 0;
  cccdWriteOkFlag = (error == nullptr || error->status == 0);
  cccdWriteDoneFlag = true;
  return 0;
}

static int batteryReadCallback(uint16_t conn, const struct ble_gatt_error* error,
                               struct ble_gatt_attr* attr, void* arg) {
  (void)arg;
  if (conn != connHandle) return 0;
  if (error && error->status != 0) {
    batteryReadOkFlag = false;
    batteryReadDoneFlag = true;
    return 0;
  }
  if (attr && attr->om && OS_MBUF_PKTLEN(attr->om) >= 1) {
    uint8_t value = 0;
    os_mbuf_copydata(attr->om, 0, 1, &value);
    batteryReadValue = value;
    batteryReadOkFlag = (value <= 100);
  } else {
    batteryReadOkFlag = false;
  }
  batteryReadDoneFlag = true;
  return 0;
}

// ---------------------------------------------------------------------------
// Discovery / CCCD / Battery loops (main loop)
// ---------------------------------------------------------------------------

static const ble_uuid_t* uuidForDiscService(DiscService s) {
  switch (s) {
    case DSVC_SERVICE_CHANGED: return &GATT_SERVICE_CHANGED_SERVICE_UUID.u;
    case DSVC_ANCS: return &ANCS_SERVICE_UUID.u;
    case DSVC_AMS: return &AMS_SERVICE_UUID.u;
    case DSVC_BATTERY: return &BATTERY_SERVICE_UUID.u;
    default: return nullptr;
  }
}

static void finalizeDiscStage() {
  switch (discSvc) {
    case DSVC_SERVICE_CHANGED:
      if (serviceChangedHandle) {
        enqueueCccdJob(serviceChangedHandle, discSvcEnd, 0x0002, CCCD_TAG_SERVICE_CHANGED, 0);
        Serial.println("ble: GATT Service Changed found");
      } else {
        Serial.println("ble: GATT Service Changed not found");
      }
      break;
    case DSVC_ANCS: {
      uint16_t n = ancsNotifHandle, c = ancsControlHandle, d = ancsDataHandle;
      if (n && c && d) {
        ancsClientConfigure((uint16_t)connHandle, n, c, d);
        // Apple ANCS requirement: Data Source must be enabled before Notification Source.
        enqueueCccdJob(d, discSvcEnd, 0x0001, CCCD_TAG_ANCS_DATA, 0);
        enqueueCccdJob(n, discSvcEnd, 0x0001, CCCD_TAG_ANCS_NOTIF, 0);
        Serial.printf("ble: ANCS found (notif=0x%04x cp=0x%04x data=0x%04x)\n", n, c, d);
      } else {
        Serial.println("ble: ANCS service not available");
        ancsClientOnDisconnected();
      }
      break;
    }
    case DSVC_AMS: {
      uint16_t r = amsRemoteHandle, u = amsEntityUpdateHandle, a = amsEntityAttrHandle;
      if (r && u && a) {
        amsClientConfigure((uint16_t)connHandle, r, u, a);
        enqueueCccdJob(r, discSvcEnd, 0x0001, CCCD_TAG_AMS_REMOTE, 0);
        // Matches Espressif's AMS example: wait 500 ms after Remote Command CCCD.
        enqueueCccdJob(u, discSvcEnd, 0x0001, CCCD_TAG_AMS_ENTITY, 500);
        Serial.printf("ble: AMS found (remote=0x%04x update=0x%04x attr=0x%04x)\n", r, u, a);
      } else {
        Serial.println("ble: AMS service not available");
        amsClientOnDisconnected();
      }
      break;
    }
    case DSVC_BATTERY: {
      uint16_t h = batteryLevelHandle;
      uint8_t props = batteryLevelProps;
      if (h) {
        Serial.printf("ble: Battery Service 0x180F found (level=0x%04x props=0x%02x)\n", h, props);
        if (props & BLE_GATT_CHR_PROP_NOTIFY) {
          enqueueCccdJob(h, discSvcEnd, 0x0001, CCCD_TAG_BATTERY, 0);
        }
      } else {
        Serial.println("ble: Battery Service 0x180F not exposed by phone (expected on most iPhones)");
      }
      break;
    }
    default:
      break;
  }
}

static void advanceDiscService() {
  if (discSvc == DSVC_SERVICE_CHANGED) discSvc = DSVC_ANCS;
  else if (discSvc == DSVC_ANCS) discSvc = DSVC_AMS;
  else if (discSvc == DSVC_AMS) discSvc = DSVC_BATTERY;
  else {
    discSvc = DSVC_DONE;
    discPhase = DPHASE_SERVICE;
    discSvcStarted = false;
    discChrStarted = false;
    discTokenHeld = false;
    discSvcStart = discSvcEnd = 0;
    svcDiscDone = false;
    chrDiscDone = false;
    Serial.println("ble: service discovery complete");
    return;
  }
  discPhase = DPHASE_SERVICE;
  discSvcStarted = false;
  discChrStarted = false;
  discTokenHeld = false;
  discSvcStart = discSvcEnd = 0;
  svcDiscDone = false;
  svcFound = false;
  svcDiscStatus = -1;
  chrDiscDone = false;
  chrDiscStatus = -1;
}

static void discoveryLoop() {
  if (!bleConnected || !bleEncrypted) return;
  unsigned long now = millis();

  if (serviceDiscoveryRequested && !gattTokenInUse) {
    // Wait for any in-flight ATT procedure (held by this or another module)
    // to complete before resetting the GATT client state. While the token is
    // still owned, fall through so this loop keeps polling its own operation.
    serviceDiscoveryRequested = false;
    if (discTokenHeld) {
      discTokenHeld = false;
      bleGattRelease();
    }
    ancsClientOnDisconnected();
    amsClientOnDisconnected();
    resetGattDiscoveryState();
    bleDisplayClearPriority(BLE_PRIO_MEDIA);
    bleDisplayClearPriority(BLE_PRIO_NOTIFICATION);
    bleDisplayClearPriority(BLE_PRIO_IMPORTANT);
    discSvc = DSVC_SERVICE_CHANGED;
    discPhase = DPHASE_SERVICE;
    discSvcStarted = discChrStarted = false;
    discTokenHeld = false;
    discSvcStart = discSvcEnd = 0;
    svcDiscDone = false;
    chrDiscDone = false;
    svcFound = false;
    svcDiscStatus = -1;
    chrDiscStatus = -1;
    Serial.println("ble: discovering GATT services on iPhone");
  }
  if (discSvc == DSVC_DONE) return;

  if (discPhase == DPHASE_SERVICE) {
    if (!discSvcStarted) {
      if (!bleGattTryAcquire()) return;
      discTokenHeld = true;
      discOpStartMs = now;
      discSvcStarted = true;
      svcFound = false;
      svcDiscDone = false;
      svcDiscStatus = -1;
      const ble_uuid_t* uuid = uuidForDiscService(discSvc);
      if (!uuid) {
        discSvcStarted = false;
        discTokenHeld = false;
        bleGattRelease();
        advanceDiscService();
        return;
      }
      int rc = ble_gattc_disc_svc_by_uuid((uint16_t)connHandle, uuid, serviceDiscCallback, nullptr);
      if (rc != 0) {
        Serial.printf("ble: service discovery start failed svc=%u rc=%d\n", (unsigned)discSvc, rc);
        discSvcStarted = false;
        discTokenHeld = false;
        bleGattRelease();
        advanceDiscService();
      }
      return;
    }
    if (svcDiscDone) {
      svcDiscDone = false;
      bool found = svcFound && svcDiscStatus == 0;
      uint16_t start = svcFoundStart;
      uint16_t end = svcFoundEnd;
      discSvcStarted = false;
      discTokenHeld = false;
      bleGattRelease();
      if (found && end >= start) {
        discSvcStart = start;
        discSvcEnd = end;
        discPhase = DPHASE_CHARS;
        discChrStarted = false;
        chrDiscDone = false;
        chrDiscStatus = -1;
      } else {
        Serial.printf("ble: service not found svc=%u status=0x%x\n",
                      (unsigned)discSvc, (unsigned)(uint16_t)svcDiscStatus);
        advanceDiscService();
      }
      return;
    }
    if (discSvcStarted && now - discOpStartMs > BLE_GATT_OP_TIMEOUT_MS) {
      Serial.printf("ble: service discovery timeout svc=%u\n", (unsigned)discSvc);
      discSvcStarted = false;
      discTokenHeld = false;
      bleGattRelease();
      advanceDiscService();
    }
    return;
  }

  // DPHASE_CHARS
  if (!discChrStarted) {
    if (!bleGattTryAcquire()) return;
    discTokenHeld = true;
    discOpStartMs = now;
    discChrStarted = true;
    chrDiscDone = false;
    chrDiscStatus = -1;
    int rc = ble_gattc_disc_all_chrs((uint16_t)connHandle, discSvcStart, discSvcEnd,
                                     chrDiscCallback, nullptr);
    if (rc != 0) {
      Serial.printf("ble: characteristic discovery start failed svc=%u rc=%d\n",
                    (unsigned)discSvc, rc);
      discChrStarted = false;
      discTokenHeld = false;
      bleGattRelease();
      advanceDiscService();
    }
    return;
  }
  if (chrDiscDone) {
    chrDiscDone = false;
    discChrStarted = false;
    discTokenHeld = false;
    bleGattRelease();
    finalizeDiscStage();
    advanceDiscService();
    return;
  }
  if (discChrStarted && now - discOpStartMs > BLE_GATT_OP_TIMEOUT_MS) {
    Serial.printf("ble: characteristic discovery timeout svc=%u\n", (unsigned)discSvc);
    discChrStarted = false;
    discTokenHeld = false;
    bleGattRelease();
    advanceDiscService();
  }
}

static void finishCccdJob(bool success) {
  Serial.printf("ble: CCCD tag=%u %s\n", currentCccdJob.tag, success ? "ok" : "unavailable");
  switch (currentCccdJob.tag) {
    case CCCD_TAG_SERVICE_CHANGED:
      break;
    case CCCD_TAG_ANCS_DATA:
      ancsSubDone |= 0x01;
      if (success) ancsSubOk |= 0x01;
      if (ancsSubDone == 0x03) {
        if (ancsSubOk == 0x03) ancsClientOnSubscribed();
        else {
          Serial.println("ble: ANCS subscription incomplete");
          ancsClientOnDisconnected();
        }
      }
      break;
    case CCCD_TAG_ANCS_NOTIF:
      ancsSubDone |= 0x02;
      if (success) ancsSubOk |= 0x02;
      if (ancsSubDone == 0x03) {
        if (ancsSubOk == 0x03) ancsClientOnSubscribed();
        else {
          Serial.println("ble: ANCS subscription incomplete");
          ancsClientOnDisconnected();
        }
      }
      break;
    case CCCD_TAG_AMS_REMOTE:
      amsSubDone |= 0x01;
      if (success) amsSubOk |= 0x01;
      if (amsSubDone == 0x03) {
        if (amsSubOk & 0x02) amsClientOnSubscribed();
        else Serial.println("ble: AMS Entity Update subscription failed");
      }
      break;
    case CCCD_TAG_AMS_ENTITY:
      amsSubDone |= 0x02;
      if (success) amsSubOk |= 0x02;
      if (amsSubDone == 0x03) {
        if (amsSubOk & 0x02) amsClientOnSubscribed();
        else Serial.println("ble: AMS Entity Update subscription failed");
      }
      break;
    case CCCD_TAG_BATTERY:
      if (success) Serial.println("ble: Battery Service notifications enabled");
      batteryLastReadMs = 0;  // trigger an immediate read if the characteristic is readable
      break;
    default:
      break;
  }
}

static void cccdLoop() {
  if (!bleConnected || !bleEncrypted) return;
  unsigned long now = millis();

  if (cccdPhase == CCCD_IDLE) {
    if (cccdCount == 0) return;
    CccdJob& head = cccdJobs[cccdHead];
    if (head.delayMs > 0) {
      if (cccdDelayUntilMs == 0) cccdDelayUntilMs = now + head.delayMs;
      if (!timeReached(now, cccdDelayUntilMs)) return;
      cccdDelayUntilMs = 0;
      head.delayMs = 0;
    }
    if (!bleGattTryAcquire()) return;
    cccdTokenHeld = true;
    currentCccdJob = head;
    cccdHead = (cccdHead + 1) % 8;
    cccdCount--;
    cccdPhase = CCCD_DISC;
    cccdDscDone = false;
    cccdDscHandle = 0;
    cccdOpStartMs = now;
    int rc = ble_gattc_disc_all_dscs((uint16_t)connHandle, currentCccdJob.charValHandle,
                                     currentCccdJob.svcEndHandle, cccdDscCallback, nullptr);
    if (rc != 0) {
      Serial.printf("ble: descriptor discovery start failed rc=%d\n", rc);
      cccdPhase = CCCD_IDLE;
      cccdTokenHeld = false;
      bleGattRelease();
      finishCccdJob(false);
    }
    return;
  }

  if (cccdPhase == CCCD_DISC) {
    if (cccdDscDone) {
      cccdDscDone = false;
      if (cccdDscHandle == 0) {
        Serial.printf("ble: CCCD descriptor not found tag=%u\n", currentCccdJob.tag);
        cccdPhase = CCCD_IDLE;
        cccdTokenHeld = false;
        bleGattRelease();
        finishCccdJob(false);
      } else {
        cccdWriteDoneFlag = false;
        cccdWriteOkFlag = false;
        cccdOpStartMs = millis();
        cccdPhase = CCCD_WRITE;
        uint16_t value = currentCccdJob.cccdValue;
        int rc = ble_gattc_write_flat((uint16_t)connHandle, cccdDscHandle, &value, 2,
                                      cccdWriteCallback, nullptr);
        if (rc != 0) {
          Serial.printf("ble: CCCD write start failed rc=%d\n", rc);
          cccdPhase = CCCD_IDLE;
          cccdTokenHeld = false;
          bleGattRelease();
          finishCccdJob(false);
        }
      }
    } else if (now - cccdOpStartMs > BLE_GATT_OP_TIMEOUT_MS) {
      Serial.printf("ble: CCCD descriptor discovery timeout tag=%u\n", currentCccdJob.tag);
      cccdPhase = CCCD_IDLE;
      cccdTokenHeld = false;
      bleGattRelease();
      finishCccdJob(false);
    }
    return;
  }

  if (cccdPhase == CCCD_WRITE) {
    if (cccdWriteDoneFlag) {
      cccdWriteDoneFlag = false;
      bool ok = cccdWriteOkFlag;
      cccdPhase = CCCD_IDLE;
      cccdTokenHeld = false;
      bleGattRelease();
      finishCccdJob(ok);
    } else if (now - cccdOpStartMs > BLE_CCCD_WRITE_TIMEOUT_MS) {
      Serial.printf("ble: CCCD write timeout tag=%u\n", currentCccdJob.tag);
      cccdPhase = CCCD_IDLE;
      cccdTokenHeld = false;
      bleGattRelease();
      finishCccdJob(false);
    }
  }
}

static void batteryPollLoop() {
  if (!bleConnected || !bleEncrypted) return;
  uint16_t handle = batteryLevelHandle;
  uint8_t props = batteryLevelProps;
  if (!handle || !(props & BLE_GATT_CHR_PROP_READ)) return;
  unsigned long now = millis();

  if (batteryReadInFlight) {
    if (batteryReadDoneFlag) {
      batteryReadDoneFlag = false;
      bool ok = batteryReadOkFlag;
      uint8_t val = batteryReadValue;
      batteryReadInFlight = false;
      batteryTokenHeld = false;
      bleGattRelease();
      if (ok) {
        bleBatteryOnBasLevel(val);
        Serial.printf("ble: Battery Service level %u%%\n", (unsigned)val);
      } else {
        Serial.println("ble: Battery Service read failed");
      }
    } else if (now - batteryReadStartMs > BLE_GATT_OP_TIMEOUT_MS) {
      Serial.println("ble: Battery Service read timeout");
      batteryReadDoneFlag = false;
      batteryReadInFlight = false;
      batteryTokenHeld = false;
      bleGattRelease();
    }
    return;
  }

  if (batteryLastReadMs != 0 && now - batteryLastReadMs < BLE_BATTERY_READ_INTERVAL_MS) return;
  if (!bleGattTryAcquire()) return;
  batteryTokenHeld = true;
  batteryReadInFlight = true;
  batteryReadDoneFlag = false;
  batteryReadOkFlag = false;
  batteryLastReadMs = now;
  batteryReadStartMs = now;
  int rc = ble_gattc_read((uint16_t)connHandle, handle, batteryReadCallback, nullptr);
  if (rc != 0) {
    Serial.printf("ble: Battery Service read request failed rc=%d\n", rc);
    batteryReadInFlight = false;
    batteryTokenHeld = false;
    bleGattRelease();
  }
}

// ---------------------------------------------------------------------------
// GAP events, advertising, host startup
// ---------------------------------------------------------------------------

static void performDisconnectCleanup() {
  if (discTokenHeld) {
    discTokenHeld = false;
    bleGattRelease();
  }
  ancsClientOnDisconnected();
  amsClientOnDisconnected();
  resetGattDiscoveryState();
  discSvc = DSVC_DONE;
  discPhase = DPHASE_SERVICE;
  discSvcStarted = false;
  discChrStarted = false;
  serviceDiscoveryRequested = false;
  serviceChangedPending = false;
  securityTerminatePending = false;
  svcDiscDone = false;
  chrDiscDone = false;
  svcFound = false;
  bleBatteryOnDisconnected();
  for (uint8_t p = BLE_PRIO_MEDIA; p <= BLE_PRIO_BATTERY; p++) {
    bleDisplayClearPriority(p);
  }
  Serial.printf("ble: disconnected reason=0x%x; advertising again shortly\n",
                (unsigned)lastDisconnectReason);
  advPending = true;
  advPendingAtMs = millis() + 600;
}

static int gapEventHandler(struct ble_gap_event* event, void* arg) {
  (void)arg;
  switch (event->type) {
    case BLE_GAP_EVENT_CONNECT: {
      if (event->connect.status == 0) {
        connHandle = event->connect.conn_handle;
        bleConnected = true;
        bleEncrypted = false;
        connectStartedMs = millis();
        advPending = false;
        serviceDiscoveryRequested = false;
        serviceChangedPending = false;
        securityTerminatePending = false;
        connectCleanupPending = true;
        disconnectCleanupPending = false;
        struct ble_gap_conn_desc desc;
        if (ble_gap_conn_find(event->connect.conn_handle, &desc) == 0 && desc.sec_state.encrypted) {
          bleEncrypted = true;
          serviceDiscoveryRequested = true;
        } else {
          int rc = ble_gap_security_initiate(event->connect.conn_handle);
          if (rc != 0) Serial.printf("ble: security initiate rc=%d\n", rc);
        }
      } else {
        Serial.printf("ble: connection failed status=0x%x\n", event->connect.status);
        bleConnected = false;
        connHandle = BLE_HS_CONN_HANDLE_NONE;
        advPending = true;
        advPendingAtMs = millis() + 300;
      }
      return 0;
    }
    case BLE_GAP_EVENT_DISCONNECT: {
      lastDisconnectReason = event->disconnect.reason;
      bleConnected = false;
      bleEncrypted = false;
      connHandle = BLE_HS_CONN_HANDLE_NONE;
      connectCleanupPending = false;
      disconnectCleanupPending = true;
      advPending = true;
      advPendingAtMs = millis() + 600;
      serviceChangedPending = false;
      securityTerminatePending = false;
      return 0;
    }
    case BLE_GAP_EVENT_ENC_CHANGE: {
      if (event->enc_change.conn_handle != connHandle) return 0;
      if (event->enc_change.status == 0) {
        if (!bleEncrypted) {
          bleEncrypted = true;
          serviceDiscoveryRequested = true;
          Serial.println("ble: encryption/pairing established");
        }
      } else {
        Serial.printf("ble: encryption failed status=0x%x\n", event->enc_change.status);
        securityTerminatePending = true;
      }
      return 0;
    }
    case BLE_GAP_EVENT_NOTIFY_RX: {
      if (!event->notify_rx.om) return 0;
      uint16_t len = OS_MBUF_PKTLEN(event->notify_rx.om);
      uint16_t attr = event->notify_rx.attr_handle;
      if (attr == serviceChangedHandle && serviceChangedHandle != 0) {
        Serial.printf("ble: GATT Service Changed indication (%u bytes) -> rediscover\n", len);
        serviceChangedPending = true;
        serviceChangedAtMs = millis() + 250;
        return 0;
      }
      if (attr == batteryLevelHandle && batteryLevelHandle != 0) {
        if (len >= 1) {
          uint8_t value = 0;
          os_mbuf_copydata(event->notify_rx.om, 0, 1, &value);
          if (value <= 100) batteryNotifyPercent = value;
        }
        return 0;
      }
      if (attr == ancsNotifHandle && ancsNotifHandle != 0) {
        if (len >= 8 && len <= 16) {
          os_mbuf_copydata(event->notify_rx.om, 0, len, notifyRxBuf);
          ancsClientOnNotificationSource(notifyRxBuf, len);
        }
        return 0;
      }
      if (attr == ancsDataHandle && ancsDataHandle != 0) {
        if (len > sizeof(notifyRxBuf)) len = sizeof(notifyRxBuf);
        if (len > 0) {
          os_mbuf_copydata(event->notify_rx.om, 0, len, notifyRxBuf);
          ancsClientOnDataSource(notifyRxBuf, len);
        }
        return 0;
      }
      if (attr == amsEntityUpdateHandle && amsEntityUpdateHandle != 0) {
        if (len > sizeof(notifyRxBuf)) len = sizeof(notifyRxBuf);
        if (len >= 3) {
          os_mbuf_copydata(event->notify_rx.om, 0, len, notifyRxBuf);
          amsClientOnEntityUpdate(notifyRxBuf, len);
        }
        return 0;
      }
      if (attr == amsRemoteHandle && amsRemoteHandle != 0) {
        if (len >= 1 && len <= 16) {
          os_mbuf_copydata(event->notify_rx.om, 0, len, notifyRxBuf);
          amsClientOnRemoteCommand(notifyRxBuf, len);
        }
        return 0;
      }
      return 0;
    }
    case BLE_GAP_EVENT_MTU: {
      ancsClientSetMtu(event->mtu.value);
      Serial.printf("ble: MTU updated to %u\n", (unsigned)event->mtu.value);
      return 0;
    }
    case BLE_GAP_EVENT_ADV_COMPLETE: {
      advPending = true;
      advPendingAtMs = millis() + 300;
      return 0;
    }
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
      struct ble_gap_conn_desc desc;
      if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0) {
        ble_store_util_delete_peer(&desc.peer_id_addr);
        Serial.println("ble: old bond replaced for repeat pairing");
      }
      return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    case BLE_GAP_EVENT_PASSKEY_ACTION: {
      Serial.printf("ble: passkey action ignored (no input/output) action=%d\n",
                    event->passkey.params.action);
      return 0;
    }
    case BLE_GAP_EVENT_CONN_UPDATE:
      return 0;
    default:
      return 0;
  }
}

static void startAdvertising() {
  if (bleConnected) return;
  if (ble_gap_adv_active()) return;

  struct ble_hs_adv_fields fields;
  memset(&fields, 0, sizeof(fields));
  fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
  fields.name = (const uint8_t*)BLE_DEVICE_NAME;
  fields.name_len = (uint8_t)strlen(BLE_DEVICE_NAME);
  fields.name_is_complete = 1;
  fields.appearance = 0x0340;  // Generic Display
  fields.appearance_is_present = 1;
  fields.tx_pwr_lvl_is_present = 1;
  fields.tx_pwr_lvl = BLE_HS_ADV_TX_PWR_LVL_AUTO;

  int rc = ble_gap_adv_set_fields(&fields);
  if (rc != 0) {
    // Fallback to flags + name if appearance/tx power make the packet too long.
    memset(&fields, 0, sizeof(fields));
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.name = (const uint8_t*)BLE_DEVICE_NAME;
    fields.name_len = (uint8_t)strlen(BLE_DEVICE_NAME);
    fields.name_is_complete = 1;
    rc = ble_gap_adv_set_fields(&fields);
  }
  if (rc != 0) {
    Serial.printf("ble: advertising fields failed rc=%d\n", rc);
    return;
  }

  struct ble_gap_adv_params params;
  memset(&params, 0, sizeof(params));
  params.conn_mode = BLE_GAP_CONN_MODE_UND;
  params.disc_mode = BLE_GAP_DISC_MODE_GEN;
  rc = ble_gap_adv_start(ownAddrType, nullptr, BLE_HS_FOREVER, &params,
                         gapEventHandler, nullptr);
  if (rc != 0) {
    Serial.printf("ble: advertise start failed rc=%d\n", rc);
  } else {
    Serial.printf("ble: advertising as \"%s\"\n", BLE_DEVICE_NAME);
  }
}

static void hostSyncCallback() {
  int rc = ble_hs_util_ensure_addr(0);
  if (rc != 0) {
    Serial.printf("ble: ensure address failed rc=%d\n", rc);
    return;
  }
  rc = ble_hs_id_infer_auto(0, &ownAddrType);
  if (rc != 0) {
    Serial.printf("ble: infer address failed rc=%d\n", rc);
    return;
  }
  ble_svc_gap_device_name_set(BLE_DEVICE_NAME);
  Serial.println("ble: host synced; starting advertising");
  advPending = true;
  advPendingAtMs = millis();
}

static void hostResetCallback(int reason) {
  Serial.printf("ble: host reset reason=%d\n", reason);
  if (bleConnected) disconnectCleanupPending = true;
  bleConnected = false;
  bleEncrypted = false;
  connHandle = BLE_HS_CONN_HANDLE_NONE;
  connectCleanupPending = false;
  advPending = true;
  advPendingAtMs = millis() + 500;
}

static void hostTask(void* param) {
  (void)param;
  nimble_port_run();
  nimble_port_freertos_deinit();
}

// ---------------------------------------------------------------------------
// Optional media control button (BOOT / GPIO9 on ESP32-C3 Mini)
// ---------------------------------------------------------------------------

#if BLE_BUTTON_PIN >= 0
static bool buttonRawLast = false;
static bool buttonStablePressed = false;
static unsigned long buttonRawChangedAt = 0;
static unsigned long buttonPressedAt = 0;
static bool buttonLongFired = false;
static uint8_t buttonClickCount = 0;
static unsigned long buttonLastReleaseAt = 0;

static void pollMediaButton() {
  unsigned long now = millis();
  bool rawPressed = (digitalRead(BLE_BUTTON_PIN) == LOW);

  if (rawPressed != buttonRawLast) {
    buttonRawLast = rawPressed;
    buttonRawChangedAt = now;
  }
  if (now - buttonRawChangedAt >= BLE_BUTTON_DEBOUNCE_MS) {
    if (rawPressed != buttonStablePressed) {
      buttonStablePressed = rawPressed;
      if (rawPressed) {
        buttonPressedAt = now;
        buttonLongFired = false;
      } else if (!buttonLongFired) {
        buttonLastReleaseAt = now;
        if (buttonClickCount < 2) buttonClickCount++;
      }
    }
  }

  if (buttonStablePressed && !buttonLongFired &&
      now - buttonPressedAt >= BLE_BUTTON_LONG_PRESS_MS) {
    buttonLongFired = true;
    buttonClickCount = 0;
    Serial.println("ble: button long press -> previous track");
    amsClientPreviousTrack();
  }

  if (!buttonStablePressed && buttonClickCount == 1 &&
      now - buttonLastReleaseAt >= BLE_BUTTON_DOUBLE_MS) {
    buttonClickCount = 0;
    Serial.println("ble: button click -> play/pause");
    amsClientPlayPause();
  } else if (!buttonStablePressed && buttonClickCount >= 2 &&
             now - buttonLastReleaseAt >= BLE_BUTTON_DEBOUNCE_MS) {
    buttonClickCount = 0;
    Serial.println("ble: button double click -> next track");
    amsClientNextTrack();
  }
}
#else
static void pollMediaButton() {}
#endif

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

bool bleCompanionInit() {
  bleDisplayInit();
  notificationManagerInit();
  bleBatteryInit();
  amsClientInit();
  ancsClientInit();

  esp_err_t ret = nvs_flash_init();
  if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    nvs_flash_erase();
    ret = nvs_flash_init();
  }
  if (ret != ESP_OK) {
    Serial.printf("ble: NVS init failed err=%d\n", (int)ret);
    return false;
  }

  ret = nimble_port_init();
  if (ret != ESP_OK) {
    Serial.printf("ble: nimble_port_init failed err=%d\n", (int)ret);
    return false;
  }

  ble_hs_cfg.reset_cb = hostResetCallback;
  ble_hs_cfg.sync_cb = hostSyncCallback;
  ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
  ble_hs_cfg.sm_bonding = 1;
  ble_hs_cfg.sm_mitm = 0;
  ble_hs_cfg.sm_sc = 1;
  ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
  ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
  ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

  ble_att_set_preferred_mtu(256);

  ble_svc_gap_init();
  ble_svc_gatt_init();
  ble_svc_gap_device_name_set(BLE_DEVICE_NAME);
  ble_store_config_init();

#if BLE_BUTTON_PIN >= 0
  pinMode(BLE_BUTTON_PIN, INPUT_PULLUP);
#endif

  nimble_port_freertos_init(hostTask);
  bleInitializedFlag = true;
  Serial.printf("ble: NimBLE companion starting as \"%s\"\n", BLE_DEVICE_NAME);
  return true;
}

bool bleCompanionIsConnected() {
  return bleConnected;
}

bool bleCompanionIsEncrypted() {
  return bleEncrypted;
}

void bleCompanionPrintStatus() {
  Serial.printf("BLE connected=%u encrypted=%u ancs=%u ams=%u battery=%d%% pending=%u heap=%lu\n",
                bleConnected ? 1 : 0, bleEncrypted ? 1 : 0,
                ancsClientIsReady() ? 1 : 0, amsClientIsReady() ? 1 : 0,
                bleBatteryPercent(), (unsigned)bleDisplayPendingCount(),
                (unsigned long)ESP.getFreeHeap());
}

void bleCompanionLoop() {
  if (!bleInitializedFlag) return;
  unsigned long now = millis();

  if (disconnectCleanupPending) {
    disconnectCleanupPending = false;
    performDisconnectCleanup();
  }
  if (connectCleanupPending) {
    connectCleanupPending = false;
    bleBatteryOnConnected();
    Serial.printf("ble: connected (conn=%u)\n", (unsigned)connHandle);
  }

  if (serviceChangedPending && bleConnected && bleEncrypted &&
      timeReached(now, serviceChangedAtMs)) {
    serviceChangedPending = false;
    Serial.println("ble: rediscovering after GATT Service Changed");
    bleDisplayClearPriority(BLE_PRIO_MEDIA);
    bleDisplayClearPriority(BLE_PRIO_NOTIFICATION);
    bleDisplayClearPriority(BLE_PRIO_IMPORTANT);
    serviceDiscoveryRequested = true;
  }

  if (serviceDiscoveryRequested && (!bleConnected || !bleEncrypted)) {
    serviceDiscoveryRequested = false;
  }

  if (securityTerminatePending && bleConnected && !bleEncrypted) {
    securityTerminatePending = false;
    Serial.println("ble: terminating after encryption failure");
    ble_gap_terminate((uint16_t)connHandle, BLE_ERR_AUTH_FAIL);
  }

  if (bleConnected && !bleEncrypted &&
      (long)(millis() - connectStartedMs) > (long)BLE_SECURITY_TIMEOUT_MS) {
    Serial.println("ble: security timeout; disconnecting");
    connectStartedMs = millis();
    ble_gap_terminate((uint16_t)connHandle, BLE_ERR_REM_USER_CONN_TERM);
  }

  if (advPending && !bleConnected && timeReached(now, advPendingAtMs)) {
    advPending = false;
    startAdvertising();
  }

  if (bleConnected && bleEncrypted) {
    discoveryLoop();
    if (discSvc == DSVC_DONE) cccdLoop();
    ancsClientLoop();
    amsClientLoop();
    batteryPollLoop();
  }

  if (bleConnected) {
    bleBatteryLoop();
    if (batteryNotifyPercent >= 0) {
      int value = batteryNotifyPercent;
      batteryNotifyPercent = -1;
      if (value <= 100) {
        bleBatteryOnBasLevel((uint8_t)value);
        Serial.printf("ble: Battery Service notification %d%%\n", value);
      }
    }
  }

  pollMediaButton();
}
