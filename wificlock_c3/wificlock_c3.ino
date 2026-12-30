// ============================================================
// ESP32-C3 Family Clock — MAX7219 + Cloudflare sync
// Based on the original ESP8266 wificlock by maniratansingh
// ============================================================
#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <Update.h>
#include <Preferences.h>
#include <esp_ota_ops.h>
#include <mbedtls/sha256.h>
#include <time.h>
#include <SPI.h>
#include <MD_MAX72xx.h>
#include <ctype.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>

#if !defined(ARDUINO_ARCH_ESP32)
#error "wificlock_c3 requires the ESP32 Arduino core (esp32:esp32)."
#endif

// Local-only file with Wi-Fi credentials + CLOUD_SYNC_URL + CLOUD_DEVICE_TOKEN.
// See cloud_secrets.example.h and copy it to cloud_secrets.h.
#if __has_include("cloud_secrets.h")
#include "cloud_secrets.h"
#else
#error "Create wificlock_c3/cloud_secrets.h (copy cloud_secrets.example.h) with Wi-Fi credentials, Worker URL and device token."
#endif

#include "ble_companion.h"
#include "display_priority_manager.h"
#include "ams_client.h"

// ============================================================
// USER SETTINGS
// ============================================================
// WIFI_SSID, WIFI_PASS, CLOUD_SYNC_URL and CLOUD_DEVICE_TOKEN come from the
// gitignored cloud_secrets.h (see cloud_secrets.example.h).
const char* DEVICE_HOSTNAME = "wificlock-c3";

// This board sits right next to the AP and rejected the default 19.5 dBm TX
// power with AUTH_EXPIRE (reason 2). 5 dBm connects reliably here.
constexpr wifi_power_t WIFI_TX_POWER = WIFI_POWER_5dBm;

#define HARDWARE_TYPE MD_MAX72XX::FC16_HW
#define MAX_DEVICES   4

// GPIO6 -> DIN, GPIO4 -> CLK, GPIO5 -> CS
#define DATA_PIN 6
#define CLK_PIN  4
#define CS_PIN   5

#ifndef USE_HARDWARE_SPI
#define USE_HARDWARE_SPI 1
#endif

constexpr uint8_t DEFAULT_BRIGHTNESS_DAY   = 3;
constexpr uint8_t DEFAULT_BRIGHTNESS_NIGHT = 1;

constexpr long TZ_OFFSET_SECONDS = 19800; // IST UTC+5:30

constexpr bool FLIP_X = false;
constexpr bool FLIP_Y = true;

constexpr const char* FIRMWARE_VERSION = "2.5.15-cloud";

// Public root CA for the Cloudflare Worker HTTPS endpoint (Google Trust
// Services Root R4). Enables certificate verification for cloud sync and OTA
// instead of accepting any TLS certificate.
static const char CLOUD_ROOT_CA[] PROGMEM = R"CERT(
-----BEGIN CERTIFICATE-----
MIICCTCCAY6gAwIBAgINAgPlwGjvYxqccpBQUjAKBggqhkjOPQQDAzBHMQswCQYD
VQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2VzIExMQzEUMBIG
A1UEAxMLR1RTIFJvb3QgUjQwHhcNMTYwNjIyMDAwMDAwWhcNMzYwNjIyMDAwMDAw
WjBHMQswCQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2Vz
IExMQzEUMBIGA1UEAxMLR1RTIFJvb3QgUjQwdjAQBgcqhkjOPQIBBgUrgQQAIgNi
AATzdHOnaItgrkO4NcWBMHtLSZ37wWHO5t5GvWvVYRg1rkDdc/eJkTBa6zzuhXyi
QHY7qca4R9gq55KRanPpsXI5nymfopjTX15YhmUPoYRlBtHci8nHc8iMai/lxKvR
HYqjQjBAMA4GA1UdDwEB/wQEAwIBhjAPBgNVHRMBAf8EBTADAQH/MB0GA1UdDgQW
BBSATNbrdP9JNqPV2Py1PsVq8JQdjDAKBggqhkjOPQQDAwNpADBmAjEA6ED/g94D
9J+uHXqnLrmvT/aDHQ4thQEd0dlq7A/Cr8deVl5c1RxYIigL9zC2L7F8AjEA8GE8
p/SgguMh1YQdc4acLa/KNJvxn7kjNuK8YAOdgLOaVsjh4rsUecrNIdSUtUlD
-----END CERTIFICATE-----
)CERT";

// Weather
const char* WEATHER_URL =
  "https://api.open-meteo.com/v1/forecast?latitude=26.793695&longitude=82.732182&current=temperature_2m,apparent_temperature,relative_humidity_2m,wind_speed_10m,weather_code&timezone=Asia%2FKolkata";

// NTP
const char* NTP_SERVER_1 = "in.pool.ntp.org";
const char* NTP_SERVER_2 = "pool.ntp.org";
const char* NTP_SERVER_3 = "time.nist.gov";

// Timing
constexpr time_t   MIN_VALID_EPOCH          = 1700000000;
constexpr uint32_t DISPLAY_REFRESH_MS       = 40UL;
constexpr uint32_t CLOCK_REDRAW_MS          = 200UL;
constexpr uint32_t CLOCK_SECONDS_ANIM_MS    = 200UL;
constexpr uint32_t WIFI_RETRY_MS            = 15000UL;
constexpr uint32_t NTP_RETRY_MS             = 15000UL;
constexpr uint32_t NTP_REFRESH_MS           = 3600000UL;
constexpr uint32_t SERIAL_STATUS_PRINT_MS   = 30000UL;
constexpr uint32_t HTTPS_TIMEOUT_MS         = 6000UL;
constexpr uint32_t CLOUD_TIMEOUT_MS         = 7000UL;
constexpr uint32_t CLOUD_DEFAULT_POLL_MS    = 5000UL;
constexpr uint32_t CLOUD_MIN_POLL_MS        = 3000UL;
constexpr uint32_t CLOUD_MAX_POLL_MS        = 60000UL;

// State schedule (same cadence as the original sketch)
constexpr uint32_t BIRTHDAY_REPEAT_MS       = 60000UL;
constexpr uint32_t HOLIDAY_REPEAT_MS        = 30000UL;
constexpr uint32_t WEATHER_REPEAT_MS        = 2UL * 60UL * 1000UL;
constexpr uint32_t WEATHER_RETRY_MS         = 5UL * 60UL * 1000UL;
constexpr uint32_t WEATHER_REFRESH_MS       = 30UL * 60UL * 1000UL;
constexpr uint32_t SHORT_MESSAGE_HOLD_MS    = 2500UL;  // one display of a message that fits on screen
constexpr uint32_t BIRTHDAY_SHOW_MS         = 12000UL;
constexpr uint32_t HOLIDAY_SHOW_MS          = 10000UL;
constexpr uint32_t WEATHER_SHOW_MS          = 9000UL;
constexpr uint32_t STATUS_SHOW_MS           = 8000UL;
constexpr uint32_t MESSAGE_EXIT_BLANK_MS    = 160UL;  // short blank beat between a message and clock/next message
constexpr uint32_t MUSIC_IDLE_RETURN_MS     = 30000UL; // paused/stopped music returns to clock after 30 s

constexpr uint8_t MANUAL_QUEUE_SIZE  = 10;
constexpr uint8_t MAX_MESSAGE_REPEATS = 6;
constexpr uint8_t MAX_BIRTHDAYS      = 16;
constexpr uint8_t MAX_HOLIDAYS      = 80;
constexpr uint8_t MAX_PENDING_ACKS  = 8;
constexpr uint8_t MAX_SCHEDULES     = 16;

// ============================================================
// DISPLAY
// ============================================================
#if USE_HARDWARE_SPI
MD_MAX72XX mx(HARDWARE_TYPE, SPI, CS_PIN, MAX_DEVICES);
#else
MD_MAX72XX mx(HARDWARE_TYPE, DATA_PIN, CLK_PIN, CS_PIN, MAX_DEVICES);
#endif

// ============================================================
// DATA MODELS
// ============================================================
struct ClockNow {
  bool valid;
  int year;
  int month;
  int day;
  int hour;
  int minute;
  int second;
  int wday;
};

enum DisplayState : uint8_t {
  STATE_CLOCK = 0,
  STATE_MANUAL,
  STATE_BIRTHDAY,
  STATE_HOLIDAY,
  STATE_WEATHER,
  STATE_STATUS,
  STATE_BLE,
  STATE_MUSIC
};

struct WeatherData {
  bool valid;
  float tempC;
  float feelsLikeC;
  int humidityPct;
  float windKmh;
  int weatherCode;
  String summary;
  String advisory;
  unsigned long lastFetchMs;
  unsigned long lastAttemptMs;
};

struct ManualQueueItem {
  String text;
  uint8_t repeatCount; // number of complete display cycles (1..MAX_MESSAGE_REPEATS)
  String commandId;    // non-empty for cloud commands, so we can ACK them
  uint8_t priority;    // values > 0 ("Play next") jump ahead of normal queued messages
};

struct DynBirthday {
  char name[28];
  uint8_t day;
  uint8_t month;
};

struct DynHoliday {
  char title[48];
  uint16_t year;
  uint8_t month;
  uint8_t day;
  uint8_t category;   // 0 = other, 1 = public, 2 = bank, 3 = executive
};

struct PendingAck {
  char id[24];
  char status[12];
};

struct DynSchedule {
  char text[124];
  uint8_t hour;
  uint8_t minute;
  uint8_t repeatCount;
  uint8_t daysMask;       // bit 0 = Sunday ... bit 6 = Saturday
  uint16_t lastFiredYear;
  uint8_t lastFiredMonth;
  uint8_t lastFiredDay;
};

struct DefaultBirthday {
  const char* name;
  uint8_t day;
  uint8_t month;
};

// ============================================================
// RUNTIME STATE
// ============================================================
// Cloud-controlled settings
uint8_t brightnessDay   = DEFAULT_BRIGHTNESS_DAY;
uint8_t brightnessNight = DEFAULT_BRIGHTNESS_NIGHT;
bool clockFlipX = false;
bool clockFlipY = true;
bool textFlipX  = false;
bool textFlipY  = false;

// Cloud calendar (birthdays + holidays)
DynBirthday cloudBirthdays[MAX_BIRTHDAYS];
uint8_t cloudBirthdayCount = 0;
DynHoliday cloudHolidays[MAX_HOLIDAYS];
uint8_t cloudHolidayCount = 0;

// Daily scheduled messages (synced from cloud schedules)
DynSchedule cloudSchedules[MAX_SCHEDULES];
uint8_t cloudScheduleCount = 0;

const DefaultBirthday FALLBACK_BIRTHDAYS[] = {
  {"Papa",          24,  4},
  {"Mummy",         14,  5},
  {"Khushboo Didi", 25,  5},
  {"Swati",         14,  6},
  {"Manshu",        12, 11}
};

// Connectivity / timing
bool ntpConfigured = false;
unsigned long lastWifiAttempt = 0;
unsigned long lastNtpAttempt = 0;
unsigned long lastNtpKick = 0;
unsigned long lastStatusSerialPrint = 0;
unsigned long lastClockRedraw = 0;
unsigned long lastDisplayFrame = 0;

unsigned long lastBirthdayTrigger = 0;
unsigned long lastHolidayTrigger = 0;
unsigned long lastWeatherTrigger = 0;

DisplayState activeState = STATE_CLOCK;
unsigned long activeStateUntil = 0;
String activeMessage;
uint8_t activeBlePriority = 0;   // priority of the BLE message on screen (0 = none)

// Persistent Now Playing screen (music replaces the clock while active).
bool musicScreenActive = false;
String musicShownTitle = "";
uint8_t musicTitleCurrent[32];
uint8_t musicTitleOld[32];
bool musicTitleAnim = false;
unsigned long musicTitleAnimStartMs = 0;
int musicElapsedShownSec = -1;
String musicTimeShown = "";
String musicTimeOld = "";
bool musicTimeAnim = false;
unsigned long musicTimeAnimStartMs = 0;
unsigned long musicLastDrawMs = 0;

// One-page BLE notification screen with a vertical roll in/out.
uint8_t bleTextPage[32];
bool bleTextEntryAnim = false;
unsigned long bleTextEntryStartMs = 0;
bool bleTextExitStarted = false;
unsigned long bleTextExitStartMs = 0;
constexpr uint32_t BLE_TEXT_ANIM_MS = 5UL * DISPLAY_REFRESH_MS;

// Manual / cloud message queue
ManualQueueItem manualQueue[MANUAL_QUEUE_SIZE];
uint8_t manualQueueCount = 0;
String currentManualText = "";
String currentManualCmdId = "";
bool exitBlanking = false;             // timed state: pass finished; blank beat before clock/next message
unsigned long exitBlankStartMs = 0;

