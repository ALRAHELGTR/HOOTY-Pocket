// =====================================================
//  HOOTY Pocket v1.2  -  M5StickS3
//  عيون حية + صوت + مايك + حساس حركة/اتزان + واي فاي + بلوتوث
//  المكتبة: M5Unified فقط (الباقي مدمج بالـ ESP32 core)
//  مهم: Partition Scheme = Huge APP
// =====================================================

#include <M5Unified.h>
#include <WiFi.h>
#include <WebServer.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>

// ---------------- الأنواع (لازم تكون فوك) ----------------
struct Note { uint16_t f; uint16_t ms; };
enum Mood { M_NORMAL, M_HAPPY, M_SAD, M_ANGRY, M_SLEEPY, M_SLEEP, M_SURPRISED, M_DIZZY, M_LOVE };

// ---------------- الإعدادات ----------------
const char* AP_SSID = "HOOTY-Pocket";
const char* AP_PASS = "12345678";
#define BLE_NAME "HOOTY"
// Nordic UART (يشتغل ويا Serial Bluetooth Terminal / nRF Connect)
#define SVC_UUID "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define RX_UUID  "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
#define TX_UUID  "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"

// اتجاه الميلان: إذا العيون تروح بالعكس غيّر الإشارة أو التبديل
#define TILT_SWAP   0      // 1 = بدّل محور X ويا Y
float TILT_X_SIGN = 1.0;
float TILT_Y_SIGN = 1.0;

int   LOUD_MIN     = 2500;   // أقل مستوى صوت يعتبر "عالي"
float SHAKE_G      = 1.0;    // قوة الهز (g)
unsigned long SLEEPY_AFTER = 60000;   // ينعس بعد دقيقة
unsigned long SLEEP_AFTER  = 120000;  // ينام بعد دقيقتين

// ---------------- متغيرات عامة ----------------
M5Canvas canvas(&M5.Display);
WebServer server(80);
int W = 240, H = 135;
uint16_t C_BG, C_EYE, C_PINK, C_RED, C_DIM;

uint8_t brightness = 160;
uint8_t volume     = 140;
bool soundOn   = true;
bool micReact  = true;
bool motionReact = true;
bool autoSleep = true;
bool showInfo  = false;

// ---------------- البلوتوث (متغيرات) ----------------
BLEServer* bleServer = nullptr;
BLECharacteristic* txChar = nullptr;
volatile bool bleConnected = false;
volatile bool bleRestartAdv = false;
volatile bool blePending = false;
char bleCmd[32];
unsigned long lastNotify = 0;

// ---------------- المزاج ----------------
const char* moodName[] = {"normal","happy","sad","angry","sleepy","sleep","surprised","dizzy","love"};
Mood mood = M_NORMAL, baseMood = M_NORMAL;
unsigned long moodUntil = 0;
unsigned long lastInteract = 0;

float lookX = 0, lookY = 0;
float imuLX = 0, imuLY = 0;
int   rndLX = 0, rndLY = 0;
float openness = 1.0;
bool  blinking = false;
unsigned long blinkStart = 0, nextBlink = 2000, nextIdleLook = 3000, lastFrame = 0;

void setMood(Mood m, unsigned long dur) {
  mood = m;
  if (dur > 0) moodUntil = millis() + dur;
  else { baseMood = m; moodUntil = 0; }
}

// ---------------- الصوت ----------------
const Note SND_HELLO[]  = {{880,80},{1175,80},{1568,140},{0,0}};
const Note SND_HAPPY[]  = {{1200,70},{1600,70},{2000,110},{0,0}};
const Note SND_GIGGLE[] = {{1800,50},{0,30},{2100,50},{0,30},{2400,50},{0,30},{2100,70},{0,0}};
const Note SND_SCARED[] = {{2600,60},{1800,60},{1100,160},{0,0}};
const Note SND_DIZZY[]  = {{900,90},{700,90},{900,90},{600,90},{500,200},{0,0}};
const Note SND_SAD[]    = {{700,180},{550,180},{420,300},{0,0}};
const Note SND_LOVE[]   = {{1047,120},{1319,120},{1568,120},{2093,220},{0,0}};
const Note SND_SNORE[]  = {{180,350},{0,250},{140,450},{0,0}};
const Note SND_WAKE[]   = {{600,70},{900,70},{1400,120},{0,0}};
const Note SND_BEEP[]   = {{2000,90},{0,0}};

