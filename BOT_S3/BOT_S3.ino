// HOOTY BOT v1.5 - ESP32-S3 DevKitC (N16R8) + 1.3" OLED (SH1106) + MAX9814 mic + MAX98357A amp
// BOOT button: hold = talk | 3 quick taps = setup page
// Says hello at start; talks with HOOTY (M5) in its DUO mode, found over ESP-NOW on the same WiFi
// Wiring: OLED SDA 8 / SCL 9 | MIC OUT 4 | AMP BCLK 15 / LRC 16 / DIN 7 / SD 5 (amp is off while quiet)
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <U8g2lib.h>
#include <ESP_I2S.h>
#include <esp_now.h>
#include "esp_http_client.h"
#include "esp_crt_bundle.h"

const int PIN_BTN = 0, PIN_MIC = 4, PIN_BCLK = 15, PIN_LRC = 16, PIN_DIN = 7, PIN_SD = 5;

enum Mood { NEUTRAL, HAPPY, SAD, ANGRY, SURPRISED, LOVE, SLEEPY, THINKING, LISTENING };
struct Turn { String user; String bot; };
struct BotBeacon { char magic[4]; uint8_t ip[4]; char name[40]; };   // same as in HOOTY_AI

const char* DEF_CHAT = "gemini-3.8-flash";
const char* DEF_TTS  = "gemini-3.8-flash-lite-tts";
const char* API      = "https://generativelanguage.googleapis.com/v1beta/models/";

const uint32_t RATE     = 16000;            // microphone
const uint32_t OUT_RATE = 24000;            // speaker (Azure and Gemini voices are 24 kHz)
const size_t   MAX_REC  = RATE * 8;         // 8 seconds
const size_t   RESP_CAP = 2560 * 1024;      // PSRAM
const int      TURNS    = 4;

const char* RULES =
  "احچي باللهجة العراقية، بجملة او جملتين قصار، بدون رموز او ايموجي، وبدون ما تكتب اسمك گبل الكلام. "
  "اذا ما تعرف الجواب او ما سمعت زين، گول هذا بصراحة. "
  "بحقل heard اكتب اللي سمعته بالصوت (او اتركه فارغ)، وبحقل reply جوابك، وبحقل emotion شعورك.";
const char* RULES_PC =
  "احچي باللهجة العراقية، بجملة او جملتين قصار، بدون رموز او ايموجي، وبدون ما تكتب اسمك گبل الكلام. "
  "اذا ما تعرف الجواب او ما سمعت زين، گول هذا بصراحة. بحقل reply جوابك، وبحقل emotion شعورك.";

U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
I2SClass i2s;
Preferences prefs;
WebServer server(80);
String ssid, pass, apiKey, chatModel, ttsModel, azKey, azRegion, azVoice, azPitch, olHost, olModel, botName, persona;
String apPass, apName;
bool setupMode = false;
bool screenOk = false;                      // false: no screen found, robot still works without it
int  scrSDA = 8, scrSCL = 9, scrAddr = 0;
float gain = 1.6f;                          // speaker loudness (setup page: 1..10)

int16_t* rec = nullptr;       // 22 samples kept free for the WAV header
size_t   recN = 0;
char*    resp = nullptr;
size_t   wavLen = 0;
Turn     hist[TURNS];
int      histN = 0;

volatile bool jobDone = true, speaking = false;
bool     jobOk = false, fromPC = false;
String   jobErr, jobEmo;
String   duoDialog, duoMate, duoReply, greetText;
bool     duoLast = false, nowOk = false;
Mood     jobMood = NEUTRAL, mood = NEUTRAL;
uint32_t tChat = 0, tVoice = 0, timesUntil = 0, moodUntil = 0, lastUse = 0, nextBlink = 2000;
int      lastCode = 0;

// ---------- Base64 ----------
const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

size_t b64enc(const uint8_t* in, size_t n, char* out) {
  size_t o = 0;
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = (uint32_t)in[i] << 16;
    if (i + 1 < n) v |= (uint32_t)in[i + 1] << 8;
    if (i + 2 < n) v |= in[i + 2];
    out[o++] = B64[(v >> 18) & 63];
    out[o++] = B64[(v >> 12) & 63];
    out[o++] = (i + 1 < n) ? B64[(v >> 6) & 63] : '=';
    out[o++] = (i + 2 < n) ? B64[v & 63] : '=';
  }
  return o;
}

int b64val(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

// Decodes until the closing quote; out may be the start of the same buffer
size_t b64dec(const char* in, uint8_t* out) {
  uint32_t acc = 0; int bits = 0; size_t o = 0;
  for (; *in && *in != '"'; in++) {
    int v = b64val(*in);
    if (v < 0) continue;
    acc = (acc << 6) | (uint32_t)v; bits += 6;
    if (bits >= 8) { bits -= 8; out[o++] = (acc >> bits) & 255; }
  }
  return o;
}

// ---------- WAV ----------
void put32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = v >> (8 * i); }

void wavHeader(uint8_t* h, uint32_t bytes) {
  memcpy(h, "RIFF", 4);      put32(h + 4, bytes + 36);
  memcpy(h + 8, "WAVEfmt ", 8); put32(h + 16, 16);
  put32(h + 20, 0x00010001); put32(h + 24, RATE);
  put32(h + 28, RATE * 2);   put32(h + 32, 0x00100002);
  memcpy(h + 36, "data", 4); put32(h + 40, bytes);
}

// ---------- HTTPS ----------
bool sendAll(esp_http_client_handle_t c, const char* d, size_t n) {
  while (n) {
    int w = esp_http_client_write(c, d, n > 4096 ? 4096 : n);
    if (w <= 0) return false;
    d += w; n -= w;
  }
  return true;
}


