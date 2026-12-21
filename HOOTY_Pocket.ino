// =====================================================
//  HOOTY Pocket v2.0  -  M5StickS3
//  روبوت جيب حي: عيون + فم + تقليد الصوت + رقص + حيوان أليف (أكل/طاقة/سعادة)
//  + حساس حركة/اتزان + نرد + واي فاي + بلوتوث
//  المكتبة: M5Unified فقط   |   Partition Scheme = Huge APP
// =====================================================

#include <M5Unified.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>

// ---------------- الأنواع (لازم تكون فوك) ----------------
struct Note { uint16_t f; uint16_t ms; };
enum Mood {
  M_NORMAL, M_HAPPY, M_SAD, M_ANGRY, M_SLEEPY, M_SLEEP, M_SURPRISED, M_DIZZY, M_LOVE,
  M_WINK, M_LAUGH, M_CRY, M_CURIOUS, M_SCARED, M_YAWN, M_EAT, M_TALK, M_LISTEN, M_BORED, M_DANCE
};
enum Screen { SC_EYES, SC_STATS, SC_DICE, SC_INFO };
enum VoiceMode { V_CHIP, V_NORMAL, V_DEEP, V_ROBOT, V_REVERSE };
enum RecState { R_IDLE, R_REC, R_FINISH, R_PLAY };

// ---------------- الإعدادات ----------------
const char* AP_SSID = "HOOTY-Pocket";
const char* AP_PASS = "12345678";
#define BLE_NAME "HOOTY"
#define SVC_UUID "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define RX_UUID  "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
#define TX_UUID  "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"

#define TILT_SWAP   0        // 1 = بدّل محور X ويا Y
float TILT_X_SIGN = 1.0;     // -1 إذا العيون تروح بالعكس
float TILT_Y_SIGN = 1.0;

int   LOUD_MIN  = 2500;      // صوت عالي يخليه يرتعب
int   VOICE_TH  = 900;       // صوت كلام يبدي التسجيل التلقائي
float SHAKE_G   = 1.0;       // قوة الهز
unsigned long SLEEPY_AFTER = 60000;
unsigned long SLEEP_AFTER  = 120000;

#define REC_RATE  12000
#define REC_CHUNK 240        // 20ms

// ---------------- متغيرات عامة ----------------
M5Canvas canvas(&M5.Display);
WebServer server(80);
Preferences prefs;
int W = 240, H = 135;
uint16_t C_BG, C_EYE, C_PINK, C_RED, C_DIM, C_TEAR, C_YEL;

uint8_t brightness = 160;
uint8_t volume     = 160;
bool soundOn = true, micReact = true, motionReact = true, autoSleep = true;
Screen screen = SC_EYES;

// البلوتوث
BLEServer* bleServer = nullptr;
BLECharacteristic* txChar = nullptr;
volatile bool bleConnected = false, bleRestartAdv = false, blePending = false;
char bleCmd[32];
unsigned long lastNotify = 0;

// المزاج
const char* moodName[] = {"normal","happy","sad","angry","sleepy","sleep","surprised","dizzy","love",
  "wink","laugh","cry","curious","scared","yawn","eat","talk","listen","bored","dance"};
Mood mood = M_NORMAL, baseMood = M_NORMAL;
unsigned long moodUntil = 0, moodStart = 0, moodDur = 1;
Mood qMood = M_NORMAL; unsigned long qDur = 0; bool qHas = false;
unsigned long lastInteract = 0, nextIdleAct = 15000;

float lookX = 0, lookY = 0, imuLX = 0, imuLY = 0;
int   rndLX = 0, rndLY = 0;
float openness = 1.0;
bool  blinking = false;
unsigned long blinkStart = 0, nextBlink = 2000, nextIdleLook = 3000, lastFrame = 0;

// الرقص
bool danceOn = false;
float bounce = 0, avgLvl = 300;
unsigned long lastBeat = 0; int beatCount = 0;

// الحيوان الأليف
float happy = 80, energy = 80, full = 80;
unsigned long ageMin = 0, lastStat = 0, lastSave = 0, lastAgeTick = 0;

// النرد
int diceVal = 1; unsigned long diceUntil = 0, diceNextFace = 0;

// رسالة صغيرة على الشاشة
char toast[24] = ""; unsigned long toastUntil = 0;

// تقليد الصوت
int16_t* recBuf = nullptr;
size_t recMax = 0, recPos = 0, recLen = 0;
RecState recState = R_IDLE;
bool recManual = false, autoMimic = false;
VoiceMode voiceMode = V_CHIP;
const float VPITCH[] = {1.55f, 1.0f, 0.75f, 1.1f, 1.35f};
const char* voiceName[] = {"chipmunk", "normal", "deep", "robot", "reverse"};
unsigned long recLastLoud = 0, recStart = 0, playStart = 0, playEnd = 0, mimicCooldown = 0;
int talkAmp = 0;

// ---------------- الأصوات ----------------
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
const Note SND_NOM[]    = {{500,60},{0,60},{450,60},{0,60},{520,60},{0,60},{480,80},{0,0}};
const Note SND_YAWN[]   = {{600,150},{500,150},{420,200},{350,300},{0,0}};
const Note SND_SNEEZE[] = {{1200,60},{1500,60},{0,120},{2600,40},{900,180},{0,0}};
const Note SND_AAH[]    = {{1800,120},{2000,120},{2200,120},{2400,120},{2000,200},{0,0}};
const Note SND_OUCH[]   = {{1500,60},{900,140},{0,0}};
const Note SND_LAUGH[]  = {{1300,70},{0,40},{1500,70},{0,40},{1700,70},{0,40},{1500,90},{0,0}};
const Note SND_HUM[]    = {{784,150},{880,150},{988,150},{784,150},{1175,300},{0,0}};
const Note SND_CRY[]    = {{900,200},{800,200},{700,300},{0,100},{850,250},{700,350},{0,0}};
const Note SND_DICE[]   = {{3000,15},{0,40},{3000,15},{0,60},{3000,15},{0,80},{3000,15},{0,120},{3500,30},{0,0}};
const Note SND_CLICK[]  = {{2500,20},{0,0}};
const Note SND_WINK[]   = {{1600,40},{2400,60},{0,0}};
const Note SND_HMM[]    = {{600,120},{750,200},{0,0}};