const Note* sndPtr = nullptr;
int sndIdx = 0;
unsigned long sndNext = 0, micResumeAt = 0, micIgnoreUntil = 0;

bool micOn = false, spkOn = false;

void audioToSpeaker() {
  if (micOn) { M5.Mic.end(); micOn = false; }
  if (!spkOn) { M5.Speaker.begin(); spkOn = true; }
  M5.Speaker.setVolume(volume);
}
void audioToMic() {
  if (spkOn) { M5.Speaker.end(); spkOn = false; }
  if (!micOn) { M5.Mic.begin(); micOn = true; }
  micIgnoreUntil = millis() + 400;
}
void playSnd(const Note* s) {
  if (!soundOn) return;
  sndPtr = s; sndIdx = 0; sndNext = 0;
  audioToSpeaker();
}
void soundTick() {
  if (!sndPtr) {
    if (micResumeAt && millis() > micResumeAt) { micResumeAt = 0; audioToMic(); }
    return;
  }
  if (millis() < sndNext) return;
  Note n = sndPtr[sndIdx];
  if (n.ms == 0) { sndPtr = nullptr; micResumeAt = millis() + 150; return; }
  if (n.f > 0) M5.Speaker.tone(n.f, n.ms);
  sndNext = millis() + n.ms + 10;
  sndIdx++;
}

// ---------------- الصحيان والتفاعل ----------------
bool isSleeping() { return baseMood == M_SLEEP || baseMood == M_SLEEPY; }

void wakeUp() {
  lastInteract = millis();
  if (isSleeping()) {
    baseMood = M_NORMAL;
    setMood(M_SURPRISED, 900);
    M5.Display.setBrightness(brightness);
    playSnd(SND_WAKE);
  }
}

void goSleep() {
  baseMood = M_SLEEP; mood = M_SLEEP; moodUntil = 0;
  M5.Display.setBrightness(25);
  playSnd(SND_SNORE);
}

// ---------------- المايك ----------------
static int16_t micBuf[256];
int soundLevel = 0;
float noiseFloor = 400;

void onLoud() {
  if (isSleeping()) { wakeUp(); return; }
  lastInteract = millis();
  setMood(M_SURPRISED, 1500);
  playSnd(SND_SCARED);
}

void micTick() {
  if (!micOn) return;
  if (!M5.Mic.record(micBuf, 256, 16000)) return;
  long sum = 0;
  for (int i = 0; i < 256; i++) sum += micBuf[i];
  int mean = sum / 256;
  long dev = 0;
  for (int i = 0; i < 256; i++) dev += abs(micBuf[i] - mean);
  soundLevel = dev / 256;
  if (millis() < micIgnoreUntil) return;
  if (micReact && soundLevel > LOUD_MIN && soundLevel > noiseFloor * 4) {
    onLoud();
    micIgnoreUntil = millis() + 2500;
  }
  noiseFloor = noiseFloor * 0.98f + soundLevel * 0.02f;
}

// ---------------- حساس الحركة والاتزان ----------------
float ax = 0, ay = 0, az = 1;
int shakeHits = 0;
unsigned long shakeWin = 0;