// Manual/cloud message repeat lifecycle (counts complete cycles instead of seconds)
uint8_t manualRepeatTotal = 1;
uint8_t manualRepeatsDone = 0;
bool manualGapActive = false;          // blank beat between repeats or before returning to clock
bool manualGapFinal = false;
unsigned long manualGapStartMs = 0;
unsigned long manualCycleStartMs = 0;

// Weather (fetched in a background task; only the main loop mutates `weather`)
WeatherData weather = { false, 0.0f, 0.0f, 0, 0.0f, -1, "", "", 0, 0 };
WeatherData weatherFetched = { false, 0.0f, 0.0f, 0, 0.0f, -1, "", "", 0, 0 };
volatile bool weatherFetchRunning = false;
volatile bool weatherFetchCompleted = false;
volatile bool weatherFetchSucceeded = false;
unsigned long weatherFetchAttemptMs = 0;

// Scroll engine (pre-rendered column buffer so each animation frame is a tiny blit)
constexpr int MAX_TEXT_COLUMNS = 800;  // 120 chars max -> at most 120*6-1 = 719 columns
String scrollText = "";
uint8_t scrollColumns[MAX_TEXT_COLUMNS];
int scrollColumnCount = 0;
int16_t scrollPixelOffset = 0;
bool scrollActive = false;
uint32_t scrollPassesCompleted = 0;    // incremented when a scrolling message wraps for the next pass

int lastClockSecond = -1;
bool secondsAnimActive = false;
unsigned long secondsAnimStartMs = 0;
uint8_t secondsAnimFromTens = 0;
uint8_t secondsAnimFromOnes = 0;
uint8_t secondsAnimToTens = 0;
uint8_t secondsAnimToOnes = 0;

constexpr int CLOCK_X0 = 2;
constexpr int CLOCK_Y0 = 1;
constexpr int CLOCK_WIDTH = 27;
constexpr int CLOCK_HEIGHT = 5;

// Cloud sync state (all owned by the main loop, except the network task queues)
QueueHandle_t cloudRequestQueue = nullptr;
QueueHandle_t cloudResponseQueue = nullptr;
bool cloudInFlight = false;
unsigned long lastCloudRequestMs = 0;
uint32_t cloudPollMs = CLOUD_DEFAULT_POLL_MS;
uint32_t cloudConfigVersion = 0;
uint32_t cloudCalendarVersion = 0;
uint64_t cloudScheduleVersion = 0;
uint32_t cloudOkCount = 0;
uint32_t cloudFailCount = 0;
unsigned long lastCloudLogMs = 0;

PendingAck pendingAcks[MAX_PENDING_ACKS];
uint8_t pendingAckCount = 0;
char inFlightAckIds[MAX_PENDING_ACKS][24];
uint8_t inFlightAckCount = 0;

// OTA state (written by otaTask, read by main loop / sync request)
bool otaInProgress = false;
char otaStatus[16] = "";
char otaTarget[24] = "";

// OTA boot verification / automatic rollback.
// The bootloader is built with CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE, but the
// Arduino core's weak verifyRollbackLater() default confirms new images too
// early (before setup()). We override it so a new image must prove itself here:
//   - WiFi must connect and the clock must stay alive for OTA_VERIFY_MIN_UPTIME_MS
//   - if that does not happen within OTA_VERIFY_TIMEOUT_MS, roll back explicitly
//   - if the image crashes/reboots before confirming, the bootloader rolls back
static constexpr uint32_t OTA_VERIFY_MIN_UPTIME_MS = 30000UL;
static constexpr uint32_t OTA_VERIFY_TIMEOUT_MS = 180000UL;
static const char* OTA_PREFS_NS = "ota";
static const char* OTA_PREFS_KEY = "attempt";

bool otaVerifyPending = false;
bool otaRollbackAttempted = false;
bool otaRollbackDetected = false;

struct OtaJob {
  char url[200];
  char sha256[68];
  char version[24];
};

// Called by the Arduino core during initArduino(). Returning true defers OTA
// image confirmation until otaVerifyIfNeeded() in the main loop.
extern "C" bool verifyRollbackLater() {
  return true;
}

static void otaClearAttemptMarker() {
  Preferences prefs;
  if (prefs.begin(OTA_PREFS_NS, false)) {
    prefs.remove(OTA_PREFS_KEY);
    prefs.end();
  }
}

static void otaWriteAttemptMarker(const char* version) {
  if (!version || !version[0]) return;
  Preferences prefs;
  if (!prefs.begin(OTA_PREFS_NS, false)) {
    Serial.println("ota: warning: could not open NVS for rollback marker");
    return;
  }
  prefs.putString(OTA_PREFS_KEY, version);
  prefs.end();
}

static void otaCheckBootState() {
  const esp_partition_t* running = esp_ota_get_running_partition();
  esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
  if (running && esp_ota_get_state_partition(running, &state) == ESP_OK) {
    if (state == ESP_OTA_IMG_PENDING_VERIFY) {
      otaVerifyPending = true;
      Serial.println("ota: new firmware pending verification (rollback armed)");
      return;
    }
  }

  Preferences prefs;
  if (prefs.begin(OTA_PREFS_NS, true)) {
    String target = prefs.getString(OTA_PREFS_KEY, "");
    prefs.end();
    if (target.length() > 0) {
      otaRollbackDetected = true;
      strlcpy(otaTarget, target.c_str(), sizeof(otaTarget));
      strlcpy(otaStatus, "failed", sizeof(otaStatus));
      Serial.printf("ota: rollback detected; previous firmware %s restored after failed update to %s\n",
                    FIRMWARE_VERSION, otaTarget);
    }
  }
}

static void otaVerifyIfNeeded() {
  if (!otaVerifyPending || otaRollbackAttempted) return;
  unsigned long up = millis();

  if (WiFi.status() == WL_CONNECTED && up >= OTA_VERIFY_MIN_UPTIME_MS) {
    esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    if (err == ESP_OK) {
      otaVerifyPending = false;
      otaClearAttemptMarker();
      Serial.println("ota: new firmware verified; rollback cancelled");
    } else {
      Serial.printf("ota: mark valid failed err=%d\n", (int)err);
    }
    return;
  }

  if (up >= OTA_VERIFY_TIMEOUT_MS) {
    otaRollbackAttempted = true;
    Serial.println("ota: new firmware verification timeout; rolling back to previous firmware");
    esp_err_t err = esp_ota_mark_app_invalid_rollback_and_reboot();
    Serial.printf("ota: rollback failed err=%d\n", (int)err);
  }
}

// ============================================================
// SMALL 3x5 DIGIT FONT FOR CLOCK
// ============================================================
const uint8_t DIGITS[10][5] = {
  {0b111, 0b101, 0b101, 0b101, 0b111},
  {0b010, 0b110, 0b010, 0b010, 0b111},
  {0b111, 0b001, 0b111, 0b100, 0b111},
  {0b111, 0b001, 0b111, 0b001, 0b111},
  {0b101, 0b101, 0b111, 0b001, 0b001},
  {0b111, 0b100, 0b111, 0b001, 0b111},
  {0b111, 0b100, 0b111, 0b101, 0b111},
  {0b111, 0b001, 0b001, 0b001, 0b001},
  {0b111, 0b101, 0b111, 0b101, 0b111},
  {0b111, 0b101, 0b111, 0b001, 0b111}
};


// ============================================================
// HELPERS
// ============================================================
bool timeReady() {
  return time(nullptr) > MIN_VALID_EPOCH;
}

ClockNow getISTNow() {
  ClockNow now {};
  now.valid = false;
  if (!timeReady()) return now;

  time_t utc = time(nullptr);
  time_t ist = utc + TZ_OFFSET_SECONDS;
  struct tm* t = gmtime(&ist);
  if (!t) return now;

  now.valid  = true;
  now.year   = t->tm_year + 1900;
  now.month  = t->tm_mon + 1;
  now.day    = t->tm_mday;
  now.hour   = t->tm_hour;
  now.minute = t->tm_min;
  now.second = t->tm_sec;
  now.wday   = t->tm_wday;
  return now;
}

// Strong ASCII cleanup so unicode or odd punctuation can never break the display.
String sanitizeText(String s) {
  String out;
  out.reserve(s.length());
  for (size_t i = 0; i < s.length(); i++) {
    uint8_t b = (uint8_t)s[i];
    if (b < 32 || b > 126) { out += ' '; continue; }
    char c = (char)b;
    c = toupper((unsigned char)c);
    bool ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == ' ' || c == '-' || c == '.' || c == ':' || c == '/' ||
              c == '(' || c == ')';
    out += ok ? c : ' ';
  }
  while (out.indexOf("  ") >= 0) out.replace("  ", " ");
  out.trim();
  if (out.length() > 180) out = out.substring(0, 180);
  if (!out.length()) out = "EMPTY";
  return out;
}

const char* stateName(DisplayState s) {
  switch (s) {
    case STATE_CLOCK:    return "CLOCK";
    case STATE_MANUAL:   return "MANUAL";
    case STATE_BIRTHDAY: return "BIRTHDAY";
    case STATE_HOLIDAY:  return "HOLIDAY";
    case STATE_WEATHER:  return "WEATHER";
    case STATE_STATUS:   return "STATUS";
    case STATE_BLE:      return "BLE";
    case STATE_MUSIC:    return "MUSIC";
    default:             return "UNKNOWN";
  }
}

bool isMorningWeatherWindow(const ClockNow& now) {
  if (!now.valid) return false;
  return (now.hour >= 6 && now.hour < 12);
}

bool isNight(const ClockNow& now) {
  if (!now.valid) return false;
  return (now.hour >= 20 || now.hour < 6);
}

void applyBrightnessByTime(const ClockNow& now) {
  static int appliedLevel = -1;
  uint8_t level = isNight(now) ? brightnessNight : brightnessDay;
  if ((int)level == appliedLevel) return;
  appliedLevel = level;
  mx.control(MD_MAX72XX::INTENSITY, level);
}

// ============================================================
// ACK QUEUE
// ============================================================
void queueAck(const char* id, const char* status) {
  if (!id || !id[0]) return;
  if (pendingAckCount >= MAX_PENDING_ACKS) {
    memmove(&pendingAcks[0], &pendingAcks[1], sizeof(PendingAck) * (MAX_PENDING_ACKS - 1));
    pendingAckCount = MAX_PENDING_ACKS - 1;
  }
  PendingAck& ack = pendingAcks[pendingAckCount++];
  strlcpy(ack.id, id, sizeof(ack.id));
  strlcpy(ack.status, status ? status : "displayed", sizeof(ack.status));
}

void removeAckedPending() {
  uint8_t writeIdx = 0;
  for (uint8_t i = 0; i < pendingAckCount; i++) {
    bool wasSent = false;
    for (uint8_t j = 0; j < inFlightAckCount; j++) {
      if (strcmp(pendingAcks[i].id, inFlightAckIds[j]) == 0) { wasSent = true; break; }
    }
    if (!wasSent) {
      if (writeIdx != i) pendingAcks[writeIdx] = pendingAcks[i];
      writeIdx++;
    }
  }
  pendingAckCount = writeIdx;
  inFlightAckCount = 0;
}

// ============================================================
// MANUAL / CLOUD QUEUE
// ============================================================
bool manualQueueIsFull() { return manualQueueCount >= MANUAL_QUEUE_SIZE; }
bool manualQueueIsEmpty() { return manualQueueCount == 0; }

// Ordered queue implemented as a small array so priority ("Play next") messages can
// be inserted ahead of waiting normal messages instead of always appending to the tail.
bool enqueueManualMessage(const String& text, uint8_t repeatCount,
                          const String& commandId = "", uint8_t priority = 0) {
  if (manualQueueIsFull()) return false;

  uint8_t pos = manualQueueCount;
  if (priority > 0) {
    pos = 0;
    while (pos < manualQueueCount && manualQueue[pos].priority >= priority) pos++;
  }
  for (uint8_t i = manualQueueCount; i > pos; --i) {
    manualQueue[i] = manualQueue[i - 1];
  }
  manualQueue[pos].text = text;
  manualQueue[pos].repeatCount = (uint8_t)constrain((int)repeatCount, 1, (int)MAX_MESSAGE_REPEATS);
  manualQueue[pos].commandId = commandId;
  manualQueue[pos].priority = priority;
  manualQueueCount++;
  return true;
}

bool dequeueManualMessage(String& text, uint8_t& repeatCount, String& commandId) {
  if (manualQueueIsEmpty()) return false;
  text = manualQueue[0].text;
  repeatCount = manualQueue[0].repeatCount;
  commandId = manualQueue[0].commandId;
  for (uint8_t i = 1; i < manualQueueCount; i++) {
    manualQueue[i - 1] = manualQueue[i];
  }
  manualQueueCount--;
  manualQueue[manualQueueCount] = ManualQueueItem();
  return true;
}