const Note* sndPtr = nullptr;
int sndIdx = 0;
unsigned long sndNext = 0, micResumeAt = 0, micIgnoreUntil = 0;
bool micOn = false, spkOn = false;

// =====================================================
//                    الصوت (سماعة / مايك)
// =====================================================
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
  if (!soundOn || recState == R_REC || recState == R_FINISH) return;
  sndPtr = s; sndIdx = 0; sndNext = 0;
  audioToSpeaker();
}
void soundTick() {
  if (!sndPtr) {
    if (recState == R_IDLE && micResumeAt && millis() > micResumeAt) { micResumeAt = 0; audioToMic(); }
    return;
  }
  if (millis() < sndNext) return;
  Note n = sndPtr[sndIdx];
  if (n.ms == 0) { sndPtr = nullptr; micResumeAt = millis() + 150; return; }
  if (n.f > 0) M5.Speaker.tone(n.f, n.ms);
  sndNext = millis() + n.ms + 10;
  sndIdx++;
}

void showToast(const char* t) {
  strncpy(toast, t, sizeof(toast) - 1);
  toast[sizeof(toast) - 1] = 0;
  toastUntil = millis() + 1400;
}

// =====================================================
//                    المزاج
// =====================================================
void setMood(Mood m, unsigned long dur) {
  mood = m;
  moodStart = millis();
  moodDur = dur > 0 ? dur : 1;
  if (dur > 0) moodUntil = millis() + dur;
  else { baseMood = m; moodUntil = 0; }
}
void queueMood(Mood m, unsigned long d) { qMood = m; qDur = d; qHas = true; }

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
  baseMood = M_SLEEP; mood = M_SLEEP; moodUntil = 0; qHas = false;
  danceOn = false;
  M5.Display.setBrightness(25);
  playSnd(SND_SNORE);
}
void clampStats() {
  happy  = constrain(happy, 0.0f, 100.0f);
  energy = constrain(energy, 0.0f, 100.0f);
  full   = constrain(full, 0.0f, 100.0f);
}

// =====================================================
//                    الحفظ
// =====================================================
void saveState() {
  prefs.putFloat("hap", happy);
  prefs.putFloat("ene", energy);
  prefs.putFloat("ful", full);
  prefs.putULong("age", ageMin);
  prefs.putUChar("vm", (uint8_t)voiceMode);
  prefs.putUChar("vol", volume);
  prefs.putUChar("bri", brightness);
}
void loadState() {
  happy  = prefs.getFloat("hap", 80);
  energy = prefs.getFloat("ene", 80);
  full   = prefs.getFloat("ful", 80);
  ageMin = prefs.getULong("age", 0);
  voiceMode  = (VoiceMode)constrain((int)prefs.getUChar("vm", 0), 0, 4);
  volume     = prefs.getUChar("vol", 160);
  brightness = prefs.getUChar("bri", 160);
  clampStats();
}

// =====================================================
//                    تقليد الصوت
// =====================================================
void allocRec() {
  // جرّب PSRAM أول (6 ثواني) وإلا الذاكرة الداخلية
  size_t want = REC_RATE * 6;
  recBuf = (int16_t*)heap_caps_malloc(want * 2, MALLOC_CAP_SPIRAM);
  if (recBuf) { recMax = want; return; }
  want = REC_RATE * 3;
  while (want >= REC_RATE / 2) {
    size_t blk = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
    if (blk > want * 2 + 40000) {
      recBuf = (int16_t*)heap_caps_malloc(want * 2, MALLOC_CAP_8BIT);
      if (recBuf) { recMax = want; return; }
    }
    want = want * 2 / 3;
  }
}

void startRec(bool manual) {
  if (!recBuf || recState != R_IDLE) return;
  if (isSleeping()) { baseMood = M_NORMAL; M5.Display.setBrightness(brightness); }
  sndPtr = nullptr; micResumeAt = 0;
  audioToMic();
  recManual = manual; recPos = 0; recState = R_REC;
  recStart = recLastLoud = millis();
  mood = M_LISTEN; moodStart = millis(); moodDur = 60000; moodUntil = millis() + 60000;
  lastInteract = millis();
}

void processVoice() {
  long sum = 0;
  for (size_t i = 0; i < recLen; i++) sum += recBuf[i];
  int mean = sum / (long)recLen;
  int peak = 1;
  for (size_t i = 0; i < recLen; i++) {
    int v = recBuf[i] - mean;
    recBuf[i] = v;
    if (abs(v) > peak) peak = abs(v);
  }
  float g = 26000.0f / peak;
  if (g > 6.0f) g = 6.0f;
  for (size_t i = 0; i < recLen; i++) {
    int v = (int)(recBuf[i] * g);
    recBuf[i] = constrain(v, -32767, 32767);
  }
  if (voiceMode == V_ROBOT) {
    for (size_t i = 0; i < recLen; i++) {
      float m = sinf(2.0f * PI * 55.0f * i / REC_RATE);
      recBuf[i] = (int16_t)(recBuf[i] * m);
    }
  } else if (voiceMode == V_REVERSE && recLen > 1) {
    for (size_t i = 0, j = recLen - 1; i < j; i++, j--) {
      int16_t t = recBuf[i]; recBuf[i] = recBuf[j]; recBuf[j] = t;
    }
  }
}

void playVoice() {
  if (!recBuf || recLen == 0) return;
  sndPtr = nullptr;
  audioToSpeaker();
  uint32_t rate = (uint32_t)(REC_RATE * VPITCH[voiceMode]);
  M5.Speaker.playRaw(recBuf, recLen, rate, false, 1, 0);
  playStart = millis();
  playEnd = playStart + (uint32_t)((uint64_t)recLen * 1000ULL / rate) + 60;
  recState = R_PLAY;
  mood = M_TALK; moodStart = millis(); moodDur = playEnd - playStart; moodUntil = playEnd + 400;
  happy += 3; clampStats();
}