void imuTick() {
  if (!M5.Imu.isEnabled()) return;
  M5.Imu.update();
  M5.Imu.getAccel(&ax, &ay, &az);

  float mag = sqrtf(ax * ax + ay * ay + az * az);
  float dev = fabsf(mag - 1.0f);

  // هز
  if (dev > SHAKE_G) {
    if (millis() - shakeWin > 700) { shakeWin = millis(); shakeHits = 0; }
    shakeHits++;
    if (shakeHits >= 3 && motionReact) {
      shakeHits = 0;
      lastInteract = millis();
      if (isSleeping()) { baseMood = M_NORMAL; M5.Display.setBrightness(brightness); }
      setMood(M_DIZZY, 3000);
      playSnd(SND_DIZZY);
    }
  } else if (dev > 0.35f && motionReact) {
    // شالوه أو حركوه
    if (isSleeping()) wakeUp(); else lastInteract = millis();
  }

  // ميلان = النظرة
  float tx = TILT_SWAP ? ay : ax;
  float ty = TILT_SWAP ? ax : ay;
  if (motionReact) {
    imuLX = constrain(-tx * TILT_X_SIGN * 34.0f, -24.0f, 24.0f);
    imuLY = constrain( ty * TILT_Y_SIGN * 24.0f, -16.0f, 16.0f);
  } else { imuLX = 0; imuLY = 0; }
}

// ---------------- البطارية ----------------
int batLevel() { return M5.Power.getBatteryLevel(); }
bool charging() { return (int)M5.Power.isCharging() == 1; }

// ---------------- الرسم ----------------
void drawHeart(int cx, int cy, int r, uint16_t c) {
  canvas.fillCircle(cx - r, cy - r / 2, r, c);
  canvas.fillCircle(cx + r, cy - r / 2, r, c);
  canvas.fillTriangle(cx - 2 * r + 1, cy - r / 4, cx + 2 * r - 1, cy - r / 4, cx, cy + (r * 16) / 10, c);
}

void drawSpiral(int cx, int cy, int dir) {
  for (int k = 0; k < 3; k++) {
    canvas.drawCircle(cx, cy, 8 + k * 9, C_EYE);
    canvas.drawCircle(cx, cy, 9 + k * 9, C_EYE);
  }
  float a = millis() / 110.0f * dir;
  canvas.fillCircle(cx + cosf(a) * 27, cy + sinf(a) * 27, 5, C_EYE);
}

void drawBattery() {
  int b = batLevel();
  if (b < 0) return;
  bool low = b < 15 && !charging();
  if (!low && !charging()) return;
  uint16_t c = low ? C_RED : C_EYE;
  canvas.drawRect(W - 30, 4, 22, 11, c);
  canvas.fillRect(W - 8, 7, 3, 5, c);
  canvas.fillRect(W - 28, 6, max(1, (18 * b) / 100), 7, c);
}

void drawEyes() {
  canvas.fillScreen(C_BG);
  int w = 52, h = 60, r = 16;
  if (mood == M_SURPRISED) { w = 60; h = 60; r = 30; }
  if (mood == M_SLEEPY)    { h = 10; r = 5; }
  if (mood == M_SLEEP)     { h = 6;  r = 3; }
  int eh = max(4, (int)(h * openness));
  if (mood == M_SLEEPY || mood == M_SLEEP) eh = h;
  int cy = H / 2 + (int)lookY;

  for (int i = 0; i < 2; i++) {
    int cx = (i == 0 ? 70 : 170) + (int)lookX;
    if (mood == M_LOVE) {
      int pulse = (millis() / 150) % 2;
      drawHeart(cx, cy, 15 + pulse * 2, C_RED);
      continue;
    }
    if (mood == M_DIZZY) { drawSpiral(cx, cy, i == 0 ? 1 : -1); continue; }

    int x = cx - w / 2, y = cy - eh / 2;
    canvas.fillRoundRect(x, y, w, eh, min(r, eh / 2), C_EYE);
    if (eh > 16) {
      if (mood == M_HAPPY) {
        canvas.fillRoundRect(x - 4, y + eh / 2 + 4, w + 8, eh, r, C_BG);
        canvas.fillEllipse(cx + (i == 0 ? -8 : 8), cy + 34, 14, 6, C_PINK);
      } else if (mood == M_ANGRY) {
        if (i == 0) canvas.fillTriangle(x - 1, y - 1, x + w + 1, y - 1, x + w + 1, y + eh / 2, C_BG);
        else        canvas.fillTriangle(x - 1, y - 1, x + w + 1, y - 1, x - 1,     y + eh / 2, C_BG);
      } else if (mood == M_SAD) {
        if (i == 0) canvas.fillTriangle(x - 1, y - 1, x + w + 1, y - 1, x - 1,     y + eh / 2, C_BG);
        else        canvas.fillTriangle(x - 1, y - 1, x + w + 1, y - 1, x + w + 1, y + eh / 2, C_BG);
      }
    }
  }

  if (mood == M_SLEEP) {
    int t = (millis() / 60) % 60;
    canvas.setTextColor(C_DIM);
    canvas.setTextSize(2); canvas.drawString("z", 196, 40 - t / 3);
    canvas.setTextSize(3); canvas.drawString("Z", 212, 22 - t / 4);
  }
  drawBattery();
  canvas.pushSprite(0, 0);
}