// Sends head + base64(audio) + tail; the reply goes into resp
bool postOnce(const String& model, const String& head, const uint8_t* audio, size_t audioN, const String& tail) {
  String url = String(API) + model + ":generateContent";
  esp_http_client_config_t cfg = {};
  cfg.url = url.c_str();
  cfg.method = HTTP_METHOD_POST;
  cfg.timeout_ms = 45000;
  cfg.buffer_size = 4096;
  cfg.buffer_size_tx = 2048;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;   // verifies Google's certificate
  lastCode = -1;
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  if (!c) { jobErr = "HTTP init failed"; return false; }
  esp_http_client_set_header(c, "Content-Type", "application/json");
  esp_http_client_set_header(c, "x-goog-api-key", apiKey.c_str());

  size_t total = head.length() + (audioN + 2) / 3 * 4 + tail.length();
  bool ok = esp_http_client_open(c, total) == ESP_OK;
  if (ok) ok = sendAll(c, head.c_str(), head.length());
  static char b[4096];
  for (size_t i = 0; ok && i < audioN; i += 3072) {
    size_t k = audioN - i; if (k > 3072) k = 3072;
    ok = sendAll(c, b, b64enc(audio + i, k, b));
  }
  if (ok) ok = sendAll(c, tail.c_str(), tail.length());
  if (ok) ok = esp_http_client_fetch_headers(c) >= 0;
  if (!ok) {
    jobErr = "No connection to Gemini";
    esp_http_client_cleanup(c);
    return false;
  }

  size_t n = 0; int r = 0;
  while (n < RESP_CAP - 1) {
    size_t want = RESP_CAP - 1 - n; if (want > 4096) want = 4096;
    r = esp_http_client_read(c, resp + n, want);
    if (r <= 0) break;
    n += r;
  }
  resp[n] = 0;
  int code = esp_http_client_get_status_code(c);
  lastCode = code;
  bool full = esp_http_client_is_complete_data_received(c);
  esp_http_client_cleanup(c);

  if (code != 200) {
    JsonDocument e;
    deserializeJson(e, (const char*)resp);
    String m = e["error"]["message"] | "";
    jobErr = "HTTP " + String(code) + ": " + m.substring(0, 110);
    return false;
  }
  if (r < 0 || !full) { jobErr = "Reply was cut off"; lastCode = -1; return false; }
  return true;
}

// Backup models, tried in order when the chosen one is busy (503), out of quota (429) or missing (404)
const char* CHAT_BACKUP[] = {"gemini-3.6-flash", "gemini-3.5-flash-lite"};
const char* TTS_BACKUP[]  = {"gemini-3.8-flash-tts"};

const char* THINK = ",\"thinkingConfig\":{\"thinkingLevel\":\"low\"}";

// Sends to the chosen model; on trouble waits, retries once, then moves to the next backup model
bool post(bool tts, const String& head, const uint8_t* audio, size_t audioN, const String& tail) {
  String list[3];
  int n = 0;
  list[n++] = tts ? ttsModel : chatModel;
  int nb = tts ? 1 : 2;
  for (int i = 0; i < nb; i++) {
    String m = tts ? TTS_BACKUP[i] : CHAT_BACKUP[i];
    bool dup = false;
    for (int j = 0; j < n; j++) if (list[j] == m) dup = true;
    if (!dup) list[n++] = m;
  }
  for (int m = 0; m < n; m++) {
    for (int a = 0; a < 2; a++) {
      if (postOnce(list[m], head, audio, audioN, tail)) return true;
      int c = lastCode;
      if (c == 400 && (head.indexOf(THINK) >= 0 || tail.indexOf(THINK) >= 0)) {
        String h = head, t = tail;                 // this model does not take the thinking level
        h.replace(THINK, ""); t.replace(THINK, "");
        if (postOnce(list[m], h, audio, audioN, t)) return true;
        c = lastCode;
      }
      bool busy = c < 0 || c == 500 || c == 502 || c == 503 || c == 504;
      bool nextModel = c == 429 || c == 404;
      if (!busy && !nextModel) return false;      // 400/401/403: retrying will not help
      if (nextModel) break;
      vTaskDelay(1000 / portTICK_PERIOD_MS);
    }
  }
  return false;
}

Mood toMood(const String& s) {
  if (s == "happy") return HAPPY;
  if (s == "sad") return SAD;
  if (s == "angry") return ANGRY;
  if (s == "surprised") return SURPRISED;
  if (s == "love") return LOVE;
  if (s == "sleepy") return SLEEPY;
  return NEUTRAL;
}

void remember(const String& u, const String& b) {
  if (histN == TURNS) {
    for (int i = 1; i < TURNS; i++) hist[i - 1] = hist[i];
    histN--;
  }
  hist[histN].user = u; hist[histN].bot = b; histN++;
}

String who() {
  String p = persona.length() ? persona : "روبوت مكتبي صغير مرح وفضولي، صنعه فيصل بورشة 3DCRAFT.";
  return "انت " + botName + "، " + p + " ";
}

