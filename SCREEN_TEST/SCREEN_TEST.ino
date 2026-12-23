// SCREEN TEST - ESP32-S3 DevKitC + 1.3" OLED (SH1106, I2C)
// Wiring: VCC 3V3 | GND GND | SCK 9 | SDA 8
// Open Serial (115200) to see the result
#include <Wire.h>
#include <U8g2lib.h>

U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
int sda = -1, scl = -1, addr = 0;

bool scan(int d, int c) {
  Wire.begin(d, c, 100000);
  bool any = false;
  for (int a = 1; a < 127; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) {
      Serial.printf("  found device at 0x%02X (SDA %d, SCL %d)\n", a, d, c);
      if (a == 0x3C || a == 0x3D) { sda = d; scl = c; addr = a; }
      any = true;
    }
  }
  if (!any) Serial.printf("  nothing on SDA %d, SCL %d\n", d, c);
  if (addr) return true;
  Wire.end();
  return false;
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println("\n=== SCREEN TEST ===");
  if (!scan(8, 9) && !scan(9, 8)) {
    Serial.println("RESULT: NO SCREEN. Check VCC/GND, SDA->8, SCK->9 and the soldering.");
    return;
  }
  if (sda == 9) Serial.println("NOTE: SDA and SCK wires are swapped (it still works).");
  Serial.printf("RESULT: screen at 0x%02X, drawing test...\n", addr);
  u8g2.setI2CAddress(addr * 2);
  u8g2.begin();
}

void loop() {
  if (!addr) { delay(1000); return; }
  static int n = 0;
  u8g2.clearBuffer();
  u8g2.drawFrame(0, 0, 128, 64);              // border: all 4 edges must show
  u8g2.setFont(u8g2_font_7x13B_tr);
  u8g2.drawStr(10, 18, "SCREEN OK!");
  u8g2.setFont(u8g2_font_5x7_tr);
  char s[32];
  snprintf(s, sizeof(s), "SDA %d  SCL %d  0x%02X", sda, scl, addr);
  u8g2.drawStr(10, 32, s);
  u8g2.drawDisc(20 + (n % 88), 48, 6);       // moving ball
  u8g2.sendBuffer();
  n += 2;
  delay(30);
}