void drawInfoScreen() {
  canvas.fillScreen(C_BG);
  canvas.setTextColor(C_EYE);
  canvas.setTextSize(2);
  canvas.drawString("HOOTY Pocket", 6, 4);
  canvas.setTextSize(1);
  canvas.setTextColor(TFT_WHITE);
  int b = batLevel();
  canvas.setCursor(6, 30);
  canvas.printf("Battery: %d%% %s\n", b, charging() ? "(charging)" : "");
  canvas.setCursor(6, 44);
  canvas.printf("WiFi: %s  %s\n", AP_SSID, WiFi.softAPIP().toString().c_str());
  canvas.setCursor(6, 58);
  canvas.printf("Clients: %d   BLE: %s\n", WiFi.softAPgetStationNum(), bleConnected ? "connected" : "waiting");
  canvas.setCursor(6, 72);
  canvas.printf("Mood: %s\n", moodName[mood]);
  canvas.setCursor(6, 86);
  canvas.printf("Accel: %.2f %.2f %.2f\n", ax, ay, az);
  canvas.setCursor(6, 102);
  canvas.print("Sound:");
  int bar = constrain(soundLevel / 40, 0, 170);
  canvas.drawRect(50, 101, 172, 10, C_DIM);
  canvas.fillRect(51, 102, bar, 8, soundLevel > LOUD_MIN ? C_RED : C_EYE);
  canvas.setCursor(6, 120);
  canvas.setTextColor(C_DIM);
  canvas.print("B: back   A: pet");
  canvas.pushSprite(0, 0);
}

// ---------------- البلوتوث ----------------

class SrvCB : public BLEServerCallbacks {
  void onConnect(BLEServer* s) override { bleConnected = true; }
  void onDisconnect(BLEServer* s) override { bleConnected = false; bleRestartAdv = true; }
};

class RxCB : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* c) override {
    String v = String(c->getValue().c_str());
    v.trim(); v.toLowerCase();
    if (v.length() == 0 || v.length() >= sizeof(bleCmd)) return;
    strncpy(bleCmd, v.c_str(), sizeof(bleCmd) - 1);
    bleCmd[sizeof(bleCmd) - 1] = 0;
    blePending = true;
  }
};

