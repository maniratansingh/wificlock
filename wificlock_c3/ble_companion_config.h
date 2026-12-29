#pragma once
// ============================================================
// MRPS Family Clock — BLE companion configuration
// ============================================================
// Scope:
//   1) Pair / Connect — explicit iPhone pairing prompt.
//   2) Share Notifications (ANCS) — explicit iPhone notification allow.
//   3) Now Playing music information (AMS) — standard Apple media service,
//      no Allow prompt required; available while a media app is active.
// No media control buttons, battery, reply or action features are included.
//
// BLE runs on the ESP32-C3 built-in NimBLE stack
// (Arduino-ESP32 3.3.12 / IDF 5.5).

// Advertised BLE accessory name (shown in the phone's Bluetooth settings).
#define BLE_DEVICE_NAME "MRPS Family Clock"

// Overlay display durations (milliseconds).
constexpr uint32_t BLE_MEDIA_SHOW_MS = 8000UL;        // now-playing music info
constexpr uint32_t BLE_NOTIFICATION_SHOW_MS = 8000UL; // normal notification
constexpr uint32_t BLE_IMPORTANT_SHOW_MS = 12000UL;   // incoming call / important

// AMS sends several entity updates for one state change; debounce display.
constexpr uint32_t BLE_MEDIA_SETTLE_MS = 250UL;

// Limited to keep static RAM predictable on the single-core C3.
constexpr uint8_t BLE_DISPLAY_QUEUE_SIZE = 8;
constexpr uint8_t BLE_ANCS_PENDING_MAX = 8;
constexpr size_t BLE_TEXT_MAX_LEN = 120; // same as cloud message sanitizer