// Gemini hears and answers in one go (fastest when the computer is not used)
bool askGeminiFull(String& reply) {
  JsonDocument d;
  d["system_instruction"]["parts"][0]["text"] = who() + RULES;
  int k = 0;
  for (int i = 0; i < histN; i++) {
    d["contents"][k]["role"] = "user";
    d["contents"][k++]["parts"][0]["text"] = hist[i].user;
    d["contents"][k]["role"] = "model";
    d["contents"][k++]["parts"][0]["text"] = hist[i].bot;
  }
  d["contents"][k]["role"] = "user";
  d["contents"][k]["parts"][0]["inline_data"]["mime_type"] = "audio/wav";
  d["contents"][k]["parts"][0]["inline_data"]["data"] = "@@AUDIO@@";
  d["generation_config"]["response_mime_type"] = "application/json";
  JsonObject s = d["generation_config"]["response_schema"].to<JsonObject>();
  s["type"] = "OBJECT";
  s["properties"]["heard"]["type"] = "STRING";
  s["properties"]["reply"]["type"] = "STRING";
  s["properties"]["emotion"]["type"] = "STRING";
  s["properties"]["emotion"]["format"] = "enum";
  const char* em[] = {"neutral", "happy", "sad", "angry", "surprised", "love", "sleepy"};
  for (int i = 0; i < 7; i++) s["properties"]["emotion"]["enum"][i] = em[i];
  s["required"][0] = "heard"; s["required"][1] = "reply"; s["required"][2] = "emotion";
  d["generation_config"]["thinkingConfig"]["thinkingLevel"] = "low";

  String body; serializeJson(d, body);
  int p = body.indexOf("@@AUDIO@@");
  uint8_t* wav = (uint8_t*)rec;
  wavHeader(wav, recN * 2);
  if (!post(false, body.substring(0, p), wav, 44 + recN * 2, body.substring(p + 9))) { jobErr = "Chat " + jobErr; return false; }

  JsonDocument r;
  if (deserializeJson(r, (const char*)resp)) { jobErr = "Bad reply"; return false; }
  String txt;
  for (JsonObject part : r["candidates"][0]["content"]["parts"].as<JsonArray>()) {
    bool thought = part["thought"] | false;
    if (!thought) txt += part["text"] | "";
  }
  JsonDocument a;
  if (txt.length() == 0 || deserializeJson(a, txt)) { jobErr = "Empty reply, try again"; return false; }
  reply = a["reply"] | "";
  String heard = a["heard"] | "";
  String emo = a["emotion"] | "neutral";
  if (reply.length() == 0) { jobErr = "Empty reply, try again"; return false; }
  jobMood = toMood(emo);
  if (heard.length()) remember(heard, reply);
  return true;
}

// ---------- Computer brain (Ollama on the home WiFi) ----------
// Plain HTTP POST to the computer; the reply goes into resp
bool postLocal(const String& url, const String& body) {
  esp_http_client_config_t cfg = {};
  cfg.url = url.c_str();
  cfg.method = HTTP_METHOD_POST;
  cfg.timeout_ms = 90000;                 // first answer loads the model: slow
  cfg.buffer_size = 4096;
  cfg.buffer_size_tx = 2048;
  lastCode = -1;
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  if (!c) { jobErr = "PC init failed"; return false; }
  esp_http_client_set_header(c, "Content-Type", "application/json");
  bool ok = esp_http_client_open(c, body.length()) == ESP_OK;
  if (ok) ok = sendAll(c, body.c_str(), body.length());
  if (ok) ok = esp_http_client_fetch_headers(c) >= 0;
  if (!ok) { jobErr = "No connection to PC"; esp_http_client_cleanup(c); return false; }
  size_t n = 0; int rd = 0;
  while (n < RESP_CAP - 1) {
    size_t want = RESP_CAP - 1 - n; if (want > 4096) want = 4096;
    rd = esp_http_client_read(c, resp + n, want);
    if (rd <= 0) break;
    n += rd;
  }
  resp[n] = 0;
  lastCode = esp_http_client_get_status_code(c);
  esp_http_client_cleanup(c);
  if (lastCode != 200) { jobErr = "PC HTTP " + String(lastCode); return false; }
  return true;
}

// Gemini only writes down what it heard (no thinking about the answer)
bool transcribe(String& heard) {
  JsonDocument d;
  d["system_instruction"]["parts"][0]["text"] =
    "اكتب الكلام اللي بالتسجيل حرفياً بنفس اللهجة. لا تجاوب ولا تضيف شي. اذا ماكو كلام واضح لا تكتب شي.";
  d["contents"][0]["role"] = "user";
  d["contents"][0]["parts"][0]["inline_data"]["mime_type"] = "audio/wav";
  d["contents"][0]["parts"][0]["inline_data"]["data"] = "@@AUDIO@@";
  d["generation_config"]["thinkingConfig"]["thinkingLevel"] = "low";
  String body; serializeJson(d, body);
  int p = body.indexOf("@@AUDIO@@");
  uint8_t* wav = (uint8_t*)rec;
  wavHeader(wav, recN * 2);
  if (!post(false, body.substring(0, p), wav, 44 + recN * 2, body.substring(p + 9))) { jobErr = "Hear " + jobErr; return false; }
  JsonDocument r;
  if (deserializeJson(r, (const char*)resp)) { jobErr = "Bad reply"; return false; }
  heard = "";
  for (JsonObject part : r["candidates"][0]["content"]["parts"].as<JsonArray>()) {
    bool thought = part["thought"] | false;
    if (!thought) heard += part["text"] | "";
  }
  heard.trim();
  return true;
}

