// ============================================================
// MAX7219 hardware bring-up test — ESP32-C3 Mini
// Wiring: 5V->VCC, GND->GND, GPIO6->DIN, GPIO4->CLK, GPIO5->CS
// 4 cascaded 8x8 FC16 modules (32x8 pixels total)
// ============================================================
#include <Arduino.h>
#include <SPI.h>
#include <MD_MAX72xx.h>

#define HARDWARE_TYPE MD_MAX72XX::FC16_HW
#define MAX_DEVICES   4

#define DATA_PIN 6    // GPIO6 -> DIN  (MOSI)
#define CLK_PIN  4    // GPIO4 -> CLK  (SCK)
#define CS_PIN   5    // GPIO5 -> CS / LOAD

#ifndef USE_HARDWARE_SPI
#define USE_HARDWARE_SPI 1
#endif

#if USE_HARDWARE_SPI
MD_MAX72XX mx(HARDWARE_TYPE, SPI, CS_PIN, MAX_DEVICES);
#else
MD_MAX72XX mx(HARDWARE_TYPE, DATA_PIN, CLK_PIN, CS_PIN, MAX_DEVICES);
#endif

constexpr uint8_t ROWS = 8;
constexpr uint8_t TEST_INTENSITY = 4;

void setAll(bool on) {
  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::OFF);
  mx.clear();
  for (uint16_t c = 0; c < mx.getColumnCount(); c++) {
    for (uint8_t r = 0; r < ROWS; r++) mx.setPoint(r, c, on);
  }
  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::ON);
}

void showOneDevice(uint8_t dev) {
  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::OFF);
  mx.clear();
  uint16_t startCol = (uint16_t)dev * 8;
  for (uint16_t c = startCol; c < startCol + 8; c++) {
    for (uint8_t r = 0; r < ROWS; r++) mx.setPoint(r, c, true);
  }
  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::ON);
}

void showFrame() {
  const uint16_t W = mx.getColumnCount();
  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::OFF);
  mx.clear();
  for (uint16_t c = 0; c < W; c++) {
    mx.setPoint(0, c, true);
    mx.setPoint(ROWS - 1, c, true);
  }
  for (uint8_t r = 0; r < ROWS; r++) {
    mx.setPoint(r, 0, true);
    mx.setPoint(r, W - 1, true);
  }
  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::ON);
}

void showChecker(uint8_t phase) {
  const uint16_t W = mx.getColumnCount();
  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::OFF);
  mx.clear();
  for (uint16_t c = 0; c < W; c++) {
    for (uint8_t r = 0; r < ROWS; r++) {
      if (((c + r + phase) & 1) == 0) mx.setPoint(r, c, true);
    }
  }
  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::ON);
}

void showMovingBar() {
  const int W = (int)mx.getColumnCount();
  for (int pos = -2; pos <= W + 2; pos++) {
    mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::OFF);
    mx.clear();
    for (int c = pos - 1; c <= pos + 1; c++) {
      if (c < 0 || c >= W) continue;
      for (uint8_t r = 0; r < ROWS; r++) mx.setPoint(r, (uint16_t)c, true);
    }
    mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::ON);
    delay(45);
  }
}

void setup() {
  Serial.begin(115200);
  unsigned long waitStart = millis();
  while (!Serial && millis() - waitStart < 1500UL) delay(10);
  delay(200);

  Serial.println();
  Serial.println("============================================");
  Serial.println("MAX7219 bring-up test — ESP32-C3 Mini");
  Serial.printf("Pins: DIN=GPIO%d  CLK=GPIO%d  CS=GPIO%d\n", DATA_PIN, CLK_PIN, CS_PIN);
  Serial.printf("Modules: %d   Hardware: FC16_HW   SPI: %s\n",
                MAX_DEVICES, USE_HARDWARE_SPI ? "hardware FSPI @ 8 MHz" : "bit-banged");
  Serial.printf("Chip: %s  CPU: %u MHz  Flash: %u MB\n",
                ESP.getChipModel(), (unsigned)getCpuFrequencyMhz(), (unsigned)(ESP.getFlashChipSize() / (1024 * 1024)));

#if USE_HARDWARE_SPI
  pinMode(CS_PIN, OUTPUT);
  digitalWrite(CS_PIN, HIGH);
  SPI.begin(CLK_PIN, -1, DATA_PIN, CS_PIN);
#endif

  if (!mx.begin()) {
    Serial.println("ERROR: mx.begin() failed (out of memory).");
    while (true) delay(1000);
  }

  Serial.printf("mx.begin() OK — columns=%u, devices=%u\n",
                (unsigned)mx.getColumnCount(), (unsigned)mx.getDeviceCount());
  Serial.printf("Free heap after init: %u bytes\n", (unsigned)ESP.getFreeHeap());

  mx.control(MD_MAX72XX::INTENSITY, TEST_INTENSITY);
  mx.control(MD_MAX72XX::UPDATE, MD_MAX72XX::ON);
  mx.clear();

  Serial.println("Display cleared. Test patterns start in 1 second...");
  delay(1000);
}

void loop() {
  static uint32_t cycle = 0;
  cycle++;
  Serial.printf("\n--- Cycle %lu ---\n", (unsigned long)cycle);

  Serial.println("1) ALL LEDs ON");
  setAll(true);
  delay(1200);

  Serial.println("2) ALL LEDs OFF");
  setAll(false);
  delay(500);

  for (uint8_t dev = 0; dev < MAX_DEVICES; dev++) {
    Serial.printf("3) Device %u only (columns %u-%u)\n", dev, dev * 8, dev * 8 + 7);
    showOneDevice(dev);
    delay(900);
  }

  Serial.println("4) Border / frame");
  showFrame();
  delay(1200);

  Serial.println("5) Checkerboard (4 phases)");
  for (uint8_t phase = 0; phase < 4; phase++) {
    showChecker(phase);
    delay(350);
  }

  Serial.println("6) Moving bar across all 32 columns");
  showMovingBar();

  Serial.println("Pattern cycle complete.");
  setAll(false);
  delay(600);
}
