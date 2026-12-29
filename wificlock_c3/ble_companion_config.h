#pragma once
// ============================================================
// MRPS Family Clock — BLE companion configuration
// ============================================================
// All timings/sizes are compile-time tunable. BLE runs on the
// ESP32-C3 built-in NimBLE stack (Arduino-ESP32 3.3.12 / IDF 5.5).

// Advertised BLE accessory name (shown in the phone's Bluetooth settings).
#define BLE_DEVICE_NAME "MRPS Family Clock"

// Display durations for temporary BLE interruptions (milliseconds).
constexpr uint32_t BLE_MEDIA_SHOW_MS = 8000UL;        // song / playback info
constexpr uint32_t BLE_NOTIFICATION_SHOW_MS = 8000UL; // normal notification
constexpr uint32_t BLE_IMPORTANT_SHOW_MS = 12000UL;   // incoming call / important
constexpr uint32_t BLE_BATTERY_SHOW_MS = 12000UL;     // low battery warning
constexpr uint32_t BLE_BATTERY_REMIND_MS = 600000UL;  // 10 min reminder while critical

// Battery thresholds (percentage from standard BLE Battery Service or a system notification).
constexpr int BLE_BATTERY_LOW_PCT = 20;
constexpr int BLE_BATTERY_CRITICAL_PCT = 10;
constexpr int BLE_BATTERY_CHARGE_NOW_PCT = 5;

// Notification-derived low-battery alerts are only a fallback when the phone
// does not expose the standard Battery Service. They expire so a stale alert
// cannot repeat forever after the phone is charged (the phone sends no
// "charging" update over ANCS). A fresh low-battery notification renews this.
constexpr uint32_t BLE_BATTERY_NOTIFICATION_VALID_MS = 1800000UL; // 30 min

// Media display debounce: AMS sends several entity updates for one state change.
constexpr uint32_t BLE_MEDIA_SETTLE_MS = 250UL;

// Optional media control button on the ESP32-C3 Mini BOOT button (GPIO9).
// Gestures: single click = play/pause, double click = next, long press = previous.
// Set BLE_BUTTON_PIN to -1 to disable (if your board has no usable BOOT button).
#define BLE_BUTTON_PIN 9
constexpr uint32_t BLE_BUTTON_DEBOUNCE_MS = 35UL;
constexpr uint32_t BLE_BUTTON_LONG_PRESS_MS = 700UL;
constexpr uint32_t BLE_BUTTON_DOUBLE_MS = 350UL;

// Limited to keep static RAM predictable on the single-core C3.
constexpr uint8_t BLE_DISPLAY_QUEUE_SIZE = 8;
constexpr uint8_t BLE_ANCS_PENDING_MAX = 8;
constexpr size_t BLE_TEXT_MAX_LEN = 120; // same as cloud message sanitizer