// ============================================================
// CALENDAR (birthdays + holidays, from the cloud; birthdays have local fallback)
// ============================================================
void initFallbackBirthdays() {
  cloudBirthdayCount = 0;
  for (size_t i = 0; i < sizeof(FALLBACK_BIRTHDAYS) / sizeof(FALLBACK_BIRTHDAYS[0]); i++) {
    if (cloudBirthdayCount >= MAX_BIRTHDAYS) break;
    strlcpy(cloudBirthdays[cloudBirthdayCount].name, FALLBACK_BIRTHDAYS[i].name, sizeof(cloudBirthdays[0].name));
    cloudBirthdays[cloudBirthdayCount].day = FALLBACK_BIRTHDAYS[i].day;
    cloudBirthdays[cloudBirthdayCount].month = FALLBACK_BIRTHDAYS[i].month;
    cloudBirthdayCount++;
  }
  cloudHolidayCount = 0;
}

int findTodayBirthdayIndex(const ClockNow& now) {
  if (!now.valid) return -1;
  for (uint8_t i = 0; i < cloudBirthdayCount; i++) {
    if (cloudBirthdays[i].day == now.day && cloudBirthdays[i].month == now.month) return (int)i;
  }
  return -1;
}

int findTodayHolidayIndex(const ClockNow& now) {
  if (!now.valid) return -1;
  for (uint8_t i = 0; i < cloudHolidayCount; i++) {
    if (cloudHolidays[i].day == now.day && cloudHolidays[i].month == now.month &&
        (cloudHolidays[i].year == 0 || (int)cloudHolidays[i].year == now.year)) {
      return (int)i;
    }
  }
  return -1;
}

// ============================================================
// WEATHER HELPERS
// ============================================================
String weatherCodeToText(int code) {
  switch (code) {
    case 0:  return "CLEAR";
    case 1:  return "MAINLY CLEAR";
    case 2:  return "PARTLY CLOUDY";
    case 3:  return "CLOUDY";
    case 45:
    case 48: return "FOG";
    case 51:
    case 53:
    case 55: return "DRIZZLE";
    case 61:
    case 63:
    case 65: return "RAIN";
    case 71:
    case 73:
    case 75: return "SNOW";
    case 80:
    case 81:
    case 82: return "RAIN SHOWERS";
    case 95: return "THUNDERSTORM";
    default: return "WEATHER";
  }
}

String weatherCodeToShortText(int code) {
  switch (code) {
    case 0:  return "CLEAR";
    case 1:  return "FAIR";
    case 2:  return "PARTLY";
    case 3:  return "CLOUDY";
    case 45:
    case 48: return "FOG";
    case 51:
    case 53:
    case 55: return "DRIZZLE";
    case 61:
    case 63:
    case 65: return "RAIN";
    case 71:
    case 73:
    case 75: return "SNOW";
    case 80:
    case 81:
    case 82: return "SHOWERS";
    case 95: return "STORM";
    default: return "WEATHER";
  }
}

bool extractJsonFloat(const String& src, const String& key, float& outVal, int startPos = 0, int endPos = -1) {
  if (endPos < 0 || endPos > (int)src.length()) endPos = src.length();

  int p = src.indexOf(key, startPos);
  if (p < 0 || p >= endPos) return false;
  p = src.indexOf(':', p);
  if (p < 0 || p >= endPos) return false;
  p++;

  while (p < endPos && (src[p] == ' ' || src[p] == '"')) p++;

  String num = "";
  while (p < endPos) {
    char c = src[p];
    if ((c >= '0' && c <= '9') || c == '-' || c == '.') num += c;
    else break;
    p++;
  }

  if (!num.length()) return false;
  outVal = num.toFloat();
  return true;
}

bool extractJsonInt(const String& src, const String& key, int& outVal, int startPos = 0, int endPos = -1) {
  float f = 0;
  if (!extractJsonFloat(src, key, f, startPos, endPos)) return false;
  outVal = (int)f;
  return true;
}

const char* advisoryShortText(const String& advisory) {
  if (advisory == "HOT DRINK WATER STAY HYDRATED") return "HOT";
  if (advisory == "COLD STAY WARM") return "COLD";
  if (advisory == "HUMID WEATHER") return "HUMID";
  if (advisory == "WINDY OUTSIDE") return "WINDY";
  return advisory.c_str();
}

bool fetchWeatherData(WeatherData& out, unsigned long attemptMs) {
  out.valid = false;
  out.summary = "";
  out.advisory = "";
  out.lastAttemptMs = attemptMs;
  out.lastFetchMs = 0;

  if (WiFi.status() != WL_CONNECTED) {
    return false;
  }

  WiFiClientSecure client;
  client.setInsecure();   // same trust model as the original sketch (no certificate pinning)
  client.setTimeout(HTTPS_TIMEOUT_MS);
  client.setHandshakeTimeout(HTTPS_TIMEOUT_MS / 1000UL);   // this API takes seconds

  HTTPClient https;
  if (!https.begin(client, WEATHER_URL)) {
    return false;
  }

  // These must be set after begin(), which resets HTTPClient's timeout fields.
  https.setConnectTimeout(HTTPS_TIMEOUT_MS);
  https.setTimeout((uint16_t)HTTPS_TIMEOUT_MS);
  int httpCode = https.GET();
  if (httpCode != HTTP_CODE_OK) {
    https.end();
    return false;
  }

  String body = https.getString();
  https.end();

  int currentStart = body.indexOf("\"current\"");
  if (currentStart < 0) return false;
  currentStart = body.indexOf('{', currentStart);
  if (currentStart < 0) return false;
  int currentEnd = body.indexOf('}', currentStart);
  if (currentEnd < 0) return false;

  float temp = 0;
  float feelsLike = 0;
  float wind = 0;
  int humidity = 0;
  int code = -1;

  bool okTemp = extractJsonFloat(body, "\"temperature_2m\"", temp, currentStart, currentEnd);
  bool okFeelsLike = extractJsonFloat(body, "\"apparent_temperature\"", feelsLike, currentStart, currentEnd);
  bool okWind = extractJsonFloat(body, "\"wind_speed_10m\"", wind, currentStart, currentEnd);
  bool okHumidity = extractJsonInt(body, "\"relative_humidity_2m\"", humidity, currentStart, currentEnd);
  bool okCode = extractJsonInt(body, "\"weather_code\"", code, currentStart, currentEnd);

  if (!(okTemp && okFeelsLike && okWind && okHumidity && okCode)) {
    return false;
  }

  out.valid = true;
  out.tempC = temp;
  out.feelsLikeC = feelsLike;
  out.humidityPct = humidity;
  out.windKmh = wind;
  out.weatherCode = code;
  out.summary = weatherCodeToText(code);
  out.advisory = "";

  if (temp >= 35.0f) out.advisory = "HOT DRINK WATER STAY HYDRATED";
  else if (temp <= 12.0f) out.advisory = "COLD STAY WARM";
  else if (humidity >= 85 && temp >= 28.0f) out.advisory = "HUMID WEATHER";
  else if (wind >= 20.0f) out.advisory = "WINDY OUTSIDE";

  out.lastFetchMs = attemptMs;
  return true;
}

void weatherTask(void* param) {
  (void)param;
  WeatherData result = { false, 0.0f, 0.0f, 0, 0.0f, -1, "", "", 0, 0 };
  bool ok = fetchWeatherData(result, weatherFetchAttemptMs);
  if (ok) {
    weatherFetched = result;
    weatherFetchSucceeded = true;
  } else {
    weatherFetchSucceeded = false;
  }
  weatherFetchCompleted = true;
  weatherFetchRunning = false;
  vTaskDelete(nullptr);
}

String buildWeatherMessage() {
  if (!weather.valid) return "BASTI WEATHER UNAVAILABLE";
  int temp = (int)(weather.tempC + 0.5f);
  int wind = (int)(weather.windKmh + 0.5f);

  String msg = "BASTI UP ";
  msg += String(temp);
  msg += "C ";
  msg += weatherCodeToShortText(weather.weatherCode);

  if (weather.humidityPct >= 75) {
    msg += " RH ";
    msg += String(weather.humidityPct);
    msg += "%";
  } else if (wind >= 15) {
    msg += " W ";
    msg += String(wind);
    msg += "KM";
  }

  if (weather.advisory.length()) {
    msg += " ";
    msg += advisoryShortText(weather.advisory);
  }
  return sanitizeText(msg);
}

String weatherStatusText() {
  if (!weather.valid) return "UNAVAILABLE";
  String s = String((int)(weather.tempC + 0.5f)) + "C";
  s += " feels " + String((int)(weather.feelsLikeC + 0.5f)) + "C";
  s += " | " + weather.summary;
  s += " | RH " + String(weather.humidityPct) + "%";
  s += " | Wind " + String((int)(weather.windKmh + 0.5f)) + " km/h";
  if (weather.advisory.length()) s += " | " + weather.advisory;
  return s;
}

// ============================================================
// FONT / SCROLL ENGINE
// ============================================================
void drawPixelSafe(int x, int y, bool state) {
  const int WIDTH = mx.getColumnCount();
  const int HEIGHT = 8;

  if (x < 0 || x >= WIDTH) return;
  if (y < 0 || y >= HEIGHT) return;

  int tx = FLIP_X ? ((WIDTH - 1) - x) : x;
  int ty = FLIP_Y ? ((HEIGHT - 1) - y) : y;

  mx.setPoint(ty, tx, state);
}

int textPixelWidth(const String& text) {
  if (!text.length()) return 0;

  int width = 0;
  uint8_t cBuf[8];
  for (int i = 0; i < (int)text.length(); i++) {
    width += mx.getChar(text[i], sizeof(cBuf), cBuf);
    if (i < (int)text.length() - 1) width += 1;
  }
  return width;
}

uint32_t messageDisplayDurationMs(const String& text, uint32_t minDurationMs) {
  int totalWidth = textPixelWidth(text);
  if (totalWidth <= (int)mx.getColumnCount()) return minDurationMs;

  uint32_t scrollMs = (uint32_t)(totalWidth + mx.getColumnCount() + 2) * DISPLAY_REFRESH_MS;
  return (scrollMs > minDurationMs) ? scrollMs : minDurationMs;
}

void buildScrollColumns(const String& text) {
  scrollColumnCount = 0;
  const int n = (int)text.length();
  uint8_t cBuf[8];
  for (int i = 0; i < n; i++) {
    uint8_t charWidth = mx.getChar(text[i], sizeof(cBuf), cBuf);
    for (uint8_t c = 0; c < charWidth && scrollColumnCount < MAX_TEXT_COLUMNS; c++) {
      scrollColumns[scrollColumnCount++] = cBuf[c];
    }
    if (i < n - 1 && scrollColumnCount < MAX_TEXT_COLUMNS) {
      scrollColumns[scrollColumnCount++] = 0x00;  // one-pixel gap between characters
    }
  }
}

void drawClockPixel(int x, int y, bool state) {
  if (x < 0 || x >= CLOCK_WIDTH) return;
  if (y < 0 || y >= CLOCK_HEIGHT) return;

  int tx = x;
  int ty = y;

  if (FLIP_X ^ clockFlipX) tx = (CLOCK_WIDTH - 1) - tx;
  if (FLIP_Y ^ clockFlipY) ty = (CLOCK_HEIGHT - 1) - ty;

  drawPixelSafe(CLOCK_X0 + tx, CLOCK_Y0 + ty, state);
}

// Draws one frame from the pre-rendered column buffer. No font lookups happen
// during animation, so every frame costs the same tiny amount of time.
void drawTextWindow(int16_t offsetX) {
  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::OFF);
  mx.clear();

  const int columns = (int)mx.getColumnCount();
  const bool effectiveTextFlipX = FLIP_X ^ textFlipX;
  const bool effectiveTextFlipY = FLIP_Y ^ textFlipY;
  for (int x = 0; x < columns; x++) {
    int textCol = x - offsetX;
    if (textCol < 0 || textCol >= scrollColumnCount) continue;

    int srcCol = effectiveTextFlipX ? (scrollColumnCount - 1 - textCol) : textCol;
    uint8_t bits = scrollColumns[srcCol];
    for (int row = 0; row < 7; row++) {
      bool on = (bits >> (6 - row)) & 0x01;
      int y = effectiveTextFlipY ? (6 - row) : row;
      drawPixelSafe(x, y, on);
    }
  }

  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::ON);
}

void startScrollMessage(const String& msg) {
  scrollText = sanitizeText(msg);
  if (!scrollText.length()) scrollText = "EMPTY";
  buildScrollColumns(scrollText);
  scrollPassesCompleted = 0;
  if (scrollColumnCount <= (int)mx.getColumnCount()) {
    scrollPixelOffset = (mx.getColumnCount() - scrollColumnCount) / 2;
    scrollActive = false;
  } else {
    scrollPixelOffset = mx.getColumnCount();
    scrollActive = true;
  }
}

