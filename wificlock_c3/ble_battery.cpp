#include "ble_battery.h"
#include "ble_companion_config.h"
#include "display_priority_manager.h"

enum BatteryAlertState : uint8_t {
  BATTERY_ALERT_NONE = 0,
  BATTERY_ALERT_LOW,
  BATTERY_ALERT_CRITICAL,
  BATTERY_ALERT_CHARGE_NOW,
  BATTERY_ALERT_NOTIFICATION_GENERIC,
};

static bool batteryConnected = false;
static bool batteryFromBas = false;   // true = real standard Battery Service value
static bool batteryPercentKnown = false;
static int batteryPercentValue = -1;
static bool batteryGenericLow = false;
static uint8_t batteryAlertState = BATTERY_ALERT_NONE;
static uint8_t batteryLastAnnouncedState = BATTERY_ALERT_NONE;
static unsigned long batteryLastAnnouncedMs = 0;
static unsigned long batteryNotifyValidUntilMs = 0;
static bool batteryForceAnnounce = false;

void bleBatteryInit() {
  batteryConnected = false;
  batteryFromBas = false;
  batteryPercentKnown = false;
  batteryPercentValue = -1;
  batteryGenericLow = false;
  batteryAlertState = BATTERY_ALERT_NONE;
  batteryLastAnnouncedState = BATTERY_ALERT_NONE;
  batteryLastAnnouncedMs = 0;
  batteryNotifyValidUntilMs = 0;
  batteryForceAnnounce = false;
}

void bleBatteryOnConnected() {
  batteryConnected = true;
}

void bleBatteryOnDisconnected() {
  batteryConnected = false;
  batteryFromBas = false;
  batteryPercentKnown = false;
  batteryPercentValue = -1;
  batteryGenericLow = false;
  batteryAlertState = BATTERY_ALERT_NONE;
  batteryLastAnnouncedState = BATTERY_ALERT_NONE;
  batteryLastAnnouncedMs = 0;
  batteryNotifyValidUntilMs = 0;
  batteryForceAnnounce = false;
  bleDisplayClearPriority(BLE_PRIO_BATTERY);
}

static uint8_t computeBatteryAlertState() {
  if (batteryPercentKnown) {
    if (batteryPercentValue <= BLE_BATTERY_CHARGE_NOW_PCT) return BATTERY_ALERT_CHARGE_NOW;
    if (batteryPercentValue <= BLE_BATTERY_CRITICAL_PCT) return BATTERY_ALERT_CRITICAL;
    if (batteryPercentValue <= BLE_BATTERY_LOW_PCT) return BATTERY_ALERT_LOW;
    return BATTERY_ALERT_NONE;
  }
  if (batteryGenericLow) return BATTERY_ALERT_NOTIFICATION_GENERIC;
  return BATTERY_ALERT_NONE;
}

static void refreshBatteryAlertState() {
  batteryAlertState = computeBatteryAlertState();
  if (batteryAlertState == BATTERY_ALERT_NONE) {
    batteryLastAnnouncedState = BATTERY_ALERT_NONE;
    batteryLastAnnouncedMs = 0;
    batteryForceAnnounce = false;
    batteryNotifyValidUntilMs = 0;
    bleDisplayClearPriority(BLE_PRIO_BATTERY);
  }
}

void bleBatteryOnBasLevel(uint8_t percent) {
  if (percent > 100) return;
  batteryFromBas = true;
  batteryPercentKnown = true;
  batteryPercentValue = (int)percent;
  batteryGenericLow = false;
  batteryNotifyValidUntilMs = 0;
  refreshBatteryAlertState();
}

void bleBatteryOnAncsLowBattery(int percent) {
  // Only called by notification_manager for strict system low-battery alerts.
  // If the real Battery Service is already present it stays authoritative.
  if (batteryFromBas) {
    if (batteryAlertState != BATTERY_ALERT_NONE) batteryForceAnnounce = true;
    return;
  }
  if (percent >= 0) {
    if (percent > 100) return;
    batteryPercentKnown = true;
    batteryPercentValue = percent;
    batteryGenericLow = false;
  } else {
    batteryPercentKnown = false;
    batteryPercentValue = -1;
    batteryGenericLow = true;
  }
  batteryNotifyValidUntilMs = millis() + BLE_BATTERY_NOTIFICATION_VALID_MS;
  refreshBatteryAlertState();
  if (batteryAlertState != BATTERY_ALERT_NONE) batteryForceAnnounce = true;
}

bool bleBatteryHasPercent() {
  return batteryPercentKnown;
}

int bleBatteryPercent() {
  return batteryPercentKnown ? batteryPercentValue : -1;
}

static bool isCriticalAlert(uint8_t state) {
  return state == BATTERY_ALERT_CRITICAL || state == BATTERY_ALERT_CHARGE_NOW;
}

void bleBatteryLoop() {
  if (!batteryConnected) return;
  unsigned long now = millis();

  // Notification-derived alerts expire so stale warnings cannot repeat forever.
  if (!batteryFromBas && batteryAlertState != BATTERY_ALERT_NONE &&
      batteryNotifyValidUntilMs != 0 && (long)(now - batteryNotifyValidUntilMs) >= 0) {
    Serial.println("ble: notification-based battery alert expired; clearing");
    batteryPercentKnown = false;
    batteryPercentValue = -1;
    batteryGenericLow = false;
    batteryNotifyValidUntilMs = 0;
    batteryAlertState = BATTERY_ALERT_NONE;
    batteryLastAnnouncedState = BATTERY_ALERT_NONE;
    batteryLastAnnouncedMs = 0;
    batteryForceAnnounce = false;
    bleDisplayClearPriority(BLE_PRIO_BATTERY);
    return;
  }

  if (batteryAlertState == BATTERY_ALERT_NONE) return;

  bool stateChanged = (batteryAlertState != batteryLastAnnouncedState);
  bool reminderDue = isCriticalAlert(batteryAlertState) &&
                     (now - batteryLastAnnouncedMs >= BLE_BATTERY_REMIND_MS);
  if (!batteryForceAnnounce && !stateChanged && !reminderDue) return;

  String text;
  switch (batteryAlertState) {
    case BATTERY_ALERT_CHARGE_NOW:
      text = "CHARGE NOW " + String(batteryPercentValue) + "% - CHARGE PHONE";
      break;
    case BATTERY_ALERT_CRITICAL:
      text = "CRITICAL BATTERY " + String(batteryPercentValue) + "% - CHARGE PHONE";
      break;
    case BATTERY_ALERT_LOW:
      text = "LOW BATTERY " + String(batteryPercentValue) + "% - CHARGE PHONE";
      break;
    default:
      // Notification-based detection only: no percentage was available.
      text = "LOW BATTERY - CHARGE PHONE";
      break;
  }

  batteryForceAnnounce = false;
  bool enqueued = bleDisplayEnqueue(BLE_PRIO_BATTERY, text, BLE_BATTERY_SHOW_MS, true);
  batteryLastAnnouncedState = batteryAlertState;
  batteryLastAnnouncedMs = now;
  if (enqueued) {
    Serial.printf("ble: battery warning (percent=%d) -> %s\n", bleBatteryPercent(), text.c_str());
  }
}