// The computer thinks of the answer (JSON: reply + emotion).
// If the personality box is empty, no system prompt is sent, so a model made in HOOTY Studio keeps its own.
bool askPC(const String& sys, const String& user, bool useHist, String& reply, String& emo) {
  JsonDocument d;
  d["model"] = olModel;
  d["stream"] = false;
  d["keep_alive"] = "30m";
  d["options"]["num_predict"] = 100;
  int k = 0;
  if (sys.length()) {
    d["messages"][k]["role"] = "system";
    d["messages"][k++]["content"] = sys;
  }
  for (int i = 0; useHist && i < histN; i++) {
    d["messages"][k]["role"] = "user";
    d["messages"][k++]["content"] = hist[i].user;
    d["messages"][k]["role"] = "assistant";
    d["messages"][k++]["content"] = hist[i].bot;
  }
  d["messages"][k]["role"] = "user";
  d["messages"][k]["content"] = user;
  JsonObject f = d["format"].to<JsonObject>();
  f["type"] = "object";
  f["properties"]["reply"]["type"] = "string";
  f["properties"]["emotion"]["type"] = "string";
  const char* em[] = {"neutral", "happy", "sad", "angry", "surprised", "love", "sleepy"};
  for (int i = 0; i < 7; i++) f["properties"]["emotion"]["enum"][i] = em[i];
  f["required"][0] = "reply"; f["required"][1] = "emotion";
  String body; serializeJson(d, body);
  if (!postLocal("http://" + olHost + "/api/chat", body)) return false;
  JsonDocument r;
  if (deserializeJson(r, (const char*)resp)) { jobErr = "PC bad reply"; return false; }
  String txt = r["message"]["content"] | "";
  JsonDocument a;
  if (txt.length() == 0 || deserializeJson(a, txt)) { jobErr = "PC empty reply"; return false; }
  reply = a["reply"] | "";
  emo = a["emotion"] | "neutral";
  reply.trim();
  if (reply.length() == 0) { jobErr = "PC empty reply"; return false; }
  return true;
}

// Brain order: computer (if set and reachable) -> Gemini
bool askBrain(String& reply) {
  fromPC = false;
  if (olHost.length()) {
    String heard, emo;
    if (!transcribe(heard)) return false;
    if (heard.length() == 0) heard = "(ما انسمع كلام واضح)";
    if (askPC(persona.length() ? who() + RULES_PC : String(""), heard, true, reply, emo)) {
      fromPC = true;
      jobMood = toMood(emo);
      remember(heard, reply);
      return true;
    }
  }
  return askGeminiFull(reply);
}

// ---------- Talking with HOOTY (M5) ----------
// Answers the talk so far (text in, reply + emotion out): computer first, then Gemini
bool askDuo(String& reply) {
  String sys = who() + RULES_PC + " هسه تسولف ويا صاحبك " + duoMate +
               " والمستخدم يسمعكم: علّق على آخر كلام، وانطي رأيك، ولا تكرر.";
  if (duoLast) sys += " هذا آخر رد، اختم السالفة بلطافة.";
  String user = duoDialog + "\nهسه دورك يا " + botName + ".";
  fromPC = false;
  if (olHost.length() && askPC(sys, user, false, reply, jobEmo)) { fromPC = true; jobMood = toMood(jobEmo); return true; }

  JsonDocument d;
  d["system_instruction"]["parts"][0]["text"] = sys;
  d["contents"][0]["role"] = "user";
  d["contents"][0]["parts"][0]["text"] = user;
  d["generation_config"]["response_mime_type"] = "application/json";
  JsonObject s = d["generation_config"]["response_schema"].to<JsonObject>();
  s["type"] = "OBJECT";
  s["properties"]["reply"]["type"] = "STRING";
  s["properties"]["emotion"]["type"] = "STRING";
  s["properties"]["emotion"]["format"] = "enum";
  const char* em[] = {"neutral", "happy", "sad", "angry", "surprised", "love", "sleepy"};
  for (int i = 0; i < 7; i++) s["properties"]["emotion"]["enum"][i] = em[i];
  s["required"][0] = "reply"; s["required"][1] = "emotion";
  d["generation_config"]["thinkingConfig"]["thinkingLevel"] = "low";
  String body; serializeJson(d, body);
  if (!post(false, body, nullptr, 0, "")) { jobErr = "Chat " + jobErr; return false; }
  JsonDocument r;
  if (deserializeJson(r, (const char*)resp)) { jobErr = "Bad reply"; return false; }
  String txt;
  for (JsonObject part : r["candidates"][0]["content"]["parts"].as<JsonArray>()) {
    bool thought = part["thought"] | false;
    if (!thought) txt += part["text"] | "";
  }
  JsonDocument a;
  if (txt.length() == 0 || deserializeJson(a, txt)) { jobErr = "Empty reply"; return false; }
  reply = a["reply"] | "";
  jobEmo = a["emotion"] | "neutral";
  if (reply.length() == 0) { jobErr = "Empty reply"; return false; }
  jobMood = toMood(jobEmo);
  return true;
}

// Tells HOOTY "I am here" (address + name) every 3 s, so it can pass the talk to this board
const uint8_t ALL[6] = {255, 255, 255, 255, 255, 255};

void beaconBegin() {
  if (esp_now_init() != ESP_OK) return;
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, ALL, 6);
  peer.channel = 0;                            // follow the router's channel
  peer.ifidx = WIFI_IF_STA;
  nowOk = esp_now_add_peer(&peer) == ESP_OK;
}

void beaconSend() {
  static uint32_t last = 0;
  if (!nowOk || setupMode || WiFi.status() != WL_CONNECTED || millis() - last < 3000) return;
  last = millis();
  BotBeacon b = {};
  memcpy(b.magic, "BOTS", 4);
  IPAddress ip = WiFi.localIP();
  for (int i = 0; i < 4; i++) b.ip[i] = ip[i];
  strncpy(b.name, botName.c_str(), sizeof(b.name) - 1);
  esp_now_send(ALL, (const uint8_t*)&b, sizeof(b));
}

// ---------- Speaker (I2S to MAX98357A) ----------
// Mono samples -> volume -> both I2S channels (the amp plays (L+R)/2).
// Clean up to 80%, only the loudest peaks are rounded off: no crackle.
void outWrite(const int16_t* s, size_t n) {
  static int16_t buf[512];
  size_t i = 0;
  while (i < n) {
    size_t k = 0;
    while (i < n && k < 512) {
      float x = s[i++] * gain / 32767.0f;
      float a = fabsf(x);
      if (a > 0.8f) a = 0.8f + 0.2f * tanhf((a - 0.8f) / 0.2f);
      int16_t v = (int16_t)((x < 0 ? -a : a) * 32000.0f);
      buf[k++] = v; buf[k++] = v;
    }
    i2s.write((const uint8_t*)buf, k * 2);
  }
}

