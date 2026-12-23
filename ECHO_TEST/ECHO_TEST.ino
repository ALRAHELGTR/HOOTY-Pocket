// ECHO TEST - mic + speaker check for HOOTY BOT (ESP32-S3 DevKitC)
// Hold BOOT and talk (up to 4 s), let go: it plays your voice back.
// The bar on the screen shows the mic level all the time (talk near it: the bar must move).
// Wiring: MIC OUT 4 | AMP BCLK 15 / LRC 16 / DIN 7 / SD 5 | OLED SDA 8 / SCL 9
#include <Wire.h>
#include <U8g2lib.h>
#include <ESP_I2S.h>

const int PIN_BTN = 0, PIN_MIC = 4, PIN_BCLK = 15, PIN_LRC = 16, PIN_DIN = 7, PIN_SD = 5;
const int RATE = 16000;
const size_t MAX_REC = RATE * 4;               // 4 seconds

U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
I2SClass i2s;
bool scr = false;
int16_t* rec = nullptr;
size_t recN = 0;
int lastPeak = 0, lastMean = 0;

void screen(const char* title, const char* line, int level) {
  if (!scr) return;
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_7x13B_tr); u8g2.drawStr(0, 13, title);
  u8g2.setFont(u8g2_font_5x7_tr);   u8g2.drawStr(0, 26, line);
  u8g2.drawFrame(0, 34, 128, 12);
  int w = level * 126 / 100; if (w > 126) w = 126; if (w < 0) w = 0;
  u8g2.drawBox(1, 35, w, 10);
  char s[32];
  snprintf(s, sizeof(s), "peak %d  mid %d", lastPeak, lastMean);
  u8g2.drawStr(0, 58, s);
  u8g2.sendBuffer();
}

// Mic level 0..100 from 20 ms of samples
int micLevel() {
  int mn = 4095, mx = 0;
  long sum = 0;
  for (int i = 0; i < 320; i++) {
    int v = analogRead(PIN_MIC);
    sum += v; if (v < mn) mn = v; if (v > mx) mx = v;
    delayMicroseconds(55);
  }
  lastMean = sum / 320;
  return (mx - mn) * 100 / 2000;               // full swing of the mic is about 2000
}

void record() {
  screen("RECORDING", "talk now, let go to play", 100);
  recN = 0;
  uint32_t next = micros(), n = 0;
  while (digitalRead(PIN_BTN) == LOW && recN < MAX_REC) {
    while ((int32_t)(micros() - next) < 0) {}
    next += (n++ & 1) ? 63 : 62;               // 62.5 us = 16 kHz
    rec[recN++] = analogRead(PIN_MIC);
  }
  // remove the 1.25 V offset, then make it as loud as is clean (up to 70%)
  long sum = 0;
  for (size_t i = 0; i < recN; i++) sum += rec[i];
  int mean = recN ? sum / (long)recN : 0;
  int peak = 1;
  for (size_t i = 0; i < recN; i++) { rec[i] -= mean; int a = abs(rec[i]); if (a > peak) peak = a; }
  lastPeak = peak; lastMean = mean;
  float g = 23000.0f / peak; if (g > 40) g = 40;
  for (size_t i = 0; i < recN; i++) {
    float v = rec[i] * g;
    rec[i] = v > 32000 ? 32000 : (v < -32000 ? -32000 : (int16_t)v);
  }
  Serial.printf("recorded %u samples (%.1f s), mic middle %d, peak %d (bigger = louder)\n",
                (unsigned)recN, recN / (float)RATE, mean, peak);
}

void play() {
  screen("PLAYING", "listen...", 0);
  static int16_t buf[512];
  digitalWrite(PIN_SD, HIGH); delay(5);
  for (size_t i = 0; i < recN;) {
    int k = 0;
    while (i < recN && k < 512) { buf[k++] = rec[i]; buf[k++] = rec[i]; i++; }
    i2s.write((uint8_t*)buf, k * 2);
  }
  memset(buf, 0, sizeof(buf));
  for (int j = 0; j < 8; j++) i2s.write((uint8_t*)buf, sizeof(buf));
  digitalWrite(PIN_SD, LOW);
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_BTN, INPUT_PULLUP);
  pinMode(PIN_SD, OUTPUT); digitalWrite(PIN_SD, LOW);
  analogReadResolution(12);
  analogSetPinAttenuation(PIN_MIC, ADC_11db);
  Wire.begin(8, 9);
  for (int a = 0x3C; a <= 0x3D && !scr; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) { scr = true; u8g2.setI2CAddress(a * 2); }
  }
  if (scr) u8g2.begin();
  rec = (int16_t*)malloc(MAX_REC * 2);
  if (!rec) { screen("NO MEMORY", "", 0); while (true) delay(1000); }
  i2s.setPins(PIN_BCLK, PIN_LRC, PIN_DIN);
  if (!i2s.begin(I2S_MODE_STD, RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO))
    screen("I2S FAILED", "", 0);
  Serial.println("ECHO TEST ready: hold BOOT and talk");
}

void loop() {
  if (digitalRead(PIN_BTN) == LOW) {
    record();
    while (digitalRead(PIN_BTN) == LOW) delay(5);
    if (recN > RATE / 4) play();
    return;
  }
  int lv = micLevel();
  screen("ECHO TEST", "hold BOOT and talk", lv);
  delay(30);
}
