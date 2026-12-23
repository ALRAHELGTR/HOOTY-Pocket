// SOUND DIAG - finds the right MAX98357A wiring by trying all 6 orders of pins 15/16/7
// Each test beeps for 3 s and shows its number on the screen. Tell me which number made sound.
#include <Wire.h>
#include <U8g2lib.h>
#include <ESP_I2S.h>

const int RATE = 24000;
U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
I2SClass i2s;
bool scr = false;

// {BCLK, LRC, DIN}: test 1 is the correct wiring
const int combos[6][3] = {{15, 16, 7}, {16, 15, 7}, {15, 7, 16}, {7, 16, 15}, {16, 7, 15}, {7, 15, 16}};

void show(int t, const int* p) {
  Serial.printf("TEST %d: BCLK %d  LRC %d  DIN %d\n", t, p[0], p[1], p[2]);
  if (!scr) return;
  char s[32];
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_logisoso32_tn);
  snprintf(s, sizeof(s), "%d", t); u8g2.drawStr(54, 36, s);
  u8g2.setFont(u8g2_font_5x7_tr);
  snprintf(s, sizeof(s), "BCLK %d LRC %d DIN %d", p[0], p[1], p[2]);
  u8g2.drawStr(4, 50, s);
  u8g2.drawStr(4, 62, "sound? remember number");
  u8g2.sendBuffer();
}

void beep(int ms) {
  static int16_t buf[512];
  float ph = 0;
  int n = RATE * ms / 1000;
  for (int i = 0; i < n;) {
    int k = 0;
    while (i < n && k < 512) {
      float f = (i / (RATE / 4)) % 2 ? 1500 : 800;    // two-tone siren, easy to hear
      ph += 6.2832f * f / RATE; if (ph > 6.2832f) ph -= 6.2832f;
      int16_t v = (int16_t)(sinf(ph) * 28000);
      buf[k++] = v; buf[k++] = v; i++;
    }
    i2s.write((uint8_t*)buf, k * 2);
  }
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
  for (int t = 0; t < 6; t++) {
    const int* p = combos[t];
    show(t + 1, p);
    i2s.setPins(p[0], p[1], p[2]);
    if (i2s.begin(I2S_MODE_STD, RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO)) {
      beep(3000);
      i2s.end();
    }
    for (int i = 0; i < 3; i++) { pinMode(p[i], INPUT); }
    delay(800);
  }
}
