// SOUND DIAG 2 - MAX98357A on BCLK 15 / LRC 16 / DIN 7
// A) beep 16-bit   B) beep 32-bit   C) pin check: 7, 15, 16 go 3.3V / 0V slowly (measure at the AMP pins)
#include <Wire.h>
#include <U8g2lib.h>
#include <ESP_I2S.h>

const int BCLK = 15, LRC = 16, DIN = 7, RATE = 16000;
U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
I2SClass i2s;
bool scr = false;

void show(const char* a, const char* b, const char* c = "") {
  Serial.printf("%s | %s | %s\n", a, b, c);
  if (!scr) return;
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_7x13B_tr); u8g2.drawStr(0, 14, a);
  u8g2.setFont(u8g2_font_6x10_tr);  u8g2.drawStr(0, 34, b); u8g2.drawStr(0, 52, c);
  u8g2.sendBuffer();
}

void beep(bool bits32, int ms) {
  i2s.setPins(BCLK, LRC, DIN);
  bool ok = bits32 ? i2s.begin(I2S_MODE_STD, RATE, I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO)
                   : i2s.begin(I2S_MODE_STD, RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
  if (!ok) { show("I2S FAILED", bits32 ? "32-bit" : "16-bit"); delay(2000); return; }
  float ph = 0;
  int n = RATE * ms / 1000;
  static int32_t b32[256];
  static int16_t b16[256];
  for (int i = 0; i < n;) {
    int k = 0;
    while (i < n && k < 256) {
      float f = (i / (RATE / 4)) % 2 ? 1500 : 800;
      ph += 6.2832f * f / RATE; if (ph > 6.2832f) ph -= 6.2832f;
      float s = sinf(ph) * 0.9f;
      if (bits32) { int32_t v = (int32_t)(s * 2147483000.0f); b32[k++] = v; b32[k++] = v; }
      else        { int16_t v = (int16_t)(s * 32000.0f);      b16[k++] = v; b16[k++] = v; }
      i++;
    }
    if (bits32) i2s.write((uint8_t*)b32, k * 4); else i2s.write((uint8_t*)b16, k * 2);
  }
  i2s.end();
}

void setup() {
  Serial.begin(115200);
  Wire.begin(8, 9);
  for (int a = 0x3C; a <= 0x3D && !scr; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) { scr = true; u8g2.setI2CAddress(a * 2); }
  }
  if (scr) u8g2.begin();
}

void loop() {
  show("A) 16-BIT", "siren 4 sec", "sound? -> say A");
  beep(false, 4000); delay(500);
  show("B) 32-BIT", "siren 4 sec", "sound? -> say B");
  beep(true, 4000); delay(500);

  // C) measure with a multimeter between each AMP pin and GND: it must jump 0V <-> 3.3V
  const int pins[3] = {DIN, BCLK, LRC};
  const char* names[3] = {"DIN (7)", "BCLK (15)", "LRC (16)"};
  for (int p = 0; p < 3; p++) pinMode(pins[p], OUTPUT);
  for (int p = 0; p < 3; p++) {
    for (int t = 0; t < 4; t++) {
      bool hi = t % 2 == 0;
      for (int q = 0; q < 3; q++) digitalWrite(pins[q], LOW);
      digitalWrite(pins[p], hi);
      show("C) PIN CHECK", names[p], hi ? "now 3.3V" : "now 0V");
      delay(1500);
    }
  }
  for (int p = 0; p < 3; p++) pinMode(pins[p], INPUT);
}