void bleSetup() {
  BLEDevice::init(BLE_NAME);
  bleServer = BLEDevice::createServer();
  bleServer->setCallbacks(new SrvCB());
  BLEService* svc = bleServer->createService(SVC_UUID);
  txChar = svc->createCharacteristic(TX_UUID, BLECharacteristic::PROPERTY_NOTIFY);
  txChar->addDescriptor(new BLE2902());
  BLECharacteristic* rx = svc->createCharacteristic(
    RX_UUID, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  rx->setCallbacks(new RxCB());
  svc->start();
  BLEAdvertising* adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(SVC_UUID);
  adv->setScanResponse(true);
  BLEDevice::startAdvertising();
}

void bleNotify(const char* msg) {
  if (!bleConnected || !txChar) return;
  txChar->setValue((uint8_t*)msg, strlen(msg));
  txChar->notify();
}

// ---------------- الأوامر (مشتركة: أزرار + ويب + بلوتوث) ----------------
void doCmd(String a) {
  a.trim(); a.toLowerCase();
  if (a == "sleep") { goSleep(); return; }
  if (a == "wake")  { wakeUp(); return; }
  if (a == "info")  { showInfo = !showInfo; return; }

  if (isSleeping()) { baseMood = M_NORMAL; M5.Display.setBrightness(brightness); }
  lastInteract = millis();

  if      (a == "normal")    setMood(M_NORMAL, 0);
  else if (a == "happy")     { setMood(M_HAPPY, 0);  playSnd(SND_HAPPY); }
  else if (a == "sad")       { setMood(M_SAD, 0);    playSnd(SND_SAD); }
  else if (a == "angry")     { setMood(M_ANGRY, 0);  playSnd(SND_BEEP); }
  else if (a == "sleepy")    setMood(M_SLEEPY, 0);
  else if (a == "surprised") { setMood(M_SURPRISED, 2000); playSnd(SND_SCARED); }
  else if (a == "dizzy")     { setMood(M_DIZZY, 3000); playSnd(SND_DIZZY); }
  else if (a == "love")      { setMood(M_LOVE, 4000); playSnd(SND_LOVE); }
  else if (a == "pet")       { setMood(M_HAPPY, 2500); playSnd(SND_GIGGLE); }
  else if (a == "beep")      playSnd(SND_BEEP);
  else if (a == "giggle")    playSnd(SND_GIGGLE);
  else if (a == "left")      { rndLX = -22; nextIdleLook = millis() + 3000; }
  else if (a == "right")     { rndLX = 22;  nextIdleLook = millis() + 3000; }
  else if (a == "up")        { rndLY = -14; nextIdleLook = millis() + 3000; }
  else if (a == "down")      { rndLY = 14;  nextIdleLook = millis() + 3000; }
}

// ---------------- صفحة الويب ----------------
const char PAGE[] = R"HTML(
<!DOCTYPE html><html dir="rtl"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>HOOTY Pocket</title><style>
body{background:#0d0d0d;color:#eee;font-family:sans-serif;text-align:center;margin:0;padding:12px}
h1{color:#00dcff;margin:6px}h3{margin:16px 0 6px;color:#999}
.g{display:grid;grid-template-columns:repeat(3,1fr);gap:8px;max-width:440px;margin:auto}
button{background:#1c1c1c;color:#fff;border:1px solid #333;border-radius:12px;padding:13px 4px;font-size:15px}
button:active{background:#00dcff;color:#000}
.st{background:#161616;border-radius:12px;padding:10px;max-width:440px;margin:8px auto;font-size:14px;line-height:1.8}
.bar{height:8px;background:#222;border-radius:4px;overflow:hidden}.bar i{display:block;height:100%;background:#00dcff}
.row{display:flex;justify-content:space-between;align-items:center;max-width:440px;margin:6px auto;padding:0 6px}
input[type=range]{width:55%}
</style></head><body>
<h1>🦉 HOOTY Pocket</h1>
<div class="st" id="st">...</div>
<h3>المزاج</h3><div class="g">
<button onclick="c('normal')">😐 عادي</button><button onclick="c('happy')">😊 فرحان</button><button onclick="c('sad')">😢 زعلان</button>
<button onclick="c('angry')">😠 معصب</button><button onclick="c('surprised')">😮 مستغرب</button><button onclick="c('love')">😍 حب</button>
<button onclick="c('dizzy')">😵 دايخ</button><button onclick="c('sleepy')">😪 نعسان</button><button onclick="c('pet')">🤗 دلّعه</button></div>
<h3>النظرة</h3><div class="g">
<button onclick="c('left')">⬅️</button><button onclick="c('up')">⬆️</button><button onclick="c('right')">➡️</button>
<button onclick="c('sleep')">😴 نام</button><button onclick="c('down')">⬇️</button><button onclick="c('wake')">☀️ اصحى</button></div>
<h3>أصوات</h3><div class="g">
<button onclick="c('beep')">🔔 بيب</button><button onclick="c('giggle')">😆 ضحكة</button><button onclick="c('info')">📊 شاشة المعلومات</button></div>
<h3>الإعدادات</h3>
<div class="row"><span>☀️ السطوع</span><input type="range" min="10" max="255" id="bri" onchange="s('bri',this.value)"></div>
<div class="row"><span>🔊 الصوت</span><input type="range" min="0" max="255" id="vol" onchange="s('vol',this.value)"></div>
<div class="row"><span>🔈 الأصوات</span><input type="checkbox" id="snd" onchange="s('snd',this.checked?1:0)"></div>
<div class="row"><span>🎤 يتفاعل ويا الصوت</span><input type="checkbox" id="mic" onchange="s('mic',this.checked?1:0)"></div>
<div class="row"><span>📳 يتفاعل ويا الحركة</span><input type="checkbox" id="mot" onchange="s('mot',this.checked?1:0)"></div>
<div class="row"><span>😴 ينام تلقائي</span><input type="checkbox" id="slp" onchange="s('slp',this.checked?1:0)"></div>
<script>
function c(a){fetch('/c?a='+a)}
function s(k,v){fetch('/set?'+k+'='+v)}
let first=true;
async function up(){try{
 let j=await (await fetch('/s')).json();
 document.getElementById('st').innerHTML=
 '🙂 المزاج: <b>'+j.mood+'</b> &nbsp; 🔋 '+j.bat+'%'+(j.chg?' ⚡':'')+
 ' &nbsp; 🔵 BLE: '+(j.ble?'متصل':'لا')+
 '<br>📐 '+j.ax+' , '+j.ay+' , '+j.az+
 '<br>🎤 الصوت<div class="bar"><i style="width:'+Math.min(100,j.snd/40)+'%"></i></div>';
 if(first){first=false;bri.value=j.bri;vol.value=j.vol;snd.checked=j.so;mic.checked=j.mr;mot.checked=j.mo;slp.checked=j.as;}
}catch(e){}}
setInterval(up,1000);up();
</script></body></html>)HTML";

void handleRoot() { server.send(200, "text/html", PAGE); }
void handleCmd()  { doCmd(server.arg("a")); server.send(200, "text/plain", "ok"); }

void handleStatus() {
  char js[300];
  snprintf(js, sizeof(js),
    "{\"mood\":\"%s\",\"bat\":%d,\"chg\":%d,\"ble\":%d,\"ax\":%.2f,\"ay\":%.2f,\"az\":%.2f,"
    "\"snd\":%d,\"bri\":%d,\"vol\":%d,\"so\":%d,\"mr\":%d,\"mo\":%d,\"as\":%d}",
    moodName[mood], batLevel(), charging() ? 1 : 0, bleConnected ? 1 : 0, ax, ay, az,
    soundLevel, brightness, volume, soundOn, micReact, motionReact, autoSleep);
  server.send(200, "application/json", js);
}

void handleSet() {
  if (server.hasArg("bri")) { brightness = constrain(server.arg("bri").toInt(), 10, 255); if (!isSleeping()) M5.Display.setBrightness(brightness); }
  if (server.hasArg("vol")) { volume = constrain(server.arg("vol").toInt(), 0, 255); M5.Speaker.setVolume(volume); }
  if (server.hasArg("snd")) soundOn = server.arg("snd").toInt();
  if (server.hasArg("mic")) micReact = server.arg("mic").toInt();
  if (server.hasArg("mot")) motionReact = server.arg("mot").toInt();
  if (server.hasArg("slp")) autoSleep = server.arg("slp").toInt();
  server.send(200, "text/plain", "ok");
}

// ---------------- setup ----------------
void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);
  M5.Display.setRotation(1);
  M5.Display.setBrightness(brightness);
  W = M5.Display.width();
  H = M5.Display.height();

  canvas.setColorDepth(16);
  canvas.createSprite(W, H);
  C_BG   = TFT_BLACK;
  C_EYE  = canvas.color565(0, 220, 255);
  C_PINK = canvas.color565(255, 90, 150);
  C_RED  = canvas.color565(255, 40, 60);
  C_DIM  = canvas.color565(60, 90, 110);

  canvas.fillScreen(C_BG);
  canvas.setTextColor(C_EYE);
  canvas.setTextSize(3);
  canvas.drawString("HOOTY", W / 2 - canvas.textWidth("HOOTY") / 2, H / 2 - 12);
  canvas.pushSprite(0, 0);

  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);
  server.on("/", handleRoot);
  server.on("/c", handleCmd);
  server.on("/s", handleStatus);
  server.on("/set", handleSet);
  server.begin();

  bleSetup();

  M5.Speaker.end(); M5.Mic.end();
  spkOn = false; micOn = false;

  randomSeed(esp_random());
  lastInteract = millis();
  delay(600);
  setMood(M_HAPPY, 1800);
  playSnd(SND_HELLO);
}

// ---------------- loop ----------------
void loop() {
  M5.update();
  server.handleClient();
  unsigned long now = millis();

  // الأزرار
  if (M5.BtnA.wasClicked()) {
    if (showInfo) showInfo = false;
    else if (isSleeping()) wakeUp();
    else doCmd("pet");
  }
  if (M5.BtnA.wasHold()) { if (isSleeping()) wakeUp(); else goSleep(); }
  if (M5.BtnB.wasClicked()) { showInfo = !showInfo; lastInteract = now; }
  if (M5.BtnB.wasHold()) {
    static const char* cycle[] = {"normal","happy","sad","angry","love","dizzy","surprised"};
    static int ci = 0;
    ci = (ci + 1) % 7;
    doCmd(cycle[ci]);
  }

  // البلوتوث
  if (blePending) { blePending = false; doCmd(String(bleCmd)); }
  if (bleRestartAdv) { bleRestartAdv = false; delay(200); BLEDevice::startAdvertising(); }
  if (bleConnected && now - lastNotify > 2000) {
    lastNotify = now;
    char msg[64];
    snprintf(msg, sizeof(msg), "mood:%s bat:%d snd:%d", moodName[mood], batLevel(), soundLevel);
    bleNotify(msg);
  }

  // الحساسات والصوت
  soundTick();
  micTick();
  imuTick();

  // رجوع المزاج المؤقت
  if (moodUntil && now > moodUntil) { moodUntil = 0; mood = baseMood; }

  // النوم التلقائي
  if (autoSleep && !moodUntil) {
    unsigned long idle = now - lastInteract;
    if (idle > SLEEP_AFTER && baseMood != M_SLEEP) goSleep();
    else if (idle > SLEEPY_AFTER && baseMood == M_NORMAL) { baseMood = M_SLEEPY; mood = M_SLEEPY; }
  }

  // نظرات عشوائية
  if (!isSleeping() && now > nextIdleLook) {
    nextIdleLook = now + random(2000, 5000);
    rndLX = random(-12, 13);
    rndLY = random(-6, 7);
  }

  // الرمش
  if (!blinking && now > nextBlink && !isSleeping()) { blinking = true; blinkStart = now; }
  if (blinking) {
    unsigned long t = now - blinkStart;
    if (t < 80)       openness = 1.0f - t / 80.0f;
    else if (t < 160) openness = (t - 80) / 80.0f;
    else { openness = 1.0f; blinking = false; nextBlink = now + random(2000, 6000); }
  }

  // حركة النظرة الناعمة
  float tX = constrain(imuLX + rndLX, -26.0f, 26.0f);
  float tY = constrain(imuLY + rndLY, -18.0f, 18.0f);
  if (isSleeping()) { tX = 0; tY = 0; }
  lookX += (tX - lookX) * 0.25f;
  lookY += (tY - lookY) * 0.25f;

  // الرسم ~30 فريم
  if (now - lastFrame >= 33) {
    lastFrame = now;
    if (showInfo) drawInfoScreen(); else drawEyes();
  }
}