void advanceScrollFrame() {
  if (!scrollText.length()) return;

  const int columns = (int)mx.getColumnCount();
  if (scrollColumnCount <= columns) {
    drawTextWindow((columns - scrollColumnCount) / 2);
    return;
  }

  drawTextWindow(scrollPixelOffset);
  if (!scrollActive) return;

  scrollPixelOffset--;

  if (scrollPixelOffset < -scrollColumnCount) {
    scrollPixelOffset = columns;
    scrollPassesCompleted++;
  }
}

// ============================================================
// COMPACT 3x5 TEXT + NOW PLAYING + ONE-PAGE NOTIFICATIONS
// ============================================================
// Music and BLE notifications share the same compact 3x5 glyphs as the clock
// digits, so a short code + elapsed time fits together on one 32x8 page.
const uint8_t COMPACT_ALPHA[26][5] = {
  {0b010,0b101,0b111,0b101,0b101}, // A
  {0b110,0b101,0b110,0b101,0b110}, // B
  {0b111,0b100,0b100,0b100,0b111}, // C
  {0b110,0b101,0b101,0b101,0b110}, // D
  {0b111,0b100,0b110,0b100,0b111}, // E
  {0b111,0b100,0b110,0b100,0b100}, // F
  {0b111,0b100,0b101,0b101,0b111}, // G
  {0b101,0b101,0b111,0b101,0b101}, // H
  {0b111,0b010,0b010,0b010,0b111}, // I
  {0b001,0b001,0b001,0b101,0b010}, // J
  {0b101,0b101,0b110,0b101,0b101}, // K
  {0b100,0b100,0b100,0b100,0b111}, // L
  {0b101,0b111,0b111,0b101,0b101}, // M
  {0b101,0b111,0b101,0b101,0b101}, // N
  {0b010,0b101,0b101,0b101,0b010}, // O
  {0b111,0b101,0b111,0b100,0b100}, // P
  {0b010,0b101,0b101,0b111,0b011}, // Q
  {0b110,0b101,0b110,0b101,0b101}, // R
  {0b111,0b100,0b111,0b001,0b111}, // S
  {0b111,0b010,0b010,0b010,0b010}, // T
  {0b101,0b101,0b101,0b101,0b111}, // U
  {0b101,0b101,0b101,0b101,0b010}, // V
  {0b101,0b101,0b101,0b111,0b101}, // W
  {0b101,0b101,0b010,0b101,0b101}, // X
  {0b101,0b101,0b010,0b010,0b010}, // Y
  {0b111,0b001,0b010,0b100,0b111}  // Z
};

const uint8_t* compactGlyph(char c) {
  static const uint8_t kSpace[5] = {0,0,0,0,0};
  static const uint8_t kDash[5]  = {0,0,0b111,0,0};
  static const uint8_t kDot[5]   = {0,0,0,0,0b010};
  static const uint8_t kColon[5] = {0,0b010,0,0b010,0};
  static const uint8_t kSlash[5] = {0b001,0b001,0b010,0b100,0b100};
  static const uint8_t kPlus[5]  = {0,0b010,0b111,0b010,0};
  static const uint8_t kPercent[5]={0b101,0b001,0b010,0b100,0b101};
  static const uint8_t kBang[5]  = {0b010,0b010,0b010,0,0b010};
  static const uint8_t kQues[5]  = {0b111,0b001,0b010,0,0b010};
  if (c >= '0' && c <= '9') return DIGITS[c - '0'];
  if (c >= 'A' && c <= 'Z') return COMPACT_ALPHA[c - 'A'];
  switch (c) {
    case '-': return kDash;
    case '.': return kDot;
    case ':': return kColon;
    case '/': return kSlash;
    case '+': return kPlus;
    case '%': return kPercent;
    case '!': return kBang;
    case '?': return kQues;
    case '\'': return kBang;
    default: return kSpace;
  }
}

// Logical pixel drawing for full 8-row pages. drawPixelSafe() applies the
// hardware FLIP_* mounting correction, so mirror here only for textFlip.
void drawMusicPixel(int x, int y, bool state) {
  if (!state) return;
  if (x < 0 || x >= 32 || y < 0 || y >= 8) return;
  // drawPixelSafe() already applies the hardware FLIP_* mounting correction;
  // only apply the user-facing text flip here so logical y=0 is visual top.
  if (textFlipX) x = 31 - x;
  if (textFlipY) y = 7 - y;
  drawPixelSafe(x, y, true);
}

void clearCompactPage(uint8_t cols[32]) {
  memset(cols, 0, 32);
}

int compactCharWidth(char c) {
  if (c == 'I') return 1;   // narrow vertical I saves 2 columns
  if (c == ' ') return 2;
  return 3;
}

int compactTextWidth(const String& text) {
  if (!text.length()) return 0;
  int w = 0;
  for (int i = 0; i < (int)text.length(); i++) w += compactCharWidth(text[i]);
  w += (int)text.length() - 1;  // 1 px gap between characters
  return w;
}

void drawCompactGlyphAt(char c, int x, uint8_t cols[32]) {
  if (c == ' ') return;
  if (c == 'I') {
    for (int row = 0; row < 5; row++) {
      if (x >= 0 && x < 32) cols[x] |= (uint8_t)(1u << row);
    }
    return;
  }
  const uint8_t* g = compactGlyph(c);
  for (int row = 0; row < 5; row++) {
    uint8_t bits = g[row];
    for (int col = 0; col < 3; col++) {
      if (bits & (1 << (2 - col))) {
        int px = x + col;
        if (px >= 0 && px < 32) cols[px] |= (uint8_t)(1u << row);
      }
    }
  }
}

// Render compact uppercase text centred inside the region, trimming trailing
// characters only if the text is wider than the region.
int compactPageRenderText(const String& input, int regionX, int regionWidth,
                          uint8_t cols[32]) {
  String text = bleSanitizeText(input);
  if (!text.length() || regionWidth < 1) return 0;
  while (text.length() && compactTextWidth(text) > regionWidth) {
    text.remove(text.length() - 1);
  }
  text.trim();
  if (!text.length()) return 0;
  int width = compactTextWidth(text);
  if (width > regionWidth) return 0;
  int startX = regionX + (regionWidth - width) / 2;
  int cx = startX;
  for (int i = 0; i < (int)text.length(); i++) {
    drawCompactGlyphAt(text[i], cx, cols);
    cx += compactCharWidth(text[i]) + 1;
  }
  return width;
}

void drawCompactPage(const uint8_t cols[32], int baseY) {
  for (int x = 0; x < 32; x++) {
    uint8_t bits = cols[x];
    if (!bits) continue;
    for (int row = 0; row < 5; row++) {
      if (bits & (1u << row)) drawMusicPixel(x, baseY + row, true);
    }
  }
}

// Vertical roll: old page moves up and out, new page rises from below.
void drawCompactRoll(const uint8_t oldCols[32], const uint8_t newCols[32],
                     int baseY, uint8_t step) {
  if (step >= 5) {
    drawCompactPage(newCols, baseY);
    return;
  }
  for (int x = 0; x < 32; x++) {
    uint8_t oldBits = oldCols[x];
    uint8_t newBits = newCols[x];
    if (!(oldBits | newBits)) continue;
    for (int row = 0; row < 5; row++) {
      int src = row + (int)step;
      bool on = (src < 5) ? ((oldBits >> src) & 1) : ((newBits >> (src - 5)) & 1);
      if (on) drawMusicPixel(x, baseY + row, true);
    }
  }
}

void drawCompactDigit(uint8_t digit, int x, int baseY) {
  if (digit > 9) return;
  const uint8_t* g = DIGITS[digit];
  for (int row = 0; row < 5; row++) {
    uint8_t bits = g[row];
    for (int col = 0; col < 3; col++) {
      if (bits & (1 << (2 - col))) drawMusicPixel(x + col, baseY + row, true);
    }
  }
}

void drawCompactDigitRoll(uint8_t fromDigit, uint8_t toDigit, int x, int baseY,
                          uint8_t step) {
  if (fromDigit > 9 || toDigit > 9) return;
  if (step >= 5) {
    drawCompactDigit(toDigit, x, baseY);
    return;
  }
  for (int col = 0; col < 3; col++) {
    for (int row = 0; row < 5; row++) {
      int src = row + (int)step;
      uint8_t bits = (src < 5) ? DIGITS[fromDigit][src] : DIGITS[toDigit][src - 5];
      if (bits & (1 << (2 - col))) drawMusicPixel(x + col, baseY + row, true);
    }
  }
}

int compactTimeWidth(const String& s) {
  int w = 0;
  for (int i = 0; i < (int)s.length(); i++) {
    w += (s[i] == ':') ? 1 : 3;
    if (i + 1 < (int)s.length()) w += 1;
  }
  return w;
}

// Single centred dot between minutes and seconds, blinking at 2 Hz.
void drawCompactColon(int x, int baseY) {
  if (((millis() / 500UL) & 1UL) == 0) {
    drawMusicPixel(x, baseY + 2, true);
  }
}

void drawCompactTimeStatic(const String& s, int x, int baseY) {
  int cx = x;
  for (int i = 0; i < (int)s.length(); i++) {
    char ch = s[i];
    if (ch == ':') {
      drawCompactColon(cx, baseY);
      cx += 1;
    } else if (ch >= '0' && ch <= '9') {
      drawCompactDigit((uint8_t)(ch - '0'), cx, baseY);
      cx += 3;
    } else {
      cx += 3;
    }
    if (i + 1 < (int)s.length()) cx += 1;
  }
}

void drawCompactTimeRoll(const String& oldS, const String& newS, int x, int baseY,
                         uint8_t step) {
  int cx = x;
  for (int i = 0; i < (int)newS.length(); i++) {
    char a = (i < (int)oldS.length()) ? oldS[i] : newS[i];
    char b = newS[i];
    if (b == ':' && a == ':') {
      drawCompactColon(cx, baseY);
      cx += 1;
    } else if (a >= '0' && a <= '9' && b >= '0' && b <= '9') {
      if (a == b) drawCompactDigit((uint8_t)(b - '0'), cx, baseY);
      else drawCompactDigitRoll((uint8_t)(a - '0'), (uint8_t)(b - '0'), cx, baseY, step);
      cx += 3;
    } else {
      if (b == ':') {
        drawCompactColon(cx, baseY);
        cx += 1;
      } else {
        if (b >= '0' && b <= '9') drawCompactDigit((uint8_t)(b - '0'), cx, baseY);
        cx += 3;
      }
    }
    if (i + 1 < (int)newS.length()) cx += 1;
  }
}

String formatElapsedClock(int totalSec) {
  if (totalSec < 0) totalSec = 0;
  if (totalSec > 99 * 60 + 59) totalSec = 99 * 60 + 59;
  int m = totalSec / 60;
  int s = totalSec % 60;
  char buf[12];
  snprintf(buf, sizeof(buf), "%d:%02d", m, s);
  return String(buf);
}

String stripBracketSections(const String& in) {
  String out;
  out.reserve(in.length());
  int depth = 0;
  for (int i = 0; i < (int)in.length(); i++) {
    char c = in[i];
    if (c == '(' || c == '[' || c == '{') {
      depth++;
      continue;
    }
    if (c == ')' || c == ']' || c == '}') {
      if (depth > 0) depth--;
      continue;
    }
    if (depth == 0) out += c;
  }
  return out;
}

// Song code logic:
//  - strip bracketed extras like "(From ...)" / "[Official Video]"
//  - 4+ words: first letter of the first 4 words (Toh Zinda Ho Tum -> TZHT)
//  - 3 words : first letter of each of the 3 words (Bhag Milkha Bhag -> BMB)
//  - 1-2 words: first 4 letters compacted together (Zinda -> ZIND, Yeh Bate -> YEHB)
bool isFillerWord(const String& w) {
  static const char* fillers[] = {
    "THE", "A", "AN", "OF", "IN", "ON", "TO", "TOH", "KA", "KI", "KE",
    "KO", "MEIN", "SE", "FOR", "AND", "OR", "WITH", "FROM"
  };
  for (size_t i = 0; i < sizeof(fillers) / sizeof(fillers[0]); i++) {
    if (w == fillers[i]) return true;
  }
  return false;
}