void recTick() {
  unsigned long now = millis();
  if (recState == R_REC) {
    if (recPos + REC_CHUNK <= recMax) {
      if (M5.Mic.record(&recBuf[recPos], REC_CHUNK, REC_RATE)) recPos += REC_CHUNK;
    }
    if (recPos >= REC_CHUNK * 3) {
      int16_t* p = &recBuf[recPos - REC_CHUNK * 3];
      long s = 0, m = 0;
      for (int i = 0; i < REC_CHUNK; i++) m += p[i];
      m /= REC_CHUNK;
      for (int i = 0; i < REC_CHUNK; i++) s += abs(p[i] - m);
      int lvl = s / REC_CHUNK;
      talkAmp = lvl;
      if (lvl > VOICE_TH / 2) recLastLoud = now;
    }
    bool isFull   = recPos + REC_CHUNK > recMax;
    bool silent  = !recManual && (now - recLastLoud > 700) && (now - recStart > 500);
    bool timeout = recManual && (now - recStart > 20000);
    if (isFull || silent || timeout) recState = R_FINISH;
  }
  else if (recState == R_FINISH) {
    if (M5.Mic.isRecording()) return;
    recLen = recPos;
    if (!recManual) {
      size_t trim = (size_t)(REC_RATE * 0.6f);
      if (recLen > trim) recLen -= trim;
    }
    if (recLen < REC_RATE / 4) {
      recState = R_IDLE; mood = baseMood; moodUntil = 0;
      mimicCooldown = now + 500;
      return;
    }
    processVoice();
    playVoice();
  }
  else if (recState == R_PLAY) {
    if (now >= playEnd && !M5.Speaker.isPlaying()) {
      recState = R_IDLE; talkAmp = 0;
      mood = baseMood; moodUntil = 0;
      micResumeAt = now + 150;
      mimicCooldown = now + 900;
    } else {
      size_t idx = (size_t)((now - playStart) * (REC_RATE * VPITCH[voiceMode]) / 1000.0f);
      long s = 0; int n = 0;
      for (size_t i = idx; i < idx + 200 && i < recLen; i++) { s += abs(recBuf[i]); n++; }
      talkAmp = n ? s / n : 0;
    }
  }
}

// =====================================================
//                    المايك (مستوى الصوت)
// =====================================================
static int16_t micBuf[REC_CHUNK];
int soundLevel = 0;
float noiseFloor = 400;

void onLoud() {
  if (isSleeping()) { wakeUp(); return; }
  lastInteract = millis();
  setMood(M_SURPRISED, 1500);
  playSnd(SND_SCARED);
}

void micTick() {
  if (!micOn || recState != R_IDLE) return;
  if (!M5.Mic.record(micBuf, REC_CHUNK, REC_RATE)) return;
  long sum = 0;
  for (int i = 0; i < REC_CHUNK; i++) sum += micBuf[i];
  int mean = sum / REC_CHUNK;
  long dev = 0;
  for (int i = 0; i < REC_CHUNK; i++) dev += abs(micBuf[i] - mean);
  soundLevel = dev / REC_CHUNK;
  unsigned long now = millis();
  if (now < micIgnoreUntil) return;

  // تقليد تلقائي
  if (autoMimic && !isSleeping() && now > mimicCooldown && soundLevel > VOICE_TH) {
    startRec(false);
    return;
  }
  // رقص على الإيقاع
  if (danceOn) {
    if (soundLevel > avgLvl * 1.7f && soundLevel > 500 && now - lastBeat > 180) {
      bounce = 12; lastBeat = now; beatCount++;
    }
    avgLvl = avgLvl * 0.95f + soundLevel * 0.05f;
  } else if (micReact && !autoMimic && soundLevel > LOUD_MIN && soundLevel > noiseFloor * 4) {
    onLoud();
    micIgnoreUntil = now + 2500;
  }
  noiseFloor = noiseFloor * 0.98f + soundLevel * 0.02f;
}

// =====================================================
//                    حساس الحركة والاتزان
// =====================================================
float ax = 0, ay = 0, az = 1;
int shakeHits = 0;
unsigned long shakeWin = 0, ffStart = 0, ffCool = 0, tapBlock = 0;

void rollDice();

void onTap() {
  lastInteract = millis();
  if (isSleeping()) { wakeUp(); return; }
  if (happy > 50) { setMood(M_LAUGH, 1300); playSnd(SND_LAUGH); happy += 2; }
  else            { setMood(M_ANGRY, 1000); playSnd(SND_OUCH); }
  clampStats();
}

void imuTick() {
  if (!M5.Imu.isEnabled()) return;
  M5.Imu.update();
  M5.Imu.getAccel(&ax, &ay, &az);
  unsigned long now = millis();

  float mag = sqrtf(ax * ax + ay * ay + az * az);
  float dev = fabsf(mag - 1.0f);

  // سقوط حر
  if (mag < 0.3f) {
    if (!ffStart) ffStart = now;
    else if (now - ffStart > 70 && now > ffCool && motionReact) {
      ffCool = now + 3000;
      if (isSleeping()) { baseMood = M_NORMAL; M5.Display.setBrightness(brightness); }
      setMood(M_SCARED, 2500); playSnd(SND_AAH);
      lastInteract = now;
    }
  } else ffStart = 0;

  // هز / نقرة
  if (dev > SHAKE_G) {
    if (now - shakeWin > 700) { shakeWin = now; shakeHits = 0; }
    shakeHits++;
    if (shakeHits >= 4 && motionReact) {
      shakeHits = 0; shakeWin = 0; tapBlock = now + 1500;
      lastInteract = now;
      if (screen == SC_DICE) rollDice();
      else {
        if (isSleeping()) { baseMood = M_NORMAL; M5.Display.setBrightness(brightness); }
        setMood(M_DIZZY, 3000); playSnd(SND_DIZZY);
        happy -= 2; clampStats();
      }
    }
  } else if (dev > 0.35f && motionReact) {
    if (isSleeping()) wakeUp(); else lastInteract = now;
  }
  if (shakeHits > 0 && shakeHits < 4 && now - shakeWin > 700) {
    if (shakeHits <= 2 && now > tapBlock && motionReact && screen == SC_EYES) onTap();
    shakeHits = 0;
  }

  // ميلان = النظرة
  float tx = TILT_SWAP ? ay : ax;
  float ty = TILT_SWAP ? ax : ay;
  if (motionReact) {
    imuLX = constrain(-tx * TILT_X_SIGN * 34.0f, -24.0f, 24.0f);
    imuLY = constrain( ty * TILT_Y_SIGN * 24.0f, -16.0f, 16.0f);
  } else { imuLX = 0; imuLY = 0; }
}

// =====================================================
//                    البطارية
// =====================================================
int batLevel() { return M5.Power.getBatteryLevel(); }
bool charging() { return (int)M5.Power.isCharging() == 1; }

