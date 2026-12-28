#pragma once
// Copy to cloud_secrets.h (gitignored) and fill in locally.
// Do NOT commit the real file.

// Wi-Fi (2.4 GHz only on ESP32-C3)
#define WIFI_SSID "YOUR_WIFI_SSID"
#define WIFI_PASS "YOUR_WIFI_PASSWORD"

// Cloudflare Worker device sync endpoint + per-device Bearer token
#define CLOUD_SYNC_URL "https://YOUR-WORKER.workers.dev/api/device/sync"
#define CLOUD_DEVICE_TOKEN "your-device-token-here"