// Recognition-first abbreviation:
//  - strip bracketed extras "(From ...)" / "[Official Video]"
//  - drop "feat"/"ft" and everything after it
//  - 5+ words: ignore small filler words when choosing initials
//  - 4+ words: first letter of first 4 words (Toh Zinda Ho Tum -> TZHT)
//  - 3 words : all 3 initials + extra letter to fill 4th slot (BMBH / MRQE)
//  - 2 words : first word prioritised, second word always included (YEHB / CHAM / IKJU)
//  - 1 word  : first maxChars letters (Zinda -> ZIND)
String musicShortTitle(const String& rawTitle, int maxChars) {
  if (maxChars < 1) maxChars = 1;
  if (maxChars > 4) maxChars = 4;
  String stripped = stripBracketSections(rawTitle);
  String full = bleSanitizeText(stripped);
  if (!full.length()) full = bleSanitizeText(rawTitle);

  String allWords[12];
  int totalWords = 0;
  String cur = "";
  for (int i = 0; i < (int)full.length(); i++) {
    char c = full[i];
    if (isalnum((unsigned char)c)) {
      if (cur.length() < 24) cur += c;
    } else if (c == '\'') {
      continue;
    } else if (cur.length()) {
      if (totalWords < 12) allWords[totalWords++] = cur;
      cur = "";
    }
  }
  if (cur.length() && totalWords < 12) allWords[totalWords++] = cur;

  // Cut featured-artist suffix ("Song Ft. Singer" -> "Song").
  for (int i = 0; i < totalWords; i++) {
    if (allWords[i] == "FEAT" || allWords[i] == "FT") {
      totalWords = i;
      break;
    }
  }

  String words[8];
  int wc = 0;
  bool skipFillers = (totalWords >= 5);
  for (int i = 0; i < totalWords && wc < 8; i++) {
    if (skipFillers && isFillerWord(allWords[i])) continue;
    words[wc++] = allWords[i];
  }

  String code = "";
  if (wc >= 4) {
    int take = (maxChars < 4) ? maxChars : 4;
    for (int i = 0; i < take && i < wc; i++) code += words[i][0];
  } else if (wc == 3) {
    int take = (maxChars < 3) ? maxChars : 3;
    for (int i = 0; i < take; i++) code += words[i][0];
    if ((int)code.length() < maxChars) {
      for (int i = 0; i < 3 && i < wc && (int)code.length() < maxChars; i++) {
        if (words[i].length() > 1) code += words[i][1];
      }
    }
  } else if (wc == 2) {
    int reserveSecond = (maxChars >= 2) ? 1 : 0;
    int firstTake = (int)words[0].length();
    if (firstTake > maxChars - reserveSecond) firstTake = maxChars - reserveSecond;
    if (firstTake < 1 && maxChars > 0) firstTake = 1;
    for (int i = 0; i < firstTake && (int)code.length() < maxChars; i++) code += words[0][i];
    for (int i = 0; i < (int)words[1].length() && (int)code.length() < maxChars; i++) code += words[1][i];
    for (int i = firstTake; i < (int)words[0].length() && (int)code.length() < maxChars; i++) code += words[0][i];
  } else if (wc == 1) {
    for (int i = 0; i < (int)words[0].length() && (int)code.length() < maxChars; i++) code += words[0][i];
  }
  if (!code.length()) code = "SONG";
  if ((int)code.length() > maxChars) code.remove(maxChars);
  return code;
}

void resetMusicScreenState() {
  musicScreenActive = false;
  musicShownTitle = "";
  musicTitleAnim = false;
  musicElapsedShownSec = -1;
  musicTimeShown = "";
  musicTimeOld = "";
  musicTimeAnim = false;
  musicLastDrawMs = 0;
}

// Persistent Now Playing: short title on the left, elapsed time on the right,
// both on the same page. Seconds tick with the clock-style vertical digit roll;
// a new song rolls the title up like the clock seconds flip.
void drawMusicScreen(unsigned long nowMs) {
  AmsNowPlaying np;
  if (!amsClientGetNowPlaying(np)) return;

  float elapsed = np.elapsedSec;
  if (elapsed < 0.0f) elapsed = 0.0f;
  if (np.playbackState == 1 && np.rate > 0.0f && np.elapsedSec >= 0.0f) {
    elapsed += ((float)(nowMs - np.elapsedBaseMs) / 1000.0f) * np.rate;
  }
  if (np.durationSec > 0.0f && elapsed > np.durationSec) elapsed = np.durationSec;
  int elapsedSec = (int)elapsed;
  if (elapsedSec < 0) elapsedSec = 0;
  String newTime = formatElapsedClock(elapsedSec);
  int timeWidth = compactTimeWidth(newTime);
  bool longTime = (np.durationSec >= 600.0f) || (elapsedSec >= 600);
  int timeReserve = longTime ? 16 : 12;
  if (timeWidth > timeReserve) timeReserve = timeWidth;

  // Short song code (up to 4 chars normally, 3 for 10+ minute tracks) on
  // the left, a clear 3-pixel dash in the middle, elapsed time on the right.
  int maxTitleChars = longTime ? 3 : 4;
  String shortTitle = musicShortTitle(np.title, maxTitleChars);
  if (!shortTitle.length()) shortTitle = "S";
  int titleWidth = compactTextWidth(shortTitle);
  int separatorWidth = 4;  // 1px gap + 2px dash + 1px gap
  int totalWidth = titleWidth + separatorWidth + timeWidth;
  int startX = (32 - totalWidth) / 2;
  if (startX < 0) startX = 0;
  int titleX = startX;
  int timeX = titleX + titleWidth + separatorWidth;

  bool changed = false;
  if (!musicScreenActive) {
    musicScreenActive = true;
    musicShownTitle = shortTitle;
    clearCompactPage(musicTitleCurrent);
    compactPageRenderText(shortTitle, titleX, titleWidth, musicTitleCurrent);
    musicTitleAnim = false;
    musicElapsedShownSec = elapsedSec;
    musicTimeShown = newTime;
    musicTimeOld = newTime;
    musicTimeAnim = false;
    changed = true;
    Serial.printf("music: screen ON title=%s time=%s dur=%.0f player=%s\n",
                  shortTitle.c_str(), newTime.c_str(), np.durationSec, np.player);
  }

  if (shortTitle != musicShownTitle) {
    memcpy(musicTitleOld, musicTitleCurrent, sizeof(musicTitleCurrent));
    clearCompactPage(musicTitleCurrent);
    compactPageRenderText(shortTitle, titleX, titleWidth, musicTitleCurrent);
    musicShownTitle = shortTitle;
    musicTitleAnim = true;
    musicTitleAnimStartMs = nowMs;
    changed = true;
    Serial.printf("music: title -> %s\n", shortTitle.c_str());
  }

  if (musicTimeShown != newTime) {
    String oldTime = musicTimeShown;
    bool animate = (elapsedSec == musicElapsedShownSec + 1) &&
                   (compactTimeWidth(oldTime) == compactTimeWidth(newTime));
    musicTimeOld = oldTime;
    musicTimeShown = newTime;
    musicElapsedShownSec = elapsedSec;
    musicTimeAnim = animate;
    musicTimeAnimStartMs = nowMs;
    changed = true;
  }

  bool animWasRunning = musicTitleAnim || musicTimeAnim;
  uint8_t titleStep = 5;
  if (musicTitleAnim) {
    unsigned long dt = nowMs - musicTitleAnimStartMs;
    titleStep = (uint8_t)(dt / DISPLAY_REFRESH_MS);
    if (titleStep > 5) titleStep = 5;
  }
  uint8_t timeStep = 5;
  if (musicTimeAnim) {
    unsigned long dt = nowMs - musicTimeAnimStartMs;
    timeStep = (uint8_t)(dt / DISPLAY_REFRESH_MS);
    if (timeStep > 5) timeStep = 5;
  }

  if (!changed && !animWasRunning && (nowMs - musicLastDrawMs < 200UL)) return;
  musicLastDrawMs = nowMs;

  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::OFF);
  mx.clear();
  const int baseY = 1;
  if (musicTitleAnim && titleStep < 5) {
    drawCompactRoll(musicTitleOld, musicTitleCurrent, baseY, titleStep);
  } else {
    drawCompactPage(musicTitleCurrent, baseY);
  }
  // Separator: 1px gap + 2px dash + 2px gap so it never touches the title or time.
  for (int dx = 0; dx < 2; dx++) {
    drawMusicPixel(titleX + titleWidth + 1 + dx, baseY + 2, true);
  }
  if (musicTimeAnim && timeStep < 5) {
    drawCompactTimeRoll(musicTimeOld, musicTimeShown, timeX, baseY, timeStep);
  } else {
    drawCompactTimeStatic(musicTimeShown, timeX, baseY);
  }
  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::ON);

  if (titleStep >= 5) musicTitleAnim = false;
  if (timeStep >= 5) musicTimeAnim = false;
}

// One-page BLE notification: compact short text, vertical roll in and out,
// then a clean hold with no horizontal scrolling.
void prepareBleTextScreen(const String& text) {
  clearCompactPage(bleTextPage);
  compactPageRenderText(text, 0, 32, bleTextPage);
  bleTextEntryAnim = true;
  bleTextEntryStartMs = millis();
  bleTextExitStarted = false;
  bleTextExitStartMs = 0;
}

void drawBleTextScreen(unsigned long nowMs) {
  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::OFF);
  mx.clear();
  const int baseY = 1;
  static const uint8_t blankPage[32] = {0};
  if (bleTextExitStarted) {
    uint8_t step = (uint8_t)((nowMs - bleTextExitStartMs) / DISPLAY_REFRESH_MS);
    if (step > 5) step = 5;
    drawCompactRoll(bleTextPage, blankPage, baseY, step);
  } else if (bleTextEntryAnim) {
    uint8_t step = (uint8_t)((nowMs - bleTextEntryStartMs) / DISPLAY_REFRESH_MS);
    if (step > 5) step = 5;
    drawCompactRoll(blankPage, bleTextPage, baseY, step);
    if (step >= 5) bleTextEntryAnim = false;
  } else {
    drawCompactPage(bleTextPage, baseY);
  }
  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::ON);
}

// ============================================================
// CLOCK DRAW
// ============================================================
void drawDigit3x5(uint8_t digit, int x, int y) {
  if (digit > 9) return;
  for (int row = 0; row < 5; row++) {
    for (int col = 0; col < 3; col++) {
      bool on = (DIGITS[digit][row] >> (2 - col)) & 0x01;
      drawClockPixel(x + col, y + row, on);
    }
  }
}

void drawColon(int x, int y, bool visible) {
  if (!visible) return;
  drawClockPixel(x, y + 1, true);
  drawClockPixel(x, y + 3, true);
}

void drawSyncAnimation() {
  static int pos = 0;
  static unsigned long lastAnim = 0;

  if (millis() - lastAnim > 120) {
    lastAnim = millis();
    pos++;
    if (pos >= (int)mx.getColumnCount()) pos = 0;
  }

  mx.clear();
  drawPixelSafe(pos, 3, true);
  drawPixelSafe(pos, 4, true);
}

bool secondsAnimationRunning(unsigned long nowMs) {
  return secondsAnimActive && (nowMs - secondsAnimStartMs <= CLOCK_SECONDS_ANIM_MS);
}

// Retro seconds flip is back. Only the digits that actually change roll upward;
// unchanged tens appear static. Returns true when the second changed so the main
// loop redraws immediately.
bool updateClockSecondsAnimation(const ClockNow& now, unsigned long nowMs) {
  if (!now.valid) {
    lastClockSecond = -1;
    secondsAnimActive = false;
    return false;
  }
  if (lastClockSecond < 0) {
    lastClockSecond = now.second;
    secondsAnimActive = false;
    return false;
  }
  if (now.second == lastClockSecond) return false;

  int expectedSecond = (lastClockSecond + 1) % 60;
  if (now.second != expectedSecond) {
    // Time jumped (NTP correction); snap without animation.
    lastClockSecond = now.second;
    secondsAnimActive = false;
    return true;
  }

  secondsAnimFromTens = lastClockSecond / 10;
  secondsAnimFromOnes = lastClockSecond % 10;
  secondsAnimToTens = now.second / 10;
  secondsAnimToOnes = now.second % 10;
  secondsAnimStartMs = nowMs;
  secondsAnimActive = true;
  lastClockSecond = now.second;
  return true;
}

// Draws a 5-row window of the 10-row vertical strip [fromDigit (rows 0-4) over
// toDigit (rows 5-9)], shifted by step (0..5). One source pixel is chosen per
// LED, so old/new digits can never double-draw or tear, in any flip orientation.
void drawSecondsRoll(uint8_t fromDigit, uint8_t toDigit, int x, uint8_t step) {
  for (int col = 0; col < 3; col++) {
    for (int row = 0; row < 5; row++) {
      int src = row + (int)step;
      uint8_t digit = (src < 5) ? fromDigit : toDigit;
      int digitRow = (src < 5) ? src : src - 5;
      bool on = false;
      if (digit <= 9 && digitRow >= 0 && digitRow < 5) {
        on = ((DIGITS[digit][digitRow] >> (2 - col)) & 1) != 0;
      }
      drawClockPixel(x + col, row, on);
    }
  }
}

