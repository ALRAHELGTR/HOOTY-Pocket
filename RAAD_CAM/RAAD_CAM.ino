// RAAD v1.0 - second robot face: ESP32-S3-CAM + 0.96" OLED (SSD1306 128x64)
// Finds the OLED pins and HOOTY's radio channel by itself. No Wi-Fi setup needed.
#include <Wire.h>
#include <U8g2lib.h>
#include <WiFi.h>
#include <Preferences.h>
#include <esp_now.h>
#include <esp_wifi.h>

enum Mood { NEUTRAL, HAPPY, SAD, ANGRY, SURPRISED, LOVE, SLEEPY, THINKING, LISTENING };
struct Packet { char magic[4]; uint8_t mood; uint8_t talking; };   // same as in HOOTY_AI

U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
Preferences prefs;

// Pins the camera does not use. GPIO 4/5 are left out on purpose:
// they are the camera bus, and the OV3660 answers at 0x3C like the OLED.
const int PINS[] = {41, 42, 1, 2, 14, 21, 47, 38, 39, 40, 3};
const int PIN_N = sizeof(PINS) / sizeof(PINS[0]);

volatile uint8_t  rxMood = SLEEPY;
volatile bool     rxTalk = false;
volatile uint32_t rxTime = 0;
volatile bool     linked = false;
uint32_t nextBlink = 2000, lastHop = 0;
int      channel = 1;

bool acks(uint8_t a) { Wire.beginTransmission(a); return Wire.endTransmission() == 0; }

// Returns the OLED address, or 0. A bus that answers everything is a stuck line.
uint8_t tryPins(int sda, int scl) {
  uint8_t found = 0;
  if (Wire.begin(sda, scl, 100000)) {
    Wire.setTimeOut(20);
    if (!acks(0x08)) {
      if (acks(0x3C)) found = 0x3C;
      else if (acks(0x3D)) found = 0x3D;
    }
  }
  if (!found) Wire.end();
  return found;
}

uint8_t findOled() {
  int a = prefs.getInt("sda", -1), b = prefs.getInt("scl", -1);
  if (a >= 0 && b >= 0) {
    uint8_t f = tryPins(a, b);
    if (f) return f;
  }
  for (int i = 0; i < PIN_N; i++)
    for (int j = 0; j < PIN_N; j++) {
      if (i == j) continue;
      uint8_t f = tryPins(PINS[i], PINS[j]);
      if (f) {
        prefs.putInt("sda", PINS[i]); prefs.putInt("scl", PINS[j]);
        Serial.printf("OLED: SDA=%d SCL=%d addr=0x%02X\n", PINS[i], PINS[j], f);
        return f;
      }
    }
  return 0;
}

void onPacket(const esp_now_recv_info_t* info, const uint8_t* d, int n) {
  if (n != (int)sizeof(Packet) || memcmp(d, "HOOT", 4) != 0) return;
  const Packet* k = (const Packet*)d;
  if (k->mood > LISTENING) return;
  rxMood = k->mood; rxTalk = k->talking; rxTime = millis(); linked = true;
}

void drawFace(uint8_t m, bool talking) {
  uint32_t t = millis();
  bool blink = false;
  if (t > nextBlink) {
    blink = true;
    if (t > nextBlink + 130) nextBlink = t + 2000 + random(3000);
  }
  int dx = (int)(sinf(t / 1100.0f) * 3), dy = (int)(sinf(t / 800.0f) * 2);
  if (m == THINKING) { dx = (int)(sinf(t / 350.0f) * 9); dy = -4; }
  int w = 30, h = 30;
  if (m == SURPRISED || m == LISTENING) { w = 34; h = 36; }
  if (m == SLEEPY) h = 8;
  if (blink && m != HAPPY && m != LOVE) h = 3;

  u8g2.clearBuffer();
  for (int i = 0; i < 2; i++) {
    int x = (i ? 90 : 38) + dx, y = 25 + dy, in = i ? -1 : 1;
    u8g2.setDrawColor(1);
    if (m == LOVE) {
      u8g2.drawDisc(x - 7, y - 5, 8);
      u8g2.drawDisc(x + 7, y - 5, 8);
      u8g2.drawTriangle(x - 15, y - 1, x + 15, y - 1, x, y + 15);
      continue;
    }
    if (h >= 18) u8g2.drawRBox(x - w / 2, y - h / 2, w, h, 7);
    else u8g2.drawBox(x - w / 2, y - h / 2, w, h);
    u8g2.setDrawColor(0);
    if (m == HAPPY) u8g2.drawDisc(x, y + 14, 18);
    if (h >= 18 && m == ANGRY)
      u8g2.drawTriangle(x - in * 17, y - 18, x + in * 17, y - 18, x + in * 17, y - 1);
    if (h >= 18 && m == SAD)
      u8g2.drawTriangle(x + in * 17, y - 18, x - in * 17, y - 18, x - in * 17, y - 1);
    // Raad's grumpy eyebrow line, so he looks different from Hooty
    if (h >= 18 && m == NEUTRAL) u8g2.drawBox(x - 18, y - 18, 36, 9);
  }
  u8g2.setDrawColor(1);
  if (talking) {
    int mh = 3 + abs((int)(sinf(t / 70.0f) * 9));
    u8g2.drawBox(52, 56 - mh / 2, 24, mh);
  } else if (m == THINKING) {
    for (int i = 0; i < 3; i++) u8g2.drawDisc(54 + i * 10, 57, ((t / 250) % 3 == (uint32_t)i) ? 3 : 1);
  }
  if (!linked) { u8g2.setFont(u8g2_font_5x7_tr); u8g2.drawStr(22, 62, "waiting for HOOTY"); }
  u8g2.sendBuffer();
}

void setup() {
  Serial.begin(115200);
  prefs.begin("raad", false);
  uint8_t addr = 0;
  while (!(addr = findOled())) {
    Serial.println("OLED not found - check VCC, GND, SDA, SCL");
    delay(2000);
  }
  u8g2.setI2CAddress(addr * 2);
  u8g2.setBusClock(400000);
  u8g2.begin();

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_ps(WIFI_PS_NONE);
  esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
  if (esp_now_init() == ESP_OK) esp_now_register_recv_cb(onPacket);
}

void loop() {
  uint32_t now = millis();
  if (linked && now - rxTime > 5000 && now > rxTime) linked = false;
  if (!linked && now - lastHop > 400) {        // search for Hooty's channel
    lastHop = now;
    channel = channel % 13 + 1;
    esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
  }
  if (linked) drawFace(rxMood, rxTalk);
  else drawFace(SLEEPY, false);
  delay(15);
}