void outSilence(size_t n) {
  static const int16_t z[256] = {0};
  while (n) { size_t k = n > 256 ? 256 : n; outWrite(z, k); n -= k; }
}

// The amp is switched on only while talking: no hiss and no heat in the speaker when quiet
void ampOn() {
  outSilence(OUT_RATE / 50);                   // fill the buffer with silence first
  digitalWrite(PIN_SD, HIGH);
  delay(5);
}

void ampOff() {
  outSilence(OUT_RATE / 20);                   // let the last words finish
  digitalWrite(PIN_SD, LOW);
  outSilence(OUT_RATE / 50);
}

// Azure streams raw 24 kHz audio: it starts playing while the rest is still downloading
bool azureSpeak(const String& text) {
  String t = text;
  t.replace("&", "&amp;"); t.replace("<", "&lt;"); t.replace(">", "&gt;");
  String ssml = String("<speak version='1.0' xml:lang='ar-IQ'><voice name='") + azVoice +
                "'><prosody pitch='" + azPitch + "'>" + t + "</prosody></voice></speak>";
  String url = "https://" + azRegion + ".tts.speech.microsoft.com/cognitiveservices/v1";
  esp_http_client_config_t cfg = {};
  cfg.url = url.c_str();
  cfg.method = HTTP_METHOD_POST;
  cfg.timeout_ms = 20000;
  cfg.buffer_size = 4096;
  cfg.buffer_size_tx = 2048;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  esp_http_client_handle_t c = esp_http_client_init(&cfg);
  if (!c) { jobErr = "Azure init failed"; return false; }
  esp_http_client_set_header(c, "Ocp-Apim-Subscription-Key", azKey.c_str());
  esp_http_client_set_header(c, "Content-Type", "application/ssml+xml");
  esp_http_client_set_header(c, "X-Microsoft-OutputFormat", "raw-24khz-16bit-mono-pcm");
  esp_http_client_set_header(c, "User-Agent", "HOOTY-BOT");
  bool ok = esp_http_client_open(c, ssml.length()) == ESP_OK;
  if (ok) ok = sendAll(c, ssml.c_str(), ssml.length());
  if (ok) ok = esp_http_client_fetch_headers(c) >= 0;
  if (!ok) { jobErr = "No connection to Azure"; esp_http_client_cleanup(c); return false; }
  int code = esp_http_client_get_status_code(c);
  if (code != 200) { jobErr = "Azure HTTP " + String(code); esp_http_client_cleanup(c); return false; }
  static uint8_t b[4096 + 2];
  size_t have = 0, total = 0;
  ampOn();
  speaking = true;
  while (true) {
    int r = esp_http_client_read(c, (char*)b + have, 4096);
    if (r <= 0) break;
    have += r; total += r;
    size_t even = have & ~1u;
    outWrite((const int16_t*)b, even / 2);
    if (have & 1) { b[0] = b[even]; have = 1; } else have = 0;
  }
  speaking = false;
  ampOff();
  esp_http_client_cleanup(c);
  if (total < 1000) { jobErr = "Azure voice cut off"; return false; }
  return true;
}

// Gemini voice (whole WAV first, then play)
bool geminiSpeak(const String& text) {
  JsonDocument d;
  d["contents"][0]["role"] = "user";
  d["contents"][0]["parts"][0]["text"] = text;
  d["contents"][0]["parts"][0]["speech_metadata"]["style"] = "cute cheerful little robot, Iraqi Arabic accent";
  d["generationConfig"]["responseModalities"][0] = "AUDIO";
  d["generationConfig"]["speechConfig"]["voiceConfig"]["voice"] = "Leda";
  String body; serializeJson(d, body);
  if (!post(true, body, nullptr, 0, "")) { jobErr = "Voice " + jobErr; return false; }
  char* q = strstr(resp, "\"data\"");
  if (q) q = strchr(q + 6, '"');
  if (!q) { jobErr = "No voice in reply"; return false; }
  wavLen = b64dec(q + 1, (uint8_t*)resp);
  uint8_t* w = (uint8_t*)resp;
  if (wavLen < 100 || memcmp(w, "RIFF", 4) != 0) { jobErr = "Unknown voice format"; return false; }
  size_t p = 12;
  while (p + 8 < wavLen && memcmp(w + p, "data", 4) != 0) {
    uint32_t sz = w[p + 4] | w[p + 5] << 8 | w[p + 6] << 16 | (uint32_t)w[p + 7] << 24;
    p += 8 + sz;
  }
  if (p + 8 >= wavLen) { jobErr = "Unknown voice format"; return false; }
  ampOn();
  speaking = true;
  outWrite((const int16_t*)(w + p + 8), (wavLen - p - 8) / 2);
  speaking = false;
  ampOff();
  return true;
}

bool makeVoice(const String& text) {
  if (azKey.length() && azRegion.length() && azureSpeak(text)) return true;
  return geminiSpeak(text);
}

void duoTask(void*) {
  {
    String reply;
    uint32_t t0 = millis();
    jobEmo = "neutral";
    jobOk = askDuo(reply);
    tChat = millis() - t0;
    if (jobOk) {
      duoReply = reply;
      t0 = millis();
      jobOk = makeVoice(reply);
      tVoice = millis() - t0;
    }
  }
  jobDone = true;
  vTaskDelete(nullptr);
}

void greetTask(void*) {
  jobOk = makeVoice(greetText);
  jobDone = true;
  vTaskDelete(nullptr);
}