void drawClock(const ClockNow& now, unsigned long nowMs) {
  if (!now.valid) {
    drawSyncAnimation();
    return;
  }

  int h1 = now.hour / 10;
  int h2 = now.hour % 10;
  int m1 = now.minute / 10;
  int m2 = now.minute % 10;
  int s1 = now.second / 10;
  int s2 = now.second % 10;

  bool animateSeconds = secondsAnimationRunning(nowMs);
  if (!animateSeconds) secondsAnimActive = false;
  bool colonOn = (now.second % 2 == 0);

  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::OFF);
  mx.clear();

  drawDigit3x5(h1,  0, 0);
  drawDigit3x5(h2,  4, 0);
  drawColon   (8,  0, colonOn);
  drawDigit3x5(m1, 10, 0);
  drawDigit3x5(m2, 14, 0);
  drawColon   (18, 0, colonOn);

  if (animateSeconds) {
    uint8_t step = (uint8_t)((nowMs - secondsAnimStartMs) / DISPLAY_REFRESH_MS);
    if (step > 5) step = 5;
    if (secondsAnimFromTens == secondsAnimToTens) {
      drawDigit3x5(secondsAnimToTens, 20, 0);
    } else {
      drawSecondsRoll(secondsAnimFromTens, secondsAnimToTens, 20, step);
    }
    drawSecondsRoll(secondsAnimFromOnes, secondsAnimToOnes, 24, step);
  } else {
    drawDigit3x5(s1, 20, 0);
    drawDigit3x5(s2, 24, 0);
  }

  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::ON);
}


// ============================================================
// STATE ENGINE (priority preserved from the original clock)
// ============================================================
void activateState(DisplayState s, const String& msg, unsigned long durationMs) {
  activeState = s;
  activeMessage = sanitizeText(msg);
  activeStateUntil = millis() + durationMs;
  exitBlanking = false;
  exitBlankStartMs = 0;
  if (s == STATE_BLE) {
    scrollActive = false;
    prepareBleTextScreen(activeMessage);
  } else if (s != STATE_CLOCK && s != STATE_MUSIC) {
    startScrollMessage(activeMessage);
  }
}

// True while the Now Playing screen should be shown. While music is playing
// it stays on; if playback pauses/stops it returns to the clock after 30 s
// (MUSIC_IDLE_RETURN_MS) and comes back automatically when playback resumes.
bool musicScreenWanted() {
  static bool prevMediaActive = false;
  static unsigned long lastPlayingMs = 0;
  bool mediaActive = amsClientMediaActive();
  bool playing = amsClientIsPlaying();
  unsigned long now = millis();
  if (mediaActive && (!prevMediaActive || playing)) lastPlayingMs = now;
  prevMediaActive = mediaActive;
  if (!mediaActive) return false;
  if (playing) return true;
  return (now - lastPlayingMs < MUSIC_IDLE_RETURN_MS);
}

void returnToBaseState() {
  activeMessage = "";
  scrollActive = false;
  activeBlePriority = 0;
  exitBlanking = false;
  exitBlankStartMs = 0;
  bleTextEntryAnim = false;
  bleTextExitStarted = false;
  if (musicScreenWanted()) {
    activeState = STATE_MUSIC;
  } else {
    activeState = STATE_CLOCK;
    resetMusicScreenState();
  }
}

void scheduleMusicIfNeeded() {
  bool active = musicScreenWanted();
  if (active) {
    if (activeState == STATE_CLOCK) {
      activeState = STATE_MUSIC;
      activeMessage = "";
      scrollActive = false;
      activeBlePriority = 0;
      exitBlanking = false;
      Serial.println("music: screen ON");
    }
  } else if (activeState == STATE_MUSIC) {
    activeState = STATE_CLOCK;
    activeMessage = "";
    scrollActive = false;
    activeBlePriority = 0;
    exitBlanking = false;
    resetMusicScreenState();
    Serial.println("music: screen OFF");
  }
}

// Manual/cloud/scheduled messages are displayed a fixed number of complete cycles.
// A cycle is one full scroll pass (or a short hold for text that fits on screen);
// each cycle is separated by the same short blank beat and never cut off mid-letter.
void startManualMessage(const String& msg, uint8_t repeatCount) {
  currentManualText = msg;
  manualRepeatTotal = (uint8_t)constrain((int)repeatCount, 1, (int)MAX_MESSAGE_REPEATS);
  manualRepeatsDone = 0;
  manualGapActive = false;
  manualGapFinal = false;
  manualGapStartMs = 0;
  manualCycleStartMs = millis();
  activateState(STATE_MANUAL, msg, 0);
}

void triggerBirthdayMessage(size_t idx) {
  if (idx >= cloudBirthdayCount) return;
  lastBirthdayTrigger = millis();
  String msg = "HAPPY BIRTHDAY ";
  msg += cloudBirthdays[idx].name;
  activateState(STATE_BIRTHDAY, msg, BIRTHDAY_SHOW_MS);
}

void triggerHolidayMessage(size_t idx) {
  if (idx >= cloudHolidayCount) return;
  lastHolidayTrigger = millis();
  String msg = "TODAY ";
  msg += cloudHolidays[idx].title;
  activateState(STATE_HOLIDAY, msg, HOLIDAY_SHOW_MS);
}

void triggerWeatherMessage() {
  lastWeatherTrigger = millis();
  String msg = buildWeatherMessage();
  activateState(STATE_WEATHER, msg, messageDisplayDurationMs(msg, WEATHER_SHOW_MS));
}

bool stateBusy() {
  // Timed/manual states stay busy until they exit cleanly via finishStateIfExpired().
  // Clock and the persistent Now Playing screen are base states that overlays may replace.
  return activeState != STATE_CLOCK && activeState != STATE_MUSIC;
}

void clearDisplayFrame() {
  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::OFF);
  mx.clear();
  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::ON);
}

// Returns true on the tick the display returns to a base state (clock or music).
// Manual messages count complete cycles (repeatCount) instead of seconds.
// Timed states (birthday/holiday/weather/status/BLE) still finish their current
// pass/animation, blank for MESSAGE_EXIT_BLANK_MS, then return to the base state.
bool finishStateIfExpired() {
  if (activeState == STATE_CLOCK || activeState == STATE_MUSIC) return false;

  if (activeState == STATE_MANUAL) {
    if (!manualGapActive) return false;
    if (millis() - manualGapStartMs < MESSAGE_EXIT_BLANK_MS) return false;
    if (!manualGapFinal) {
      // Start the next repeat cycle from the beginning.
      manualGapActive = false;
      manualCycleStartMs = millis();
      startScrollMessage(activeMessage);
      return false;
    }
    manualGapActive = false;
    Serial.printf("manual: finished %u repeat(s)\n", (unsigned)manualRepeatTotal);
    currentManualText = "";
    currentManualCmdId = "";
    returnToBaseState();
    return true;
  }

  if (millis() < activeStateUntil) return false;

  if (!exitBlanking) {
    if (activeState == STATE_BLE) {
      if (!bleTextExitStarted) {
        bleTextExitStarted = true;
        bleTextExitStartMs = millis();
        return false;
      }
      if (millis() - bleTextExitStartMs < BLE_TEXT_ANIM_MS) return false;
    }
    bool atPassBoundary = !scrollActive || (scrollPixelOffset == (int16_t)mx.getColumnCount());
    if (!atPassBoundary) return false;  // let the message scroll fully off screen
    clearDisplayFrame();
    exitBlanking = true;
    exitBlankStartMs = millis();
    return false;
  }
  if (millis() - exitBlankStartMs < MESSAGE_EXIT_BLANK_MS) return false;

  returnToBaseState();
  return true;
}

void scheduleManualIfNeeded() {
  if (stateBusy()) return;
  if (manualQueueIsEmpty()) return;

  String msg;
  uint8_t repeatCount = 1;
  String cmdId;
  if (!dequeueManualMessage(msg, repeatCount, cmdId)) return;

  if (cmdId.length()) queueAck(cmdId.c_str(), "displayed");
  startManualMessage(msg, repeatCount);
  Serial.printf("manual: start %ux \"%s\"\n", (unsigned)repeatCount, msg.c_str());
}

void scheduleBirthdayIfNeeded(const ClockNow& now) {
  if (stateBusy()) return;
  int idx = findTodayBirthdayIndex(now);
  if (idx < 0) return;
  if (millis() - lastBirthdayTrigger < BIRTHDAY_REPEAT_MS) return;
  triggerBirthdayMessage((size_t)idx);
}

void scheduleHolidayIfNeeded(const ClockNow& now) {
  if (stateBusy()) return;
  if (findTodayBirthdayIndex(now) >= 0) return;
  int idx = findTodayHolidayIndex(now);
  if (idx < 0) return;
  if (millis() - lastHolidayTrigger < HOLIDAY_REPEAT_MS) return;
  triggerHolidayMessage((size_t)idx);
}

void scheduleWeatherIfNeeded(const ClockNow& now) {
  if (stateBusy()) return;
  if (!isMorningWeatherWindow(now)) return;
  if (findTodayBirthdayIndex(now) >= 0) return;
  if (millis() - lastWeatherTrigger < WEATHER_REPEAT_MS) return;
  if (!weather.valid) return;
  triggerWeatherMessage();
}

// Daily scheduled messages (custom "Good morning" / "Good night" etc.) are evaluated
// on-device in IST so they still fire if the cloud is briefly unreachable. Each one
// fires once per matching day and joins the normal manual queue.
void fireSchedulesIfDue(const ClockNow& now) {
  if (!now.valid || cloudScheduleCount == 0) return;
  for (uint8_t i = 0; i < cloudScheduleCount; i++) {
    DynSchedule& item = cloudSchedules[i];
    if ((item.daysMask & (1 << now.wday)) == 0) continue;
    if (item.hour != now.hour || item.minute != now.minute) continue;
    if (item.lastFiredYear == (uint16_t)now.year && item.lastFiredMonth == now.month && item.lastFiredDay == now.day) continue;

    String text = sanitizeText(String(item.text));
    if (!enqueueManualMessage(text, item.repeatCount, "", 0)) continue;
    item.lastFiredYear = (uint16_t)now.year;
    item.lastFiredMonth = (uint8_t)now.month;
    item.lastFiredDay = (uint8_t)now.day;
    Serial.printf("schedule: fired %02u:%02u x%u -> %s\n", item.hour, item.minute,
                  (unsigned)item.repeatCount, text.c_str());
  }
}

void scheduleStatusIfNeeded() {
  if (stateBusy()) return;
  if (otaInProgress) {
    activateState(STATE_STATUS, "UPDATING", STATUS_SHOW_MS);
    return;
  }
  if (WiFi.status() != WL_CONNECTED) {
    activateState(STATE_STATUS, "NO WIFI", STATUS_SHOW_MS);
    return;
  }
  if (!timeReady()) {
    activateState(STATE_STATUS, "SYNCING TIME", STATUS_SHOW_MS);
  }
}

void scheduleBleIfNeeded() {
  if (activeState == STATE_MANUAL) return;
  uint8_t nextPriority = bleDisplayPeekPriority();
  if (nextPriority == 0) {
    if (activeState != STATE_BLE) activeBlePriority = 0;
    return;
  }
  if (activeState == STATE_BLE && nextPriority <= activeBlePriority) return;

  String text;
  uint32_t durationMs = 0;
  uint8_t priority = 0;
  if (!bleDisplayTakeNext(text, durationMs, priority)) return;
  activeBlePriority = priority;
  activateState(STATE_BLE, text, durationMs);
  Serial.printf("ble: display priority=%u duration=%lu ms -> %s\n",
                (unsigned)priority, (unsigned long)durationMs, text.c_str());
}

// ============================================================
// WIFI + NTP + WEATHER + SERIAL STATUS
// ============================================================
void beginWifiAttempt() {
  if (WiFi.status() == WL_CONNECTED) return;
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  WiFi.setTxPower(WIFI_TX_POWER);
  lastWifiAttempt = millis();
  Serial.print("Connecting to WiFi: ");
  Serial.println(WIFI_SSID);
}

void maintainWiFi() {
  if (WiFi.status() != WL_CONNECTED) {
    if (millis() - lastWifiAttempt >= WIFI_RETRY_MS) beginWifiAttempt();
  }
}

void configureNTP() {
  configTime(0, 0, NTP_SERVER_1, NTP_SERVER_2, NTP_SERVER_3);
  ntpConfigured = true;
  lastNtpAttempt = millis();
}

void maintainNTP() {
  if (WiFi.status() != WL_CONNECTED) return;
  if (!ntpConfigured) { configureNTP(); return; }
  if (!timeReady() && millis() - lastNtpAttempt >= NTP_RETRY_MS) { configureNTP(); return; }
  if (millis() - lastNtpKick >= NTP_REFRESH_MS) {
    lastNtpKick = millis();
    configTime(0, 0, NTP_SERVER_1, NTP_SERVER_2, NTP_SERVER_3);
  }
}

void printStatusToSerialPeriodically() {
  static bool reportedConnected = false;
  if (WiFi.status() != WL_CONNECTED) { reportedConnected = false; return; }
  if (reportedConnected && millis() - lastStatusSerialPrint < SERIAL_STATUS_PRINT_MS) return;

  reportedConnected = true;
  lastStatusSerialPrint = millis();
  Serial.printf("WiFi %s  IP %s  RSSI %d dBm  heap %lu\n",
                WIFI_SSID, WiFi.localIP().toString().c_str(), (int)WiFi.RSSI(),
                (unsigned long)ESP.getFreeHeap());
  Serial.printf("Clock fw %s  state %s  cloud ok=%lu fail=%lu  cfg v%lu  cal v%lu\n",
                FIRMWARE_VERSION, stateName(activeState),
                (unsigned long)cloudOkCount, (unsigned long)cloudFailCount,
                (unsigned long)cloudConfigVersion, (unsigned long)cloudCalendarVersion);
  bleCompanionPrintStatus();
}

