// SPEAKER TEST - ESP32-S3 DevKitC + MAX98357A (I2S) + 1.3" OLED
// Wiring: AMP LRC 16 | BCLK 15 | DIN 7 | Vin 5V | GND | speaker on + and -
// Plays: beep - rising sweep - little tune, then repeats. Hold BOOT = louder
#include <Wire.h>
#include <U8g2lib.h>
#include <ESP_I2S.h>

const int PIN_BCLK = 15, PIN_LRC = 16, PIN_DIN = 7, PIN_BTN = 0;
const int RATE = 24000;

U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
I2SClass i2s;
bool scr = false;

void show(const char* a, const char* b) {
  Serial.printf("%s  %s\n", a, b);
  if (!scr) return;
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_7x13B_tr); u8g2.drawStr(0, 14, a);
  u8g2.setFont(u8g2_font_5x7_tr);   u8g2.drawStr(0, 30, b);
  u8g2.drawStr(0, 60, "hold BOOT = louder");
  u8g2.sendBuffer();
}

// Plays one tone (freq Hz, ms). Both channels get the sample (amp plays (L+R)/2)
void tone2(float f1, float f2, int ms) {
  static int16_t buf[512];
  static float ph = 0;
  int n = RATE * ms / 1000;
  for (int i = 0; i < n;) {
    int k = 0;
    while (i < n && k < 512) {
      float vol = digitalRead(PIN_BTN) == LOW ? 0.9f : 0.35f;
      float env = 1.0f;
      if (i < 240) env = i / 240.0f;               // soft start/stop: no clicks
      if (n - i < 240) env = (n - i) / 240.0f;
      float f = f1 + (f2 - f1) * i / n;
      ph += 6.2832f * f / RATE; if (ph > 6.2832f) ph -= 6.2832f;
      int16_t v = (int16_t)(sinf(ph) * 32000 * vol * env);
      buf[k++] = v; buf[k++] = v; i++;
    }
    i2s.write((uint8_t*)buf, k * 2);
  }
}

void rest(int ms) { tone2(0, 0, ms); }

void setup() {
  Serial.begin(115200);
  pinMode(PIN_BTN, INPUT_PULLUP);
  Wire.begin(8, 9);
  for (int a = 0x3C; a <= 0x3D && !scr; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) { scr = true; u8g2.setI2CAddress(a * 2); }
  }
  if (scr) u8g2.begin();
  i2s.setPins(PIN_BCLK, PIN_LRC, PIN_DIN);
  if (!i2s.begin(I2S_MODE_STD, RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO)) {
    show("I2S FAILED", "check code/pins");
    while (true) delay(1000);
  }
  show("SPEAKER TEST", "starting...");
  delay(500);
}

void loop() {
  show("1) BEEP", "1000 Hz");
  tone2(1000, 1000, 600); rest(400);

  show("2) SWEEP", "200 -> 4000 Hz");
  tone2(200, 4000, 2000); rest(400);

  show("3) TUNE", "do re mi fa sol");
  const float notes[] = {523, 587, 659, 698, 784, 698, 659, 587, 523};
  for (float f : notes) { tone2(f, f, 180); rest(30); }
  rest(1500);
}