// Little happy chirp (used for hello when there is no Azure key, to save the Gemini voice quota)
void chirp() {
  static int16_t b[256];
  ampOn();
  const float notes[] = {880, 1175, 1568};
  float ph = 0;
  for (float f : notes) {
    int n = OUT_RATE / 9;
    for (int i = 0; i < n;) {
      int k = 0;
      while (i < n && k < 256) {
        ph += 6.2832f * f / OUT_RATE; if (ph > 6.2832f) ph -= 6.2832f;
        b[k++] = (int16_t)(sinf(ph) * 9000); i++;
      }
      outWrite(b, k);
    }
  }
  ampOff();
}

void aiTask(void*) {
  {
    String reply;
    uint32_t t0 = millis();
    jobOk = askBrain(reply);
    tChat = millis() - t0;
    if (jobOk) {
      t0 = millis();
      jobOk = makeVoice(reply);
      tVoice = millis() - t0;
    }
  }
  jobDone = true;
  vTaskDelete(nullptr);
}

// ---------- Face (128x64) ----------
void drawFace(Mood m, bool talking) {
  if (!screenOk) return;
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
    if (m == LISTENING) { u8g2.setDrawColor(0); u8g2.drawDisc(x, y, 5); }   // open pupils while listening
  }
  u8g2.setDrawColor(1);
  if (talking) {
    int mh = 3 + abs((int)(sinf(t / 70.0f) * 9));
    u8g2.drawBox(52, 56 - mh / 2, 24, mh);
  } else if (m == THINKING) {
    for (int i = 0; i < 3; i++) u8g2.drawDisc(54 + i * 10, 57, ((t / 250) % 3 == (uint32_t)i) ? 3 : 1);
  }
  u8g2.setFont(u8g2_font_5x7_tr);
  if (WiFi.status() == WL_CONNECTED) u8g2.drawDisc(124, 3, 2); else u8g2.drawCircle(124, 3, 2);
  if (millis() < timesUntil && tChat) {
    char s[24];
    snprintf(s, sizeof(s), "%s%.1f v%.1f", fromPC ? "pc" : "ai", tChat / 1000.0f, tVoice / 1000.0f);
    u8g2.drawStr(0, 63, s);
  }
  u8g2.sendBuffer();
}

void message(const String& title, const String& body) {
  Serial.println(title + ": " + body);
  if (!screenOk) return;
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_7x13B_tr);
  u8g2.drawStr(0, 11, title.c_str());
  u8g2.setFont(u8g2_font_5x7_tr);
  int y = 22, from = 0;
  while (from < (int)body.length() && y <= 64) {
    int nl = body.indexOf('\n', from);
    String line = body.substring(from, nl < 0 ? body.length() : nl);
    while (line.length() > 25 && y <= 64) {          // wrap long lines
      u8g2.drawStr(0, y, line.substring(0, 25).c_str());
      line = line.substring(25); y += 8;
    }
    u8g2.drawStr(0, y, line.c_str()); y += 8;
    if (nl < 0) break;
    from = nl + 1;
  }
  u8g2.sendBuffer();
}

void showError(const String& e) {
  message("Error", e);
  uint32_t t = millis();
  while (millis() - t < 6000 && digitalRead(PIN_BTN) == HIGH) delay(10);
  while (digitalRead(PIN_BTN) == LOW) delay(10);
}

// ---------- Screen finder ----------
// Tries SDA 8 / SCL 9, then the wires swapped, at address 0x3C and 0x3D
bool findScreen() {
  const int pins[2][2] = {{8, 9}, {9, 8}};
  for (int p = 0; p < 2; p++) {
    Wire.begin(pins[p][0], pins[p][1], 100000);
    for (int a = 0x3C; a <= 0x3D; a++) {
      Wire.beginTransmission(a);
      if (Wire.endTransmission() == 0) {
        scrSDA = pins[p][0]; scrSCL = pins[p][1]; scrAddr = a;
        Serial.printf("Screen found: SDA %d SCL %d addr 0x%02X\n", scrSDA, scrSCL, a);
        return true;
      }
    }
    Wire.end();
  }
  Serial.println("Screen NOT found: check VCC/GND/SDA/SCK wires");
  return false;
}