void maintainWeather(const ClockNow& now) {
  if (weatherFetchCompleted) {
    if (weatherFetchSucceeded) weather = weatherFetched;
    weatherFetchCompleted = false;
    weatherFetchSucceeded = false;
  }
  if (WiFi.status() != WL_CONNECTED) return;
  if (!isMorningWeatherWindow(now)) return;
  if (weatherFetchRunning) return;
  if (stateBusy() || cloudInFlight) return;  // never compete with an active animation or cloud request
  unsigned long ageMs = millis() - weather.lastAttemptMs;
  unsigned long intervalMs = weather.valid ? WEATHER_REFRESH_MS : WEATHER_RETRY_MS;
  if (weather.lastAttemptMs == 0 || ageMs >= intervalMs) {
    weather.lastAttemptMs = millis();
    weatherFetchAttemptMs = weather.lastAttemptMs;
    weatherFetchCompleted = false;
    weatherFetchSucceeded = false;
    weatherFetchRunning = true;
    if (xTaskCreate(weatherTask, "weatherTask", 16384, nullptr, 1, nullptr) != pdPASS) {
      weatherFetchRunning = false;
    }
  }
}

// ============================================================
// CLOUD SYNC (network runs in its own FreeRTOS task; all state stays in loop)
// ============================================================
String buildCloudRequest() {
  JsonDocument doc;
  doc["fw"] = FIRMWARE_VERSION;
  doc["nodeId"] = WiFi.macAddress();
  doc["rssi"] = (WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : -127;
  doc["heap"] = ESP.getFreeHeap();
  doc["uptime"] = (uint32_t)(millis() / 1000UL);
  doc["state"] = stateName(activeState);
  if (activeState != STATE_CLOCK) {
    String current = (activeState == STATE_MANUAL) ? currentManualText : activeMessage;
    if (current.length()) doc["currentText"] = current.substring(0, 80);
  }
  doc["configVersion"] = cloudConfigVersion;
  doc["calendarVersion"] = cloudCalendarVersion;
  doc["scheduleVersion"] = cloudScheduleVersion;
  if (otaStatus[0]) {
    doc["otaStatus"] = otaStatus;
    if (otaTarget[0]) doc["otaTarget"] = otaTarget;
  }

  JsonArray acks = doc["acks"].to<JsonArray>();
  inFlightAckCount = 0;
  for (uint8_t i = 0; i < pendingAckCount && i < MAX_PENDING_ACKS; i++) {
    JsonObject ack = acks.add<JsonObject>();
    ack["id"] = pendingAcks[i].id;
    ack["status"] = pendingAcks[i].status;
    strlcpy(inFlightAckIds[inFlightAckCount], pendingAcks[i].id, sizeof(inFlightAckIds[0]));
    inFlightAckCount++;
  }

  String out;
  serializeJson(doc, out);
  return out;
}

void applyCloudConfig(JsonObjectConst cfg) {
  if (!cfg["brightnessDay"].isNull())
    brightnessDay = (uint8_t)constrain(cfg["brightnessDay"].as<int>(), 0, 15);
  if (!cfg["brightnessNight"].isNull())
    brightnessNight = (uint8_t)constrain(cfg["brightnessNight"].as<int>(), 0, 15);
  if (!cfg["clockFlipX"].isNull()) clockFlipX = cfg["clockFlipX"].as<bool>();
  if (!cfg["clockFlipY"].isNull()) clockFlipY = cfg["clockFlipY"].as<bool>();
  if (!cfg["textFlipX"].isNull())  textFlipX  = cfg["textFlipX"].as<bool>();
  if (!cfg["textFlipY"].isNull())  textFlipY  = cfg["textFlipY"].as<bool>();
  Serial.printf("cloud: config applied (day=%u night=%u clockXY=%d/%d textXY=%d/%d)\n",
                brightnessDay, brightnessNight, clockFlipX, clockFlipY, textFlipX, textFlipY);
}

bool applyCloudCalendar(JsonObjectConst cal) {
  JsonArrayConst bArr = cal["birthdays"].as<JsonArrayConst>();
  JsonArrayConst hArr = cal["holidays"].as<JsonArrayConst>();
  if (bArr.isNull() || hArr.isNull()) return false;

  uint8_t bCount = 0;
  for (JsonObjectConst b : bArr) {
    if (bCount >= MAX_BIRTHDAYS) break;
    const char* name = b["name"] | "";
    int day = b["day"] | 0;
    int month = b["month"] | 0;
    if (!name[0] || day < 1 || day > 31 || month < 1 || month > 12) continue;
    strlcpy(cloudBirthdays[bCount].name, name, sizeof(cloudBirthdays[bCount].name));
    cloudBirthdays[bCount].day = (uint8_t)day;
    cloudBirthdays[bCount].month = (uint8_t)month;
    bCount++;
  }

  uint8_t hCount = 0;
  for (JsonObjectConst h : hArr) {
    if (hCount >= MAX_HOLIDAYS) break;
    const char* title = h["title"] | "";
    int year = h["year"] | 0;
    int month = h["month"] | 0;
    int day = h["day"] | 0;
    if (!title[0] || month < 1 || month > 12 || day < 1 || day > 31) continue;
    strlcpy(cloudHolidays[hCount].title, title, sizeof(cloudHolidays[hCount].title));
    cloudHolidays[hCount].year = (uint16_t)year;
    cloudHolidays[hCount].month = (uint8_t)month;
    cloudHolidays[hCount].day = (uint8_t)day;
    const char* category = h["category"] | "";
    cloudHolidays[hCount].category = strcmp(category, "public") == 0 ? 1
                                   : strcmp(category, "bank") == 0 ? 2
                                   : strcmp(category, "executive") == 0 ? 3 : 0;
    hCount++;
  }

  cloudBirthdayCount = bCount;
  cloudHolidayCount = hCount;
  Serial.printf("cloud: calendar applied (%u birthdays, %u holidays)\n",
                (unsigned)cloudBirthdayCount, (unsigned)cloudHolidayCount);
  return true;
}

// New cloud payloads carry repeatCount (1..6). Older payloads/firmware used
// durationSec; map that legacy value so OTA rollout and old history keep working.
uint8_t parseRepeatCountJson(JsonObjectConst obj, uint8_t fallback = 2) {
  int raw = (int)fallback;
  if (!obj["repeatCount"].isNull()) {
    raw = obj["repeatCount"].as<int>();
  } else if (!obj["durationSec"].isNull()) {
    int legacySec = obj["durationSec"].as<int>();
    if (legacySec <= 20) raw = 1;
    else if (legacySec <= 35) raw = 2;
    else if (legacySec <= 50) raw = 3;
    else if (legacySec <= 70) raw = 4;
    else raw = 6;
  }
  return (uint8_t)constrain(raw, 1, (int)MAX_MESSAGE_REPEATS);
}

void applyCloudSchedules(JsonArrayConst arr) {
  uint8_t count = 0;
  for (JsonObjectConst s : arr) {
    if (count >= MAX_SCHEDULES) break;
    const char* text = s["text"] | "";
    int hour = s["hour"] | -1;
    int minute = s["minute"] | -1;
    int daysMask = s["daysMask"] | 127;
    uint8_t repeatCount = parseRepeatCountJson(s, 2);
    if (!text[0] || hour < 0 || hour > 23 || minute < 0 || minute > 59) continue;
    if (daysMask < 1 || daysMask > 127) daysMask = 127;

    DynSchedule& item = cloudSchedules[count];
    memset(&item, 0, sizeof(item));
    strlcpy(item.text, text, sizeof(item.text));
    item.hour = (uint8_t)hour;
    item.minute = (uint8_t)minute;
    item.repeatCount = repeatCount;
    item.daysMask = (uint8_t)daysMask;
    count++;
  }
  cloudScheduleCount = count;
  Serial.printf("cloud: schedules applied (%u daily messages)\n", (unsigned)cloudScheduleCount);
}

void applyCloudCommands(JsonArrayConst cmds) {
  for (JsonObjectConst cmd : cmds) {
    const char* id = cmd["id"] | "";
    const char* type = cmd["type"] | "";
    const char* rawText = cmd["text"] | "";
    if (!id[0] || strcmp(type, "show_message") != 0 || !rawText[0]) {
      if (id[0]) queueAck(id, "failed");
      continue;
    }
    String text = sanitizeText(String(rawText));
    uint8_t repeatCount = parseRepeatCountJson(cmd, 2);
    int priority = constrain(cmd["priority"] | 0, 0, 100);
    if (enqueueManualMessage(text, repeatCount, String(id), (uint8_t)priority)) {
      Serial.printf("cloud: queued command %s (%ux, p%d): %s\n", id, (unsigned)repeatCount, priority, text.c_str());
    } else {
      queueAck(id, "failed");
      Serial.printf("cloud: queue full, failed command %s\n", id);
    }
  }
}

// ============================================================
// OTA UPDATE (download -> SHA-256 verify -> flash inactive slot -> restart)
// ============================================================
bool performOta(OtaJob* job) {
  Serial.printf("ota: downloading %s\n", job->url);

  WiFiClientSecure client;
  client.setCACert(CLOUD_ROOT_CA);
  client.setTimeout(15000);
  client.setHandshakeTimeout(15);

  // A freshly deployed asset can occasionally reach the clock without a
  // Content-Length header (edge cache miss / chunked response). Retry the GET a
  // few times so a cold-cache response never fails the whole update.
  HTTPClient https;
  int contentLength = -1;
  for (int attempt = 1; attempt <= 3; attempt++) {
    if (!https.begin(client, job->url)) {
      Serial.println("ota: https.begin failed");
      client.stop();
      delay(600);
      continue;
    }
    https.setConnectTimeout(10000);
    https.setTimeout((uint16_t)15000);
    https.addHeader("Authorization", String("Bearer ") + CLOUD_DEVICE_TOKEN);

    int code = https.GET();
    if (code != HTTP_CODE_OK) {
      Serial.printf("ota: HTTP %d (attempt %d/3)\n", code, attempt);
    } else {
      contentLength = https.getSize();
      if (contentLength > 0 && contentLength <= 1900000) break;
      Serial.printf("ota: unexpected size %d (attempt %d/3)\n", contentLength, attempt);
    }
    https.end();
    client.stop();
    contentLength = -1;
  }
  if (contentLength <= 0) {
    Serial.println("ota: download header failed after retries");
    return false;
  }
  if (!Update.begin((size_t)contentLength)) {
    Serial.printf("ota: Update.begin failed: %s\n", Update.errorString());
    https.end();
    return false;
  }

  WiFiClient* stream = https.getStreamPtr();
  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);

  uint8_t buf[1024];
  int remaining = contentLength;
  unsigned long lastData = millis();
  bool failed = false;
  while (remaining > 0) {
    size_t avail = stream->available();
    if (avail > 0) {
      size_t chunk = avail < sizeof(buf) ? avail : sizeof(buf);
      if ((int)chunk > remaining) chunk = (size_t)remaining;
      size_t n = stream->readBytes(buf, chunk);
      if (n == 0 || Update.write(buf, n) != n) {
        Serial.printf("ota: write failed: %s\n", Update.errorString());
        failed = true;
        break;
      }
      mbedtls_sha256_update(&sha, buf, n);
      remaining -= (int)n;
      lastData = millis();
    } else {
      if (!https.connected() && stream->available() == 0) { failed = true; break; }
      if (millis() - lastData > 20000UL) {
        Serial.println("ota: download stalled");
        failed = true;
        break;
      }
      delay(2);
    }
  }

  uint8_t digest[32];
  mbedtls_sha256_finish(&sha, digest);
  mbedtls_sha256_free(&sha);

  if (failed || remaining != 0) {
    Update.abort();
    https.end();
    return false;
  }

  char hex[65];
  for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", digest[i]);
  hex[64] = '\0';
  https.end();

  strlcpy(otaStatus, "verifying", sizeof(otaStatus));
  Serial.printf("ota: downloaded %d bytes, sha256 %s\n", contentLength, hex);
  if (strlen(job->sha256) != 64 || strcmp(hex, job->sha256) != 0) {
    Serial.printf("ota: sha256 mismatch (expected %s)\n", job->sha256);
    Update.abort();
    return false;
  }

  if (!Update.end(true)) {
    Serial.printf("ota: Update.end failed: %s\n", Update.errorString());
    return false;
  }

  // Persist the attempt target so, if this image fails and the bootloader
  // rolls back, the restored firmware can report the failure once and stop
  // the Worker from re-offering the same broken update.
  otaWriteAttemptMarker(job->version);

  strlcpy(otaStatus, "rebooting", sizeof(otaStatus));
  Serial.println("ota: verified, rebooting into new firmware");
  delay(500);
  ESP.restart();
  delay(2000);
  return true;
}