// =====================================================
//                    الرسم
// =====================================================
void eyeBox(int cx, int cy, int w, int h, uint16_t c) {
  if (h < 2) h = 2;
  int r = min(16, min(w, h) / 2);
  canvas.fillRoundRect(cx - w / 2, cy - h / 2, w, h, r, c);
}
void happyArc(int cx, int cy, int w, int h) {
  eyeBox(cx, cy, w, h, C_EYE);
  canvas.fillRect(cx - w / 2 - 4, cy + 4, w + 8, h, C_BG);
}
void cheek(int cx, int cy, int i) {
  canvas.fillEllipse(cx + (i == 0 ? -8 : 8), cy + 34, 14, 6, C_PINK);
}
void lidAngry(int cx, int cy, int w, int h, int i) {
  int x = cx - w / 2, y = cy - h / 2;
  if (i == 0) canvas.fillTriangle(x - 1, y - 1, x + w + 1, y - 1, x + w + 1, y + h / 2, C_BG);
  else        canvas.fillTriangle(x - 1, y - 1, x + w + 1, y - 1, x - 1,     y + h / 2, C_BG);
}
void lidSad(int cx, int cy, int w, int h, int i) {
  int x = cx - w / 2, y = cy - h / 2;
  if (i == 0) canvas.fillTriangle(x - 1, y - 1, x + w + 1, y - 1, x - 1,     y + h / 2, C_BG);
  else        canvas.fillTriangle(x - 1, y - 1, x + w + 1, y - 1, x + w + 1, y + h / 2, C_BG);
}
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
void drawMouth(int open) {
  int mw = 34, y = H - 20;
  if (open < 5) canvas.fillRoundRect(W / 2 - mw / 2, y - 2, mw, 4, 2, C_PINK);
  else {
    canvas.fillRoundRect(W / 2 - mw / 2, y - open / 2, mw, open, min(open / 2, 10), C_PINK);
    if (open > 10) canvas.fillRoundRect(W / 2 - mw / 2 + 6, y - open / 2 + 4, mw - 12, open - 8, 4, C_RED);
  }
}
void drawDrop(int x, int y, int r, uint16_t c) {
  canvas.fillCircle(x, y, r, c);
  canvas.fillTriangle(x - r, y, x + r, y, x, y - r * 2 - 2, c);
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
void drawToast() {
  if (millis() > toastUntil) return;
  canvas.setTextSize(2);
  int tw = canvas.textWidth(toast);
  canvas.fillRoundRect(W / 2 - tw / 2 - 6, 2, tw + 12, 20, 6, C_DIM);
  canvas.setTextColor(TFT_WHITE);
  canvas.drawString(toast, W / 2 - tw / 2, 4);
}

void drawEyes() {
  unsigned long now = millis();
  canvas.fillScreen(C_BG);

  bool hasMouth = (mood == M_TALK || mood == M_EAT || mood == M_YAWN || mood == M_LAUGH);
  float prog = (float)(now - moodStart) / (float)moodDur;
  if (prog > 1) prog = 1;

  int w = 52, h = 60;
  int cy = H / 2 + (int)lookY - (int)bounce - (hasMouth ? 14 : 0);
  int eh = max(4, (int)(h * openness));

  for (int i = 0; i < 2; i++) {
    int cx = (i == 0 ? 70 : 170) + (int)lookX;
    switch (mood) {
      case M_LOVE: drawHeart(cx, cy, 15 + (int)((now / 150) % 2) * 2, C_RED); break;
      case M_DIZZY: drawSpiral(cx, cy, i == 0 ? 1 : -1); break;
      case M_SURPRISED: canvas.fillCircle(cx, cy, 30, C_EYE); break;
      case M_SCARED: {
        int jx = random(-2, 3), jy = random(-2, 3);
        canvas.fillCircle(cx + jx, cy + jy, 18, C_EYE);
        if (i == 1) drawDrop(cx + 34, cy - 18 + (int)((now / 40) % 10), 5, C_TEAR);
      } break;
      case M_SLEEPY: eyeBox(cx, cy, w, 10, C_EYE); break;
      case M_SLEEP:  eyeBox(cx, cy, w, 6, C_DIM); break;
      case M_HAPPY:  happyArc(cx, cy, w, eh); cheek(cx, cy, i); break;
      case M_EAT:    happyArc(cx, cy, w, 50); cheek(cx, cy, i); break;
      case M_LAUGH:  happyArc(cx, cy, w, 50); cheek(cx, cy, i); break;
      case M_DANCE: {
        int tilt = ((beatCount + i) % 2) ? 6 : -6;
        happyArc(cx, cy + tilt, w, 50); cheek(cx, cy + tilt, i);
      } break;
      case M_ANGRY: eyeBox(cx, cy, w, eh, C_EYE); if (eh > 16) lidAngry(cx, cy, w, eh, i); break;
      case M_SAD:   eyeBox(cx, cy, w, eh, C_EYE); if (eh > 16) lidSad(cx, cy, w, eh, i); break;
      case M_CRY: {
        eyeBox(cx, cy, w, eh, C_EYE); if (eh > 16) lidSad(cx, cy, w, eh, i);
        int ty = cy + 26 + (int)((now / 12 + i * 25) % 40);
        drawDrop(cx + (i == 0 ? -20 : 20), ty, 4, C_TEAR);
      } break;
      case M_WINK:
        if (i == 0) eyeBox(cx, cy, w, eh, C_EYE);
        else { happyArc(cx, cy, w, 24); cheek(cx, cy, i); }
        break;
      case M_CURIOUS:
        if (i == 0) eyeBox(cx, cy + 4, w, (int)(eh * 0.55f), C_EYE);
        else        eyeBox(cx, cy - 2, w + 8, eh + 8, C_EYE);
        break;
      case M_YAWN: eyeBox(cx, cy, w, 12, C_EYE); break;
      case M_BORED: {
        int bx = cx + 10, by = cy - 4;
        eyeBox(bx, by, w, eh, C_EYE);
        canvas.fillRect(bx - w / 2 - 2, by - eh / 2 - 2, w + 4, eh / 2 + 2, C_BG);
      } break;
      case M_LISTEN: eyeBox(cx, cy, w + 4, max(4, (int)(64 * openness)), C_EYE); break;
      default: eyeBox(cx, cy, w, eh, C_EYE); break;   // NORMAL / TALK
    }
  }

  // الفم
  if (mood == M_TALK)  drawMouth(constrain(talkAmp / 120, 0, 26));
  if (mood == M_EAT)   drawMouth(((now / 120) % 2) ? 20 : 3);
  if (mood == M_YAWN)  drawMouth((int)(26 * sinf(PI * prog)));
  if (mood == M_LAUGH) drawMouth(14 + (int)(6 * sinf(now / 70.0f)));

  // إضافات
  if (mood == M_SLEEP) {
    int t = (now / 60) % 60;
    canvas.setTextColor(C_DIM);
    canvas.setTextSize(2); canvas.drawString("z", 196, 40 - t / 3);
    canvas.setTextSize(3); canvas.drawString("Z", 212, 22 - t / 4);
  }
  if (mood == M_CURIOUS) { canvas.setTextColor(C_YEL); canvas.setTextSize(3); canvas.drawString("?", 214, 6); }
  if (mood == M_LISTEN) {
    if ((now / 300) % 2) canvas.fillCircle(12, 12, 6, C_RED);
    int bars = constrain(talkAmp / 150, 0, 8);
    for (int b = 0; b < bars; b++) canvas.fillRect(W - 12, H - 10 - b * 12, 8, 9, C_EYE);
  }
  drawBattery();
  drawToast();
  canvas.pushSprite(0, 0);
}

void drawBar(int y, const char* label, float v, uint16_t c) {
  canvas.setTextSize(1);
  canvas.setTextColor(TFT_WHITE);
  canvas.drawString(label, 8, y + 3);
  canvas.drawRoundRect(70, y, 160, 14, 4, C_DIM);
  canvas.fillRoundRect(72, y + 2, (int)(156 * v / 100.0f), 10, 3, c);
}

void drawStats() {
  canvas.fillScreen(C_BG);
  canvas.setTextColor(C_EYE);
  canvas.setTextSize(2);
  canvas.drawString("HOOTY", 8, 4);
  canvas.setTextSize(1);
  canvas.setTextColor(C_DIM);
  canvas.setCursor(100, 10);
  canvas.printf("age %lum  mood:%s", ageMin, moodName[mood]);
  drawBar(32, "Happy",  happy,  C_PINK);
  drawBar(56, "Energy", energy, C_YEL);
  drawBar(80, "Food",   full,   C_EYE);
  canvas.setTextColor(C_DIM);
  canvas.drawString("A:back  2xA:feed  B:next", 8, 112);
  drawToast();
  canvas.pushSprite(0, 0);
}

void drawPips(int cx, int cy, int v) {
  int d = 26, r = 8;
  uint16_t c = TFT_BLACK;
  if (v % 2 == 1) canvas.fillCircle(cx, cy, r, c);
  if (v >= 2) { canvas.fillCircle(cx - d, cy - d, r, c); canvas.fillCircle(cx + d, cy + d, r, c); }
  if (v >= 4) { canvas.fillCircle(cx + d, cy - d, r, c); canvas.fillCircle(cx - d, cy + d, r, c); }
  if (v == 6) { canvas.fillCircle(cx - d, cy, r, c); canvas.fillCircle(cx + d, cy, r, c); }
}

void rollDice() {
  diceUntil = millis() + 900;
  diceNextFace = 0;
  playSnd(SND_DICE);
  happy += 4; clampStats();
}

void drawDice() {
  unsigned long now = millis();
  canvas.fillScreen(C_BG);
  bool rolling = now < diceUntil;
  if (rolling && now > diceNextFace) { diceVal = random(1, 7); diceNextFace = now + 80; }
  int jx = rolling ? random(-4, 5) : 0, jy = rolling ? random(-4, 5) : 0;
  int cx = W / 2 + jx, cy = H / 2 + jy;
  canvas.fillRoundRect(cx - 45, cy - 45, 90, 90, 14, TFT_WHITE);
  drawPips(cx, cy, diceVal);
  canvas.setTextColor(C_DIM);
  canvas.setTextSize(1);
  canvas.drawString("shake / A", 6, 6);
  drawToast();
  canvas.pushSprite(0, 0);
}

void drawInfoScreen() {
  canvas.fillScreen(C_BG);
  canvas.setTextColor(C_EYE);
  canvas.setTextSize(2);
  canvas.drawString("HOOTY Pocket 2", 6, 4);
  canvas.setTextSize(1);
  canvas.setTextColor(TFT_WHITE);
  canvas.setCursor(6, 28);
  canvas.printf("Battery: %d%% %s\n", batLevel(), charging() ? "(charging)" : "");
  canvas.setCursor(6, 40);
  canvas.printf("WiFi: %s  %s\n", AP_SSID, WiFi.softAPIP().toString().c_str());
  canvas.setCursor(6, 52);
  canvas.printf("Clients: %d   BLE: %s\n", WiFi.softAPgetStationNum(), bleConnected ? "connected" : "waiting");
  canvas.setCursor(6, 64);
  canvas.printf("Voice: %s  Mimic: %s  Rec: %.1fs\n", voiceName[voiceMode], autoMimic ? "ON" : "off", recMax / (float)REC_RATE);
  canvas.setCursor(6, 76);
  canvas.printf("Accel: %.2f %.2f %.2f\n", ax, ay, az);
  canvas.setCursor(6, 88);
  canvas.printf("Heap: %u   PSRAM: %u\n", ESP.getFreeHeap(), ESP.getFreePsram());
  canvas.setCursor(6, 102);
  canvas.print("Sound:");
  int bar = constrain(soundLevel / 40, 0, 170);
  canvas.drawRect(50, 101, 172, 10, C_DIM);
  canvas.fillRect(51, 102, bar, 8, soundLevel > LOUD_MIN ? C_RED : C_EYE);
  canvas.setTextColor(C_DIM);
  canvas.drawString("A: back   B: next", 6, 120);
  canvas.pushSprite(0, 0);
}

// =====================================================
//                    البلوتوث
// =====================================================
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

// =====================================================
//                    الأوامر
// =====================================================
void doCmd(String a) {
  a.trim(); a.toLowerCase();
  if (a == "sleep") { goSleep(); return; }
  if (a == "wake")  { wakeUp(); return; }
  if (a == "screen") { screen = (Screen)((screen + 1) % 4); return; }
  if (a == "stats")  { screen = SC_STATS; return; }
  if (a == "info")   { screen = (screen == SC_INFO) ? SC_EYES : SC_INFO; return; }
  if (a == "eyes")   { screen = SC_EYES; return; }
  if (a == "rec")    { screen = SC_EYES; startRec(false); return; }
  if (a == "replay") { if (recState == R_IDLE && recLen > 0) playVoice(); return; }
  if (a == "mimic")  { autoMimic = !autoMimic; danceOn = false; showToast(autoMimic ? "MIMIC ON" : "MIMIC OFF"); return; }
  if (a == "vnext")  { voiceMode = (VoiceMode)((voiceMode + 1) % 5); showToast(voiceName[voiceMode]); saveState(); return; }
  if (a.startsWith("voice:")) {
    String v = a.substring(6);
    for (int i = 0; i < 5; i++) if (v == voiceName[i]) { voiceMode = (VoiceMode)i; showToast(voiceName[i]); saveState(); }
    return;
  }

  if (isSleeping()) { baseMood = M_NORMAL; M5.Display.setBrightness(brightness); }
  lastInteract = millis();
  if (a != "dice") screen = SC_EYES;

  if      (a == "normal")    setMood(M_NORMAL, 0);
  else if (a == "happy")     { setMood(M_HAPPY, 0);  playSnd(SND_HAPPY); }
  else if (a == "sad")       { setMood(M_SAD, 0);    playSnd(SND_SAD); }
  else if (a == "angry")     { setMood(M_ANGRY, 0);  playSnd(SND_BEEP); }
  else if (a == "sleepy")    setMood(M_SLEEPY, 0);
  else if (a == "surprised") { setMood(M_SURPRISED, 2000); playSnd(SND_SCARED); }
  else if (a == "dizzy")     { setMood(M_DIZZY, 3000); playSnd(SND_DIZZY); }
  else if (a == "love")      { setMood(M_LOVE, 4000); playSnd(SND_LOVE); happy += 5; }
  else if (a == "pet")       { setMood(M_HAPPY, 2500); playSnd(SND_GIGGLE); happy += 8; }
  else if (a == "wink")      { setMood(M_WINK, 1200); playSnd(SND_WINK); }
  else if (a == "laugh")     { setMood(M_LAUGH, 2000); playSnd(SND_LAUGH); happy += 3; }
  else if (a == "cry")       { setMood(M_CRY, 3500); playSnd(SND_CRY); }
  else if (a == "curious")   { setMood(M_CURIOUS, 2500); playSnd(SND_HMM); }
  else if (a == "scared")    { setMood(M_SCARED, 2500); playSnd(SND_AAH); }
  else if (a == "yawn")      { setMood(M_YAWN, 2000); playSnd(SND_YAWN); }
  else if (a == "bored")     { setMood(M_BORED, 3000); }
  else if (a == "sneeze")    { setMood(M_SLEEPY, 500); queueMood(M_SURPRISED, 700); playSnd(SND_SNEEZE); }
  else if (a == "feed")      {
    if (full > 95) { setMood(M_ANGRY, 1200); playSnd(SND_OUCH); showToast("I'M FULL!"); }
    else { setMood(M_EAT, 2200); queueMood(M_LOVE, 1500); playSnd(SND_NOM); full += 25; happy += 4; }
  }
  else if (a == "dance")     { danceOn = !danceOn; autoMimic = false; if (danceOn) setMood(M_DANCE, 0); else setMood(M_NORMAL, 0); showToast(danceOn ? "DANCE!" : "STOP"); }
  else if (a == "dice")      { screen = SC_DICE; rollDice(); }
  else if (a == "hum")       { setMood(M_HAPPY, 1800); playSnd(SND_HUM); }
  else if (a == "beep")      playSnd(SND_BEEP);
  else if (a == "giggle")    playSnd(SND_GIGGLE);
  else if (a == "left")      { rndLX = -22; nextIdleLook = millis() + 3000; }
  else if (a == "right")     { rndLX = 22;  nextIdleLook = millis() + 3000; }
  else if (a == "up")        { rndLY = -14; nextIdleLook = millis() + 3000; }
  else if (a == "down")      { rndLY = 14;  nextIdleLook = millis() + 3000; }
  clampStats();
}

// تصرفات عشوائية لما يكون فاضي
void idleBehavior() {
  unsigned long now = millis();
  if (now < nextIdleAct) return;
  nextIdleAct = now + random(10000, 25000);
  if (isSleeping() || moodUntil || danceOn || recState != R_IDLE || screen != SC_EYES) return;
  if (full < 20 && random(2)) { setMood(M_SAD, 2500); playSnd(SND_SAD); showToast("HUNGRY..."); return; }
  if (energy < 30 && random(2)) { setMood(M_YAWN, 2000); playSnd(SND_YAWN); return; }
  int r = random(100);
  unsigned long idle = now - lastInteract;
  if (r < 20)       { setMood(M_WINK, 1000); }
  else if (r < 38)  { setMood(M_CURIOUS, 2200); playSnd(SND_HMM); }
  else if (r < 52 && idle > 20000) { setMood(M_BORED, 3000); }
  else if (r < 64)  { setMood(M_HAPPY, 1800); playSnd(SND_HUM); }
  else if (r < 72)  { setMood(M_SLEEPY, 500); queueMood(M_SURPRISED, 700); playSnd(SND_SNEEZE); }
  else if (r < 80)  { setMood(M_YAWN, 2000); playSnd(SND_YAWN); }
  else if (r < 86 && happy > 70) { setMood(M_LOVE, 2000); }
  // الباقي: ولا شي، بس يتلفت
}

void statsTick() {
  unsigned long now = millis();
  if (now - lastAgeTick >= 60000) { lastAgeTick = now; ageMin++; }
  if (now - lastStat < 10000) return;
  lastStat = now;
  if (isSleeping()) energy += 1.2f; else energy -= 0.12f;
  full  -= 0.15f;
  happy -= 0.10f;
  if (full < 25) happy -= 0.15f;
  clampStats();
  if (now - lastSave > 300000) { lastSave = now; saveState(); }
}

// =====================================================
//                    صفحة الويب
// =====================================================
const char PAGE[] = R"HTML(
<!DOCTYPE html><html dir="rtl"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>HOOTY Pocket 2</title><style>
body{background:#0d0d0d;color:#eee;font-family:sans-serif;text-align:center;margin:0;padding:12px}
h1{color:#00dcff;margin:6px}h3{margin:18px 0 6px;color:#999}
.g{display:grid;grid-template-columns:repeat(3,1fr);gap:8px;max-width:440px;margin:auto}
.g4{grid-template-columns:repeat(4,1fr)}
button{background:#1c1c1c;color:#fff;border:1px solid #333;border-radius:12px;padding:12px 2px;font-size:14px}
button:active,button.on{background:#00dcff;color:#000}
.big{grid-column:span 3;font-size:17px;padding:16px;background:#003a44;border-color:#00dcff}
.st{background:#161616;border-radius:12px;padding:10px;max-width:440px;margin:8px auto;font-size:14px;line-height:1.7;text-align:right}
.bar{height:9px;background:#222;border-radius:5px;overflow:hidden;margin:2px 0 6px}.bar i{display:block;height:100%}
.row{display:flex;justify-content:space-between;align-items:center;max-width:440px;margin:6px auto;padding:0 6px}
input[type=range]{width:55%}
</style></head><body>
<h1>🦉 HOOTY Pocket 2</h1>
<div class="st" id="st">...</div>

<h3>🎙️ تقليد الصوت</h3><div class="g">
<button class="big" onclick="c('rec')">🎙️ احچي وهو يقلدك</button>
<button onclick="c('replay')">🔁 عيدها</button><button id="bm" onclick="c('mimic')">🦜 تقليد تلقائي</button><button onclick="c('vnext')">🔀 غيّر الصوت</button>
</div><div class="g g4" style="margin-top:8px">
<button id="v0" onclick="c('voice:chipmunk')">🐿️ سنجاب</button><button id="v1" onclick="c('voice:normal')">🙂 عادي</button>
<button id="v2" onclick="c('voice:deep')">🐻 خشن</button><button id="v3" onclick="c('voice:robot')">🤖 روبوت</button>
<button id="v4" onclick="c('voice:reverse')" style="grid-column:span 4">⏪ بالمقلوب</button></div>

<h3>🍔 العناية</h3><div class="g">
<button onclick="c('feed')">🍔 أكّله</button><button onclick="c('pet')">🤗 دلّعه</button><button onclick="c('dice')">🎲 نرد</button>
<button id="bd" onclick="c('dance')">💃 رقص</button><button onclick="c('sleep')">😴 نام</button><button onclick="c('wake')">☀️ اصحى</button></div>

<h3>😀 المزاج</h3><div class="g">
<button onclick="c('happy')">😊 فرحان</button><button onclick="c('sad')">😢 زعلان</button><button onclick="c('angry')">😠 معصب</button>
<button onclick="c('love')">😍 حب</button><button onclick="c('surprised')">😮 مستغرب</button><button onclick="c('normal')">😐 عادي</button></div>

<h3>🎭 حركات</h3><div class="g">
<button onclick="c('wink')">😉 غمزة</button><button onclick="c('laugh')">😆 ضحك</button><button onclick="c('cry')">😭 بچي</button>
<button onclick="c('curious')">🤔 فضولي</button><button onclick="c('scared')">😱 خايف</button><button onclick="c('yawn')">🥱 تثاوب</button>
<button onclick="c('sneeze')">🤧 عطسة</button><button onclick="c('bored')">🙄 ضجران</button><button onclick="c('dizzy')">😵 دايخ</button></div>

<h3>👀 النظرة والشاشة</h3><div class="g">
<button onclick="c('left')">⬅️</button><button onclick="c('up')">⬆️</button><button onclick="c('right')">➡️</button>
<button onclick="c('stats')">📊 حالته</button><button onclick="c('down')">⬇️</button><button onclick="c('info')">ℹ️ معلومات</button></div>

<h3>🔔 أصوات</h3><div class="g">
<button onclick="c('beep')">🔔 بيب</button><button onclick="c('giggle')">😆 ضحكة</button><button onclick="c('hum')">🎵 دندنة</button></div>

<h3>⚙️ الإعدادات</h3>
<div class="row"><span>☀️ السطوع</span><input type="range" min="10" max="255" id="bri" onchange="s('bri',this.value)"></div>
<div class="row"><span>🔊 الصوت</span><input type="range" min="0" max="255" id="vol" onchange="s('vol',this.value)"></div>
<div class="row"><span>🔈 الأصوات</span><input type="checkbox" id="snd" onchange="s('snd',this.checked?1:0)"></div>
<div class="row"><span>🎤 يتفاعل ويا الصوت</span><input type="checkbox" id="mic" onchange="s('mic',this.checked?1:0)"></div>
<div class="row"><span>📳 يتفاعل ويا الحركة</span><input type="checkbox" id="mot" onchange="s('mot',this.checked?1:0)"></div>
<div class="row"><span>😴 ينام تلقائي</span><input type="checkbox" id="slp" onchange="s('slp',this.checked?1:0)"></div>
<script>
function c(a){fetch('/c?a='+encodeURIComponent(a)).then(up)}
function s(k,v){fetch('/set?'+k+'='+v)}
function b(n,v,col){return n+' '+Math.round(v)+'%<div class="bar"><i style="width:'+v+'%;background:'+col+'"></i></div>'}
let first=true;
async function up(){try{
 let j=await (await fetch('/s')).json();
 let rs=['','🔴 يسمع...','⏳','🗣️ يحچي...'][j.rs];
 document.getElementById('st').innerHTML=
 '🙂 <b>'+j.mood+'</b> '+rs+' &nbsp; 🔋 '+j.bat+'%'+(j.chg?'⚡':'')+' &nbsp; 🔵 '+(j.ble?'متصل':'—')+' &nbsp; 🕒 '+j.age+' دقيقة<br>'+
 b('😊 السعادة',j.hap,'#ff5a96')+b('⚡ الطاقة',j.ene,'#ffd23c')+b('🍔 الشبع',j.ful,'#00dcff')+
 '🎤 الصوت<div class="bar"><i style="width:'+Math.min(100,j.snd/40)+'%;background:#00dcff"></i></div>';
 for(let i=0;i<5;i++)document.getElementById('v'+i).className=(j.vm==i?'on':'');
 bm.className=j.am?'on':''; bd.className=j.dn?'on':'';
 if(first){first=false;bri.value=j.bri;vol.value=j.vol;snd.checked=j.so;mic.checked=j.mr;mot.checked=j.mo;slp.checked=j.as;}
}catch(e){}}
setInterval(up,1000);up();
</script></body></html>)HTML";

void handleRoot() { server.send(200, "text/html", PAGE); }
void handleCmd()  { doCmd(server.arg("a")); server.send(200, "text/plain", "ok"); }

void handleStatus() {
  char js[420];
  snprintf(js, sizeof(js),
    "{\"mood\":\"%s\",\"bat\":%d,\"chg\":%d,\"ble\":%d,\"snd\":%d,\"bri\":%d,\"vol\":%d,"
    "\"so\":%d,\"mr\":%d,\"mo\":%d,\"as\":%d,\"hap\":%.0f,\"ene\":%.0f,\"ful\":%.0f,"
    "\"vm\":%d,\"am\":%d,\"dn\":%d,\"rs\":%d,\"sc\":%d,\"age\":%lu}",
    moodName[mood], batLevel(), charging() ? 1 : 0, bleConnected ? 1 : 0, soundLevel, brightness, volume,
    soundOn, micReact, motionReact, autoSleep, happy, energy, full,
    (int)voiceMode, autoMimic, danceOn, (int)recState, (int)screen, ageMin);
  server.send(200, "application/json", js);
}

void handleSet() {
  if (server.hasArg("bri")) { brightness = constrain(server.arg("bri").toInt(), 10, 255); if (!isSleeping()) M5.Display.setBrightness(brightness); }
  if (server.hasArg("vol")) { volume = constrain(server.arg("vol").toInt(), 0, 255); M5.Speaker.setVolume(volume); }
  if (server.hasArg("snd")) soundOn = server.arg("snd").toInt();
  if (server.hasArg("mic")) micReact = server.arg("mic").toInt();
  if (server.hasArg("mot")) motionReact = server.arg("mot").toInt();
  if (server.hasArg("slp")) autoSleep = server.arg("slp").toInt();
  saveState();
  server.send(200, "text/plain", "ok");
}

// =====================================================
//                    setup
// =====================================================
void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);
  prefs.begin("hooty", false);
  loadState();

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
  C_TEAR = canvas.color565(90, 160, 255);
  C_YEL  = canvas.color565(255, 210, 60);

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
  allocRec();

  M5.Speaker.end(); M5.Mic.end();
  spkOn = false; micOn = false;

  randomSeed(esp_random());
  lastInteract = millis();
  delay(500);
  setMood(M_HAPPY, 1800);
  playSnd(SND_HELLO);
}

// =====================================================
//                    loop
// =====================================================
void loop() {
  M5.update();
  server.handleClient();
  unsigned long now = millis();

  // ---- زر A ----
  if (M5.BtnA.wasHold() && screen == SC_EYES) { startRec(true); showToast("TALK..."); }
  if (M5.BtnA.wasReleased() && recState == R_REC && recManual) recState = R_FINISH;
  if (M5.BtnA.wasSingleClicked()) {
    if (screen == SC_DICE) rollDice();
    else if (screen != SC_EYES) screen = SC_EYES;
    else if (isSleeping()) wakeUp();
    else doCmd("pet");
  }
  if (M5.BtnA.wasDoubleClicked()) doCmd("feed");

  // ---- زر B ----
  if (M5.BtnB.wasSingleClicked()) { screen = (Screen)((screen + 1) % 4); playSnd(SND_CLICK); lastInteract = now; }
  if (M5.BtnB.wasDoubleClicked()) doCmd("vnext");
  if (M5.BtnB.wasHold()) { if (isSleeping()) wakeUp(); else goSleep(); }

  // ---- البلوتوث ----
  if (blePending) { blePending = false; doCmd(String(bleCmd)); }
  if (bleRestartAdv) { bleRestartAdv = false; delay(200); BLEDevice::startAdvertising(); }
  if (bleConnected && now - lastNotify > 2000) {
    lastNotify = now;
    char msg[80];
    snprintf(msg, sizeof(msg), "mood:%s hap:%.0f ene:%.0f food:%.0f bat:%d", moodName[mood], happy, energy, full, batLevel());
    bleNotify(msg);
  }

  // ---- الحساسات ----
  soundTick();
  recTick();
  micTick();
  imuTick();
  statsTick();

  // ---- المزاج المؤقت ----
  if (moodUntil && now > moodUntil && recState == R_IDLE) {
    moodUntil = 0;
    if (qHas) { qHas = false; setMood(qMood, qDur); }
    else mood = baseMood;
  }
  if (danceOn && !moodUntil && recState == R_IDLE) mood = M_DANCE;

  // ---- النوم التلقائي ----
  if (autoSleep && !moodUntil && !danceOn && recState == R_IDLE) {
    unsigned long idle = now - lastInteract;
    unsigned long sleepAfter = energy < 15 ? SLEEP_AFTER / 2 : SLEEP_AFTER;
    if (idle > sleepAfter && baseMood != M_SLEEP) goSleep();
    else if (idle > SLEEPY_AFTER && baseMood == M_NORMAL) { baseMood = M_SLEEPY; mood = M_SLEEPY; }
  }

  idleBehavior();

  // ---- نظرات عشوائية ----
  if (!isSleeping() && now > nextIdleLook) {
    nextIdleLook = now + random(2000, 5000);
    rndLX = random(-12, 13);
    rndLY = random(-6, 7);
  }

  // ---- الرمش ----
  if (!blinking && now > nextBlink && !isSleeping()) { blinking = true; blinkStart = now; }
  if (blinking) {
    unsigned long t = now - blinkStart;
    if (t < 80)       openness = 1.0f - t / 80.0f;
    else if (t < 160) openness = (t - 80) / 80.0f;
    else { openness = 1.0f; blinking = false; nextBlink = now + random(2000, 6000); }
  }

  // ---- النظرة والقفز ----
  float tX = constrain(imuLX + rndLX, -26.0f, 26.0f);
  float tY = constrain(imuLY + rndLY, -18.0f, 18.0f);
  if (isSleeping()) { tX = 0; tY = 0; }
  if (mood == M_BORED) { tX = 14; tY = -8; }
  lookX += (tX - lookX) * 0.25f;
  lookY += (tY - lookY) * 0.25f;
  if (mood == M_LAUGH) bounce = fabsf(sinf(now / 90.0f)) * 6;
  else bounce *= 0.85f;

  // ---- الرسم ----
  if (now - lastFrame >= 33) {
    lastFrame = now;
    switch (screen) {
      case SC_EYES:  drawEyes(); break;
      case SC_STATS: drawStats(); break;
      case SC_DICE:  drawDice(); break;
      case SC_INFO:  drawInfoScreen(); break;
    }
  }
}