// ---------- Settings page (setup WiFi and home WiFi) ----------
const char PAGE[] = R"HTML(<!doctype html><html lang="ar" dir="rtl"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>HOOTY BOT</title>
<style>body{font-family:sans-serif;background:#0b1220;color:#eee;padding:20px;max-width:440px;margin:auto}
input,select,button{width:100%;box-sizing:border-box;padding:12px;margin:6px 0 16px;border-radius:10px;border:0;font-size:16px}
button{background:#22d3ee;font-weight:bold}h3{color:#22d3ee}</style><h2>إعداد الروبوت</h2>
<p>الحقل الفارغ يبقى على قيمته القديمة.</p><form method="post" action="/save">
<h3>الواي فاي والمفاتيح</h3>
اسم الواي فاي (2.4GHz)<input name="s" maxlength="32">
رمز الواي فاي<input name="p" type="password" maxlength="64">
مفتاح Gemini API<input name="k" type="password" autocomplete="off">
مفتاح Azure Speech<input name="ak" type="password" autocomplete="off">
منطقة Azure<input name="ar" dir="ltr" placeholder="westeurope">
<h3>الشخصية</h3>
اسم الروبوت<input name="n" placeholder="زيزو">
منو هو؟ (اتركه فارغ اذا تستخدم موديل من HOOTY Studio)<input name="ps" placeholder="روبوت مرح وفضولي، صنعه فيصل بورشة 3DCRAFT.">
صوته<select name="av"><option value="">بدون تغيير</option><option value="ar-IQ-RanaNeural">رنا (بنت عراقية)</option><option value="ar-IQ-BasselNeural">باسل (ولد عراقي)</option></select>
طبقة الصوت (مثلا +15% او -10%)<input name="ap" dir="ltr" placeholder="+10%">
علو الصوت 1-10<input name="vo" type="number" min="1" max="10" placeholder="5">
<h3>دماغ الحاسبة (اختياري)</h3>
عنوان الحاسبة (اكتب - حتى تطفيه)<input name="oh" dir="ltr" placeholder="192.168.10.64:11434">
موديل الحاسبة<input name="om" dir="ltr" placeholder="gemma3:4b">
<button>حفظ وتشغيل</button></form></html>)HTML";

void saveArg(const char* arg, const char* key) {
  String v = server.arg(arg); v.trim();
  if (v.length()) prefs.putString(key, v);
}

// Must run after WiFi is started (the network stack is not ready before)
void webBegin() {
  static bool started = false;
  if (started) return;
  started = true;
  server.on("/", HTTP_GET, []() { server.send(200, "text/html; charset=utf-8", PAGE); });
  // HOOTY (M5) sends the talk so far; this board thinks, says its turn, then answers with the text
  server.on("/duo", HTTP_POST, []() {
    if (!jobDone) { server.send(503, "application/json", "{\"ok\":false,\"error\":\"busy\"}"); return; }
    JsonDocument q;
    if (deserializeJson(q, server.arg("plain"))) { server.send(400, "application/json", "{\"ok\":false,\"error\":\"bad json\"}"); return; }
    duoDialog = q["dialog"] | "";
    duoMate = q["mate"] | "هوتي";
    duoLast = q["last"] | false;
    duoReply = "";
    jobDone = false; jobOk = false; jobErr = ""; speaking = false;
    if (xTaskCreatePinnedToCore(duoTask, "duo", 16384, nullptr, 1, nullptr, 0) != pdPASS) {
      jobDone = true;
      server.send(500, "application/json", "{\"ok\":false,\"error\":\"memory\"}");
      return;
    }
    while (!jobDone) { drawFace(speaking ? jobMood : THINKING, speaking); delay(30); }
    JsonDocument a;
    a["ok"] = jobOk; a["reply"] = duoReply; a["emotion"] = jobEmo; a["error"] = jobErr;
    String out; serializeJson(a, out);
    server.send(200, "application/json; charset=utf-8", out);
    mood = jobMood; moodUntil = millis() + 5000; timesUntil = millis() + 6000; lastUse = millis();
  });
  server.on("/save", HTTP_POST, []() {
    saveArg("s", "ssid"); saveArg("p", "pass"); saveArg("k", "key");
    saveArg("ak", "azkey"); saveArg("ar", "azreg"); saveArg("av", "azvoice"); saveArg("ap", "azpitch");
    saveArg("n", "name"); saveArg("ps", "persona"); saveArg("vo", "vol");
    saveArg("oh", "olhost"); saveArg("om", "olmodel");
    server.send(200, "text/html; charset=utf-8", "<meta charset=utf-8><h2 dir=rtl>تم الحفظ، الروبوت يشتغل هسه</h2>");
    delay(800);
    ESP.restart();
  });
  server.begin();
}

void startSetup() {
  setupMode = true;
  WiFi.disconnect();
  WiFi.mode(WIFI_AP);
  apPass = String(10000000 + esp_random() % 90000000);
  WiFi.softAP(apName.c_str(), apPass.c_str());
  webBegin();
  message("SETUP", "WiFi: " + apName + "\nPass: " + apPass + "\n\nOpen:\nhttp://192.168.4.1");
}

// ---------- Microphone (MAX9814, analog) ----------
// Records while BOOT is held; returns the length in samples
void listen() {
  drawFace(LISTENING, false);                  // no screen updates while sampling: keeps timing exact
  recN = 0;
  int16_t* a = rec + 22;
  uint32_t next = micros();
  uint32_t n = 0;
  while (digitalRead(PIN_BTN) == LOW && recN < MAX_REC) {
    while ((int32_t)(micros() - next) < 0) {}
    next += (n++ & 1) ? 63 : 62;               // 62.5 us = 16 kHz
    a[recN++] = analogRead(PIN_MIC);
  }
  if (recN < 2) return;
  long sum = 0;
  for (size_t i = 0; i < recN; i++) sum += a[i];
  int mean = sum / (long)recN;
  for (size_t i = 0; i < recN; i++) {          // 12-bit around the mic's 1.25 V offset -> 16-bit sound
    int v = (a[i] - mean) * 16;
    a[i] = v > 32767 ? 32767 : (v < -32767 ? -32767 : v);
  }
}

// Cuts the quiet start and end of the recording: less to upload, faster reply
void trimSilence() {
  int16_t* a = rec + 22;
  const size_t F = 320;                        // 20 ms frames
  size_t frames = recN / F, first = frames, last = 0;
  long sum = 0;
  for (size_t i = 0; i < recN; i++) sum += a[i];
  int mean = sum / (long)recN;
  for (size_t f = 0; f < frames; f++) {
    long e = 0;
    for (size_t i = 0; i < F; i++) e += abs(a[f * F + i] - mean);
    if (e / (long)F > 500) { if (first == frames) first = f; last = f; }
  }
  if (first == frames) return;                 // all quiet: keep it, Gemini will say it heard nothing
  size_t from = first > 10 ? (first - 10) * F : 0;          // keep 200 ms before
  size_t to = (last + 12) * F; if (to > recN) to = recN;    // and 240 ms after
  if (to - from < RATE / 2) return;
  memmove(a, a + from, (to - from) * 2);
  recN = to - from;
}

// Returns false for a short tap (used to count taps)
bool talk() {
  listen();
  if (recN < RATE * 2 / 5) return false;      // under 0.4 s: a tap
  if (WiFi.status() != WL_CONNECTED) {
    showError("WiFi is not connected.\n\nTap BOOT 3 times\nto open setup.");
    return true;
  }
  trimSilence();
  jobDone = false; jobOk = false; jobErr = ""; speaking = false;
  if (xTaskCreatePinnedToCore(aiTask, "ai", 16384, nullptr, 1, nullptr, 0) != pdPASS) {
    jobDone = true; showError("Not enough memory"); return true;
  }
  while (!jobDone) {
    drawFace(speaking ? jobMood : THINKING, speaking);
    delay(30);
  }
  if (!jobOk) showError(jobErr);
  mood = jobMood;
  moodUntil = millis() + 5000;
  timesUntil = millis() + 6000;
  return true;
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_BTN, INPUT_PULLUP);
  pinMode(PIN_SD, OUTPUT);
  digitalWrite(PIN_SD, LOW);                   // amp off until there is something to say
  analogReadResolution(12);
  analogSetPinAttenuation(PIN_MIC, ADC_11db);
  screenOk = findScreen();
  if (screenOk) {
    u8g2.setI2CAddress(scrAddr * 2);
    u8g2.setBusClock(400000);
    u8g2.begin();                              // Wire is already started on the pins found
  }
  i2s.setPins(PIN_BCLK, PIN_LRC, PIN_DIN);
  if (!i2s.begin(I2S_MODE_STD, OUT_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO))
    Serial.println("I2S failed");
  outSilence(OUT_RATE / 10);

  rec  = (int16_t*)ps_malloc((MAX_REC + 22) * 2);
  resp = (char*)ps_malloc(RESP_CAP);
  if (!rec || !resp) {
    message("PSRAM", "PSRAM is off.\nBuild with PSRAM = OPI.");
    while (true) delay(1000);
  }
  uint8_t mac[6]; WiFi.macAddress(mac);
  char nm[20]; snprintf(nm, sizeof(nm), "HOOTY-BOT-%02X%02X", mac[4], mac[5]);
  apName = nm;

  prefs.begin("hootybot", false);
  ssid = prefs.getString("ssid", "");
  pass = prefs.getString("pass", "");
  apiKey = prefs.getString("key", "");
  chatModel = prefs.getString("chat", DEF_CHAT);
  ttsModel = prefs.getString("tts", DEF_TTS);
  azKey = prefs.getString("azkey", "");
  azRegion = prefs.getString("azreg", "");
  azRegion.toLowerCase(); azRegion.replace(" ", "");
  azVoice = prefs.getString("azvoice", "ar-IQ-RanaNeural");
  azPitch = prefs.getString("azpitch", "+10%");
  botName = prefs.getString("name", "زيزو");
  persona = prefs.getString("persona", "");
  int vol = prefs.getString("vol", "5").toInt();
  if (vol < 1) vol = 1; if (vol > 10) vol = 10;
  gain = vol * 0.1f;                           // 1 -> 0.1x ... 5 -> 0.5x ... 10 -> 1.0x (no distortion)
  olHost = prefs.getString("olhost", "");
  olHost.replace("http://", ""); olHost.replace(" ", "");
  if (olHost == "-") olHost = "";
  if (olHost.length() && olHost.indexOf(':') < 0) olHost += ":11434";
  olModel = prefs.getString("olmodel", "gemma3:4b");
  olModel.trim(); olModel.toLowerCase();

  if (!ssid.length() || !apiKey.length()) { startSetup(); return; }
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);                        // no WiFi power saving: faster replies
  WiFi.setAutoReconnect(true);
  WiFi.begin(ssid.c_str(), pass.c_str());
  webBegin();
  uint32_t t = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t < 15000) {
    message("WiFi", "Connecting to\n" + ssid + " ...");
    delay(300);
  }
  if (WiFi.status() == WL_CONNECTED) {
    message("Ready", "Settings page:\nhttp://" + WiFi.localIP().toString() + "\n\nHold BOOT to talk");
    beaconBegin();
    delay(2500);
    // Hello: Azure voice if set (free and fast), otherwise a chirp to keep the Gemini voice quota for answers
    if (azKey.length() && azRegion.length()) {
      greetText = "هلا بيكم، آني " + botName + "، صنعني فيصل بورشة ثري دي كرافت. اضغط الزر وخليه مضغوط، واحچي وياي. "
                  "واذا هوتي يمي، اضغط زره ضغطة قصيرة ونسولف سوا.";
      jobDone = false; jobOk = false; speaking = false;
      if (xTaskCreatePinnedToCore(greetTask, "hi", 16384, nullptr, 1, nullptr, 0) == pdPASS) {
        while (!jobDone) { drawFace(speaking ? HAPPY : NEUTRAL, speaking); delay(30); }
      } else jobDone = true;
    } else {
      drawFace(HAPPY, false);
      chirp();
    }
    mood = HAPPY; moodUntil = millis() + 4000;
  } else {
    startSetup();
    return;
  }
  lastUse = millis();
}

void loop() {
  server.handleClient();
  if (setupMode) { delay(2); return; }
  beaconSend();

  static int taps = 0;
  static uint32_t lastTap = 0;
  if (digitalRead(PIN_BTN) == LOW) {
    if (talk()) taps = 0;
    else if (++taps >= 3) { taps = 0; startSetup(); return; }
    else lastTap = millis();
    lastUse = millis();
  }
  if (taps && millis() - lastTap > 1500) taps = 0;

  if (millis() > moodUntil) mood = (millis() - lastUse > 60000) ? SLEEPY : NEUTRAL;
  drawFace(mood, false);
  delay(25);
}