void otaTask(void* param) {
  OtaJob* job = (OtaJob*)param;
  bool ok = performOta(job);
  if (!ok) {
    Serial.printf("ota: update to %s failed\n", job->version);
    strlcpy(otaStatus, "failed", sizeof(otaStatus));
  } else {
    strlcpy(otaStatus, "failed", sizeof(otaStatus));  // only reached if ESP.restart() returned
  }
  otaInProgress = false;
  delete job;
  vTaskDelete(nullptr);
}

void startOtaTask(const char* version, const char* url, const char* sha256) {
  if (otaInProgress) return;
  if (!version[0] || !url[0] || strlen(sha256) != 64) return;
  if (strcmp(version, FIRMWARE_VERSION) == 0) return;

  OtaJob* job = new OtaJob();
  if (!job) {
    strlcpy(otaTarget, version, sizeof(otaTarget));
    strlcpy(otaStatus, "failed", sizeof(otaStatus));
    return;
  }
  strlcpy(job->version, version, sizeof(job->version));
  strlcpy(job->url, url, sizeof(job->url));
  strlcpy(job->sha256, sha256, sizeof(job->sha256));
  strlcpy(otaTarget, version, sizeof(otaTarget));
  strlcpy(otaStatus, "downloading", sizeof(otaStatus));
  otaInProgress = true;

  if (xTaskCreate(otaTask, "otaTask", 16384, job, 1, nullptr) != pdPASS) {
    Serial.println("ota: could not start task");
    delete job;
    otaInProgress = false;
    strlcpy(otaStatus, "failed", sizeof(otaStatus));
  }
}

void handleCloudResponse(char* raw) {
  cloudInFlight = false;
  if (!raw) {
    cloudFailCount++;
    if (millis() - lastCloudLogMs >= 10000UL) {
      lastCloudLogMs = millis();
      Serial.printf("cloud: sync failed (#%lu), will retry\n", (unsigned long)cloudFailCount);
    }
    return;
  }

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, raw);
  free(raw);
  if (err) {
    cloudFailCount++;
    Serial.printf("cloud: JSON error (%s)\n", err.c_str());
    return;
  }

  cloudOkCount++;
  bool gotConfig = !doc["config"].isNull();
  bool gotCalendar = !doc["calendar"].isNull();
  if (gotConfig) applyCloudConfig(doc["config"].as<JsonObjectConst>());
  if (gotCalendar && applyCloudCalendar(doc["calendar"].as<JsonObjectConst>())) {
    cloudCalendarVersion = doc["calendarVersion"] | cloudCalendarVersion;
  } else if (!gotCalendar) {
    cloudCalendarVersion = doc["calendarVersion"] | cloudCalendarVersion;
  }
  if (doc["configVersion"].isNull() == false) {
    cloudConfigVersion = doc["configVersion"] | cloudConfigVersion;
  }
  if (!doc["scheduleVersion"].isNull()) {
    uint64_t newScheduleVersion = doc["scheduleVersion"].as<uint64_t>();
    if (doc["schedules"].is<JsonArrayConst>()) {
      applyCloudSchedules(doc["schedules"].as<JsonArrayConst>());
      cloudScheduleVersion = newScheduleVersion;
    } else if (doc["schedules"].isNull()) {
      cloudScheduleVersion = newScheduleVersion;
    }
  }
  if (doc["commands"].is<JsonArrayConst>()) {
    applyCloudCommands(doc["commands"].as<JsonArrayConst>());
  }
  if (!doc["pollAfterMs"].isNull()) {
    cloudPollMs = constrain((uint32_t)(doc["pollAfterMs"] | CLOUD_DEFAULT_POLL_MS), CLOUD_MIN_POLL_MS, CLOUD_MAX_POLL_MS);
  }

  if (!doc["ota"].isNull()) {
    JsonObjectConst ota = doc["ota"].as<JsonObjectConst>();
    const char* otaVersion = ota["version"] | "";
    const char* otaUrl = ota["url"] | "";
    const char* otaSha = ota["sha256"] | "";
    if (otaUrl[0] && strlen(otaSha) == 64) {
      startOtaTask(otaVersion, otaUrl, otaSha);
    }
  }

  removeAckedPending();

  // A failed OTA status is reported once; forget it after a successful sync so a
  // later retry from the web app can be picked up cleanly.
  if (strcmp(otaStatus, "failed") == 0) {
    otaStatus[0] = '\0';
    otaTarget[0] = '\0';
    // Failure has been reported to the Worker; clear the persistent rollback marker.
    otaClearAttemptMarker();
  }

  if (gotConfig || gotCalendar || cloudOkCount <= 2 || millis() - lastCloudLogMs >= 30000UL) {
    lastCloudLogMs = millis();
    Serial.printf("cloud: sync ok #%lu  cfg v%lu  cal v%lu  heap %lu\n",
                  (unsigned long)cloudOkCount, (unsigned long)cloudConfigVersion,
                  (unsigned long)cloudCalendarVersion, (unsigned long)ESP.getFreeHeap());
  }
}

void cloudSyncTask(void* param) {
  (void)param;
  for (;;) {
    char* request = nullptr;
    if (xQueueReceive(cloudRequestQueue, &request, portMAX_DELAY) != pdTRUE) continue;

    String response;
    int httpCode = -1;
    if (WiFi.status() == WL_CONNECTED) {
      WiFiClientSecure client;
      client.setCACert(CLOUD_ROOT_CA);
      client.setTimeout(CLOUD_TIMEOUT_MS);
      client.setHandshakeTimeout(CLOUD_TIMEOUT_MS / 1000UL);

      HTTPClient https;
      if (https.begin(client, CLOUD_SYNC_URL)) {
        https.setConnectTimeout(CLOUD_TIMEOUT_MS);
        https.setTimeout((uint16_t)CLOUD_TIMEOUT_MS);
        https.addHeader("Content-Type", "application/json");
        https.addHeader("Authorization", String("Bearer ") + CLOUD_DEVICE_TOKEN);
        httpCode = https.POST(String(request));
        if (httpCode == HTTP_CODE_OK) response = https.getString();
        https.end();
      }
    }
    free(request);

    char* out = nullptr;
    if (httpCode == HTTP_CODE_OK && response.length() > 0) {
      out = (char*)malloc(response.length() + 1);
      if (out) memcpy(out, response.c_str(), response.length() + 1);
    }
    xQueueSend(cloudResponseQueue, &out, portMAX_DELAY);
  }
}

void serviceCloudSync() {
  if (!cloudRequestQueue || !cloudResponseQueue) return;

  char* response = nullptr;
  if (xQueueReceive(cloudResponseQueue, &response, 0) == pdTRUE) {
    handleCloudResponse(response);
  }

  if (otaInProgress) return;
  if (cloudInFlight) return;
  if (WiFi.status() != WL_CONNECTED) return;
  unsigned long nowMs = millis();
  if (nowMs - lastCloudRequestMs < cloudPollMs) return;

  String body = buildCloudRequest();
  char* payload = (char*)malloc(body.length() + 1);
  if (!payload) return;
  memcpy(payload, body.c_str(), body.length() + 1);
  if (xQueueSend(cloudRequestQueue, &payload, 0) == pdTRUE) {
    lastCloudRequestMs = nowMs;
    cloudInFlight = true;
  } else {
    free(payload);
  }
}


// ============================================================
// DISPLAY UPDATE
// ============================================================
void updateDisplayEngine() {
  ClockNow now = getISTNow();
  unsigned long nowMs = millis();
  bool clockSecondChanged = updateClockSecondsAnimation(now, nowMs);
  applyBrightnessByTime(now);

  bool returnedToBase = finishStateIfExpired();
  if (returnedToBase && activeState == STATE_CLOCK) {
    // Return to a crisp static clock face; next second tick resumes rolling seconds.
    secondsAnimActive = false;
  }
  fireSchedulesIfDue(now);

  // Persistent Now Playing replaces the clock while music is active; explicit
  // manual/cloud messages may still overlay it temporarily (BLE notifications
  // are suppressed while playback is active).
  scheduleMusicIfNeeded();
  scheduleBleIfNeeded();
  scheduleManualIfNeeded();
  scheduleBirthdayIfNeeded(now);
  scheduleHolidayIfNeeded(now);
  scheduleWeatherIfNeeded(now);
  scheduleStatusIfNeeded();

  bool forceClockFrame = (activeState == STATE_CLOCK) && (clockSecondChanged || returnedToBase);
  if (!forceClockFrame && (nowMs - lastDisplayFrame < DISPLAY_REFRESH_MS)) return;
  lastDisplayFrame = nowMs;

  if (activeState == STATE_CLOCK) {
    uint32_t redrawMs = secondsAnimActive ? DISPLAY_REFRESH_MS : CLOCK_REDRAW_MS;
    if (forceClockFrame || (nowMs - lastClockRedraw >= redrawMs)) {
      lastClockRedraw = nowMs;
      drawClock(now, nowMs);
    }
  } else if (activeState == STATE_MANUAL) {
    if (!manualGapActive) {
      advanceScrollFrame();
      bool cycleDone = scrollActive
        ? (scrollPassesCompleted > 0)
        : (nowMs - manualCycleStartMs >= SHORT_MESSAGE_HOLD_MS);
      if (cycleDone) {
        manualRepeatsDone++;
        manualGapFinal = (manualRepeatsDone >= manualRepeatTotal);
        clearDisplayFrame();
        manualGapActive = true;
        manualGapStartMs = nowMs;
      }
    }
    // While manualGapActive is true the panel stays cleared for MESSAGE_EXIT_BLANK_MS.
  } else if (activeState == STATE_MUSIC) {
    drawMusicScreen(nowMs);
  } else if (exitBlanking) {
    // Blank exit beat: keep the cleared frame until MESSAGE_EXIT_BLANK_MS elapses.
  } else if (activeState == STATE_BLE) {
    drawBleTextScreen(nowMs);
  } else {
    advanceScrollFrame();
  }
}

// ============================================================
// SETUP / LOOP
// ============================================================
void setup() {
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);  // never let USB serial backpressure stall the display loop
  unsigned long serialWaitStart = millis();
  while (!Serial && millis() - serialWaitStart < 1500UL) delay(10);
  delay(200);
  Serial.println();
  Serial.printf("MRPS Family Clock %s booting...\n", FIRMWARE_VERSION);
  otaCheckBootState();

  // Keep the display loop above cloud/TLS tasks so scrolling never starves while
  // the ESP32-C3 (single core) is busy with an HTTPS handshake.
  vTaskPrioritySet(nullptr, 2);

#if USE_HARDWARE_SPI
  pinMode(CS_PIN, OUTPUT);
  digitalWrite(CS_PIN, HIGH);
  SPI.begin(CLK_PIN, -1, DATA_PIN, CS_PIN);
#endif

  if (!mx.begin()) {
    Serial.println("ERROR: MAX7219 driver init failed (out of memory). Halting.");
    while (true) delay(1000);
  }
  mx.control(MD_MAX72XX::INTENSITY, DEFAULT_BRIGHTNESS_DAY);
  mx.clear();

  if (otaRollbackDetected) {
    activateState(STATE_STATUS, "UPDATE FAILED - ROLLED BACK", STATUS_SHOW_MS);
  }

  initFallbackBirthdays();

  // Initialize BLE before WiFi: on ESP32-C3 / Arduino core 3.3.12, bringing up
  // the BT controller after WiFi.begin() crashes in btdm (HLI Magic mismatch).
  if (!bleCompanionInit()) {
    Serial.println("WARNING: BLE companion failed to start; clock runs locally.");
  }

  cloudRequestQueue = xQueueCreate(1, sizeof(char*));
  cloudResponseQueue = xQueueCreate(1, sizeof(char*));
  if (!cloudRequestQueue || !cloudResponseQueue ||
      xTaskCreate(cloudSyncTask, "cloudSync", 16384, nullptr, 1, nullptr) != pdPASS) {
    Serial.println("WARNING: cloud sync task could not start; clock runs locally.");
  }

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(DEVICE_HOSTNAME);
  WiFi.setAutoReconnect(true);
  WiFi.setTxPower(WIFI_TX_POWER);

  beginWifiAttempt();
  configureNTP();

  Serial.printf("Cloud sync ready (poll %lu ms), free heap %lu\n",
                (unsigned long)cloudPollMs, (unsigned long)ESP.getFreeHeap());
}

void loop() {
  bleCompanionLoop();
  updateDisplayEngine();
  maintainWiFi();
  maintainNTP();

  ClockNow now = getISTNow();
  maintainWeather(now);
  otaVerifyIfNeeded();
  serviceCloudSync();
  printStatusToSerialPeriodically();

  delay(2);
}
