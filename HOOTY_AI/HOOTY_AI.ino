// HOOTY AI v3.3 - M5StickS3 (brain and voice of both robots; talks with HOOTY BOT boards like Hala)
// A hold = talk | A tap = duo on/off | A while running = stop
// B click = volume | B hold 2s = setup
#include <M5Unified.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include <esp_now.h>

enum Mood { NEUTRAL, HAPPY, SAD, ANGRY, SURPRISED, LOVE, SLEEPY, THINKING, LISTENING };
struct Turn { String user; String bot; };
struct Packet { char magic[4]; uint8_t mood; uint8_t talking; };   // same as in RAAD_CAM
struct BotBeacon { char magic[4]; uint8_t ip[4]; char name[40]; };  // sent by HOOTY BOT boards

const char* DEF_CHAT = "gemini-3.8-flash";
const char* DEF_TTS  = "gemini-3.8-flash-lite-tts";
const char* API      = "https://generativelanguage.googleapis.com/v1beta/models/";

const uint32_t RATE    = 16000;
const size_t   CHUNK   = 512;
const size_t   MAX_REC = RATE * 8;           // 8 seconds
const size_t   RESP_CAP = 2560 * 1024;       // PSRAM, two of these
const int      TURNS   = 4;
const int      DUO_REPLIES = 6;              // replies in one duo talk

const char* NAMES[2]  = {"هوتي", "رعد"};
const char* VOICES[2] = {"Leda", "Algenib"};
const char* AZ_VOICES[2] = {"ar-IQ-RanaNeural", "ar-IQ-BasselNeural"};   // Iraqi voices
const char* AZ_PITCH[2]  = {"+15%", "-8%"};
const char* STYLES[2] = {"cute cheerful little robot, Iraqi Arabic accent",
                         "grumpy sarcastic old robot, Iraqi Arabic accent"};
const char* PERSONAS[2] = {
  "انت هوتي، روبوت مكتبي صغير مرح وفضولي، صنعه فيصل بورشة 3DCRAFT. صاحبك روبوت ثاني اسمه رعد. ",
  "انت رعد، روبوت عصبي وساخر بس گلبه طيب، صنعه فيصل بورشة 3DCRAFT. صاحبك روبوت ثاني اسمه هوتي. "};
const char* RULES_PC =
  "احچي باللهجة العراقية، بجملة او جملتين قصار، بدون رموز او ايموجي، وبدون ما تكتب اسمك گبل الكلام. "
  "اذا ما تعرف الجواب او ما سمعت زين، گول هذا بصراحة. بحقل reply جوابك، وبحقل emotion شعورك.";
const char* RULES =
  "احچي باللهجة العراقية، بجملة او جملتين قصار، بدون رموز او ايموجي، وبدون ما تكتب اسمك گبل الكلام. "
  "اذا ما تعرف الجواب او ما سمعت زين، گول هذا بصراحة. "
  "بحقل heard اكتب اللي سمعته بالصوت (او اتركه فارغ)، وبحقل reply جوابك، وبحقل emotion شعورك.";

M5Canvas canvas(&M5.Display);
Preferences prefs;
WebServer server(80);
String ssid, pass, apiKey, chatModel, ttsModel, azKey, azRegion, olHost, olModel;
String apPass;
bool setupMode = false;

int16_t* rec = nullptr;       // 22 samples kept free for the WAV header
size_t   recN = 0;
char*    bufs[2] = {nullptr, nullptr};   // one plays while the other is filled
char*    resp = nullptr;                 // buffer of the running job
size_t   wavLen = 0;
Turn     hist[TURNS];
int      histN = 0;

volatile bool jobDone = false;
bool     jobOk = false;
String   jobErr;
Mood     jobMood = NEUTRAL;
int      jobWho = 0;          // 0 = Hooty, 1 = Raad
bool     jobAudio = true;     // true = recorded question, false = answer the talk so far
bool     jobLast = false;
String   dialog;
bool     duo = false;
Mood     mateMood = NEUTRAL;  // what Raad's screen shows
bool     mateTalk = false;
Mood     mood = NEUTRAL;
uint32_t moodUntil = 0, lastUse = 0, nextBlink = 2000;
uint8_t  volume = 255;
uint32_t tChat = 0, tVoice = 0, timesUntil = 0;   // how long the last reply took
uint32_t beepUntil = 0;      // voice quota used up: talk in robot beeps until then
bool     fromPC = false;      // last reply came from the computer (Ollama)
bool     jobRemote = false;   // last reply was said by the mate board (Hala) on its own speaker

// ---------- Mate board (HOOTY BOT, e.g. Hala) found over ESP-NOW ----------
volatile uint32_t mateSeen = 0;
uint8_t  mateIp[4];
char     mateNameBuf[40];
bool mateHere() { return mateSeen && millis() - mateSeen < 15000; }
String mateName() { return mateHere() ? String(mateNameBuf) : String(NAMES[1]); }
String nameOf(int who) { return who ? mateName() : String(NAMES[0]); }
String personaOf(int who) {
  String p = PERSONAS[who];
  if (!who) p.replace("رعد", mateName());
  return p;
}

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

int lastCode = 0;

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

// ---------- AI ----------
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

bool askGeminiFull(String& reply) {
  JsonDocument d;
  String sys = personaOf(jobWho) + RULES;
  if (duo) sys += " هسه انت تسولف ويا صاحبك والمستخدم يسمعكم: علّق على آخر كلام، وانطي رأيك، ولا تكرر.";
  if (jobLast) sys += " هذا آخر رد، اختم السالفة بلطافة.";
  d["system_instruction"]["parts"][0]["text"] = sys;
  int k = 0;
  for (int i = 0; !duo && i < histN; i++) {
    d["contents"][k]["role"] = "user";
    d["contents"][k++]["parts"][0]["text"] = hist[i].user;
    d["contents"][k]["role"] = "model";
    d["contents"][k++]["parts"][0]["text"] = hist[i].bot;
  }
  d["contents"][k]["role"] = "user";
  if (jobAudio) {
    d["contents"][k]["parts"][0]["inline_data"]["mime_type"] = "audio/wav";
    d["contents"][k]["parts"][0]["inline_data"]["data"] = "@@AUDIO@@";
  } else {
    d["contents"][k]["parts"][0]["text"] = dialog + "\nهسه دورك يا " + nameOf(jobWho) + ".";
  }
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
  d["generation_config"]["thinkingConfig"]["thinkingLevel"] = "low";   // quick replies

  String body; serializeJson(d, body);
  if (jobAudio) {
    int p = body.indexOf("@@AUDIO@@");
    uint8_t* wav = (uint8_t*)rec;
    wavHeader(wav, recN * 2);
    if (!post(false, body.substring(0, p), wav, 44 + recN * 2, body.substring(p + 9))) { jobErr = "Chat " + jobErr; return false; }
  } else if (!post(false, body, nullptr, 0, "")) { jobErr = "Chat " + jobErr; return false; }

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
  if (duo) {
    if (jobAudio) dialog = "الموضوع من المستخدم: " + heard;
    dialog += "\n" + nameOf(jobWho) + ": " + reply;
  } else if (heard.length()) remember(heard, reply);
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

// The computer thinks of the answer (JSON: reply + emotion)
// model "studio" = use the robots made in HOOTY Studio on the computer (hooty / raad);
// their personality lives in the model, so no system prompt is sent (it would replace it)
bool askPC(const String& sys, const String& user, String& reply, String& emo) {
  JsonDocument d;
  bool studio = olModel == "studio";
  d["model"] = studio ? (jobWho ? "raad" : "hooty") : olModel;
  d["stream"] = false;
  d["keep_alive"] = "30m";
  d["options"]["num_predict"] = 100;      // short replies come faster
  d["options"]["temperature"] = 0.8;
  int k = 0;
  if (!studio) {
    d["messages"][k]["role"] = "system";
    d["messages"][k++]["content"] = sys;
  }
  for (int i = 0; !duo && i < histN; i++) {
    d["messages"][k]["role"] = "user";
    d["messages"][k++]["content"] = hist[i].user;
    d["messages"][k]["role"] = "assistant";
    d["messages"][k++]["content"] = hist[i].bot;
  }
  d["messages"][k]["role"] = "user";
  String note;
  if (studio && duo) note = "(انت تسولف ويا صاحبك والمستخدم يسمعكم: علّق على آخر كلام، وانطي رأيك، ولا تكرر.";
  if (studio && jobLast) note += note.length() ? " هذا آخر رد، اختم السالفة بلطافة." : "(هذا آخر رد، اختم السالفة بلطافة.";
  if (note.length()) note += ")\n";
  d["messages"][k]["content"] = note + user;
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
bool askGemini(String& reply) {
  fromPC = false;
  if (olHost.length()) {
    String heard;
    if (jobAudio) {
      if (!transcribe(heard)) return false;
      if (heard.length() == 0) heard = "(ما انسمع كلام واضح)";
    }
    String sys = personaOf(jobWho) + RULES_PC;
    if (duo) sys += " هسه انت تسولف ويا صاحبك والمستخدم يسمعكم: علّق على آخر كلام، وانطي رأيك، ولا تكرر.";
    if (jobLast) sys += " هذا آخر رد، اختم السالفة بلطافة.";
    String user = heard;
    if (duo) {
      if (jobAudio) dialog = "الموضوع من المستخدم: " + heard;
      user = dialog + "\nهسه دورك يا " + nameOf(jobWho) + ".";
    }
    String emo;
    if (askPC(sys, user, reply, emo)) {
      fromPC = true;
      jobMood = toMood(emo);
      if (duo) dialog += "\n" + nameOf(jobWho) + ": " + reply;
      else remember(heard, reply);
      return true;
    }
    // computer is off or busy: Gemini answers instead
  }
  return askGeminiFull(reply);
}

// Makes the voice as loud as it can go: normalize up to 6x + soft limiter
void louder(uint8_t* wav, size_t len) {
  size_t p = 12;
  while (p + 8 < len && memcmp(wav + p, "data", 4) != 0) {
    uint32_t sz = wav[p + 4] | wav[p + 5] << 8 | wav[p + 6] << 16 | (uint32_t)wav[p + 7] << 24;
    p += 8 + sz;
  }
  if (p + 8 >= len) return;
  int16_t* smp = (int16_t*)(wav + p + 8);
  size_t n = (len - p - 8) / 2;
  int peak = 1;
  for (size_t i = 0; i < n; i++) { int v = abs((int)smp[i]); if (v > peak) peak = v; }
  float g = 32000.0f / peak;
  if (g > 6.0f) g = 6.0f;
  // normalize, then a soft limiter: quiet parts get louder, peaks never clip
  const float drive = 2.2f, norm = 1.0f / tanhf(drive);
  for (size_t i = 0; i < n; i++) {
    float x = smp[i] * g / 32767.0f;
    smp[i] = (int16_t)(32000.0f * tanhf(drive * x) * norm);
  }
}

// Robot-beep voice (no internet): used when the voice quota is used up
bool beepVoice(const String& text) {
  uint8_t* w = (uint8_t*)resp;
  int16_t* s = (int16_t*)(w + 44);
  const size_t maxN = RATE * 4;
  size_t n = 0;
  int base = jobWho ? 260 : 650, span = jobWho ? 260 : 600;   // Raad low, Hooty high
  uint32_t h = 2166136261u;
  int letter = 0;
  for (size_t i = 0; i < text.length() && n < maxN; i++) {
    uint8_t ch = text[i];
    if ((ch & 0xC0) == 0x80) continue;                         // middle of an Arabic letter
    h = (h ^ ch) * 16777619u;
    if (ch == ' ' || ch == ',' || ch == '.') {                 // short pause between words
      for (size_t k = 0; k < RATE * 7 / 100 && n < maxN; k++) s[n++] = 0;
      continue;
    }
    if (letter++ % 2) continue;                                // one beep per two letters
    float f = base + h % span, f2 = f * (0.8f + (h >> 8) % 5 * 0.1f);
    size_t len = RATE * (45 + (h >> 4) % 50) / 1000;
    float ph = 0;
    for (size_t k = 0; k < len && n < maxN; k++) {
      float env = k < 160 ? k / 160.0f : (len - k < 320 ? (len - k) / 320.0f : 1.0f);
      ph += 6.2832f * (f + (f2 - f) * k / len) / RATE;
      s[n++] = (int16_t)(sinf(ph) * 14000 * env);
    }
    for (size_t k = 0; k < RATE * 2 / 100 && n < maxN; k++) s[n++] = 0;
  }
  if (n < RATE / 4) return false;
  wavHeader(w, n * 2);
  wavLen = 44 + n * 2;
  return true;
}

// Azure Speech (free F0): Iraqi voice, the reply is a ready WAV
bool azureVoice(const String& text) {
  String t = text;
  t.replace("&", "&amp;"); t.replace("<", "&lt;"); t.replace(">", "&gt;");
  String ssml = String("<speak version='1.0' xml:lang='ar-IQ'><voice name='") + AZ_VOICES[jobWho] +
                "'><prosody pitch='" + AZ_PITCH[jobWho] + "'>" + t + "</prosody></voice></speak>";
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
  esp_http_client_set_header(c, "X-Microsoft-OutputFormat", "riff-24khz-16bit-mono-pcm");
  esp_http_client_set_header(c, "User-Agent", "HOOTY");
  bool ok = esp_http_client_open(c, ssml.length()) == ESP_OK;
  if (ok) ok = sendAll(c, ssml.c_str(), ssml.length());
  if (ok) ok = esp_http_client_fetch_headers(c) >= 0;
  if (!ok) { jobErr = "No connection to Azure"; esp_http_client_cleanup(c); return false; }
  size_t n = 0; int r = 0;
  while (n < RESP_CAP - 1) {
    size_t want = RESP_CAP - 1 - n; if (want > 4096) want = 4096;
    r = esp_http_client_read(c, resp + n, want);
    if (r <= 0) break;
    n += r;
  }
  int code = esp_http_client_get_status_code(c);
  esp_http_client_cleanup(c);
  if (code != 200) { jobErr = "Azure HTTP " + String(code); return false; }
  if (r < 0 || n < 100 || memcmp(resp, "RIFF", 4) != 0) { jobErr = "Azure voice cut off"; return false; }
  wavLen = n;
  louder((uint8_t*)resp, wavLen);
  return true;
}

// Voice order: Azure Iraqi -> Gemini -> robot beeps
bool makeVoice(const String& text) {
  if (azKey.length() && azRegion.length() && azureVoice(text)) return true;
  if (millis() < beepUntil) return beepVoice(text);
  JsonDocument d;
  d["contents"][0]["role"] = "user";
  d["contents"][0]["parts"][0]["text"] = text;
  d["contents"][0]["parts"][0]["speech_metadata"]["style"] = STYLES[jobWho];
  d["generationConfig"]["responseModalities"][0] = "AUDIO";
  d["generationConfig"]["speechConfig"]["voiceConfig"]["voice"] = VOICES[jobWho];
  String body; serializeJson(d, body);
  if (!post(true, body, nullptr, 0, "")) {
    if (lastCode == 429) {                     // quota used up: beep for 5 minutes, then try again
      beepUntil = millis() + 300000;
      if (beepVoice(text)) return true;
    }
    jobErr = "Voice " + jobErr;
    return false;
  }
  char* q = strstr(resp, "\"data\"");
  if (q) q = strchr(q + 6, '"');
  if (!q) { jobErr = "No voice in reply"; return false; }
  wavLen = b64dec(q + 1, (uint8_t*)resp);
  if (wavLen < 100 || memcmp(resp, "RIFF", 4) != 0) { jobErr = "Unknown voice format"; return false; }
  louder((uint8_t*)resp, wavLen);
  return true;
}

// The mate board thinks and speaks its own turn; returns after it has finished talking
bool askMate(String& reply) {
  while (M5.Speaker.isPlaying()) vTaskDelay(20 / portTICK_PERIOD_MS);   // let Hooty finish first
  JsonDocument d;
  d["dialog"] = dialog;
  d["mate"] = NAMES[0];
  d["last"] = jobLast;
  String body; serializeJson(d, body);
  char url[40];
  snprintf(url, sizeof(url), "http://%u.%u.%u.%u/duo", mateIp[0], mateIp[1], mateIp[2], mateIp[3]);
  if (!postLocal(url, body)) { jobErr = "Mate " + jobErr; return false; }
  JsonDocument a;
  if (deserializeJson(a, (const char*)resp)) { jobErr = "Mate bad reply"; return false; }
  if (!(a["ok"] | false)) { jobErr = "Mate: " + String(a["error"] | ""); return false; }
  reply = a["reply"] | "";
  jobMood = toMood(a["emotion"] | "neutral");
  dialog += "\n" + mateName() + ": " + reply;
  return true;
}

void aiTask(void*) {
  {
    String reply;
    uint32_t t0 = millis();
    jobRemote = false;
    if (duo && jobWho == 1 && !jobAudio && mateHere() && askMate(reply)) {
      jobRemote = true; jobOk = true;           // already said on the mate's speaker
      tChat = millis() - t0; tVoice = 0;
    } else {
      jobOk = askGemini(reply);
      tChat = millis() - t0;
      if (jobOk) {
        t0 = millis();
        jobOk = makeVoice(reply);
        tVoice = millis() - t0;
      }
    }
  }
  jobDone = true;
  vTaskDelete(nullptr);
}

// ---------- Link to Raad (ESP-NOW broadcast: mood only, no speech or keys) ----------
const uint8_t ALL[6] = {255, 255, 255, 255, 255, 255};

// A HOOTY BOT board says "I am here" every 3 s: remember its address and name
void onRecv(const esp_now_recv_info_t*, const uint8_t* data, int len) {
  if (len != (int)sizeof(BotBeacon) || memcmp(data, "BOTS", 4) != 0) return;
  const BotBeacon* b = (const BotBeacon*)data;
  memcpy(mateIp, b->ip, 4);
  memcpy(mateNameBuf, b->name, 39); mateNameBuf[39] = 0;
  mateSeen = millis();
}

void linkBegin() {
  if (esp_now_init() != ESP_OK) return;
  esp_now_register_recv_cb(onRecv);
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, ALL, 6);
  peer.channel = 0;                 // follow the router's channel
  peer.ifidx = WIFI_IF_STA;
  esp_now_add_peer(&peer);
}

void linkSend() {
  static uint32_t last = 0;
  if (setupMode || millis() - last < 100) return;
  last = millis();
  Packet k;
  memcpy(k.magic, "HOOT", 4);
  k.mood = mateMood; k.talking = mateTalk;
  esp_now_send(ALL, (const uint8_t*)&k, sizeof(k));
}

// ---------- Face ----------
void drawFace(Mood m, bool talking) {
  linkSend();
  uint32_t t = millis();
  bool blink = false;
  if (t > nextBlink) {
    blink = true;
    if (t > nextBlink + 130) nextBlink = t + 2000 + random(3000);
  }
  uint16_t bg = TFT_BLACK, c = TFT_CYAN;
  if (m == ANGRY) c = TFT_RED;
  if (m == LOVE) c = 0xFB56;
  if (m == LISTENING) c = TFT_GREEN;
  if (m == THINKING) c = TFT_YELLOW;
  canvas.fillScreen(bg);

  int dx = (int)(sinf(t / 1300.0f) * 5), dy = (int)(sinf(t / 900.0f) * 3);
  if (m == THINKING) { dx = (int)(sinf(t / 350.0f) * 16); dy = -8; }
  int w = 54, h = 62;
  if (m == SURPRISED || m == LISTENING) { w = 60; h = 72; }
  if (m == SLEEPY) h = 16;
  if (blink && m != HAPPY && m != LOVE) h = 6;

  for (int i = 0; i < 2; i++) {
    int x = (i ? 168 : 72) + dx, y = 58 + dy;
    int in = i ? -1 : 1;                       // direction of the nose
    if (m == LOVE) {
      canvas.fillCircle(x - 14, y - 10, 16, c);
      canvas.fillCircle(x + 14, y - 10, 16, c);
      canvas.fillTriangle(x - 29, y - 3, x + 29, y - 3, x, y + 30, c);
      continue;
    }
    canvas.fillRoundRect(x - w / 2, y - h / 2, w, h, h < 24 ? h / 2 : 16, c);
    if (m == HAPPY) canvas.fillCircle(x, y + 26, 34, bg);
    if (h > 24 && m == ANGRY)
      canvas.fillTriangle(x - in * 32, y - 36, x + in * 32, y - 36, x + in * 32, y - 6, bg);
    if (h > 24 && m == SAD)
      canvas.fillTriangle(x + in * 32, y - 36, x - in * 32, y - 36, x - in * 32, y - 6, bg);
  }
  if (talking) {
    int mh = 6 + abs((int)(sinf(t / 70.0f) * 14));
    canvas.fillRoundRect(100, 116 - mh / 2, 40, mh, 3, c);
  }
  if (m == THINKING)
    for (int i = 0; i < 3; i++)
      canvas.fillCircle(104 + i * 16, 118, ((t / 250) % 3 == (uint32_t)i) ? 5 : 2, c);
  if (duo) { canvas.setTextSize(1); canvas.setTextColor(0xFD20); canvas.setCursor(4, 4); canvas.print(mateHere() ? "DUO + BOT" : "DUO"); }
  if (millis() < beepUntil) { canvas.setTextSize(1); canvas.setTextColor(0xFD20); canvas.setCursor(196, 2); canvas.print("BEEP"); }
  canvas.fillCircle(234, 6, 3, WiFi.status() == WL_CONNECTED ? TFT_GREEN : TFT_RED);
  if (millis() < timesUntil && tChat) {        // last reply: thinking time + voice time
    canvas.setTextSize(1); canvas.setTextColor(TFT_DARKGREY); canvas.setCursor(4, 126);
    canvas.printf("%s %.1fs  voice %.1fs", fromPC ? "pc" : "chat", tChat / 1000.0f, tVoice / 1000.0f);
  }
  canvas.pushSprite(0, 0);
}

void message(const String& title, const String& body, uint16_t color) {
  canvas.fillScreen(TFT_BLACK);
  canvas.setTextWrap(true);
  canvas.setTextColor(color);
  canvas.setTextSize(2); canvas.setCursor(4, 4);  canvas.print(title);
  canvas.setTextColor(TFT_WHITE);
  canvas.setTextSize(1); canvas.setCursor(4, 34); canvas.print(body);
  canvas.pushSprite(0, 0);
}

void showError(const String& e) {
  mateMood = SAD; mateTalk = false;
  message("Error", e, TFT_RED);
  uint32_t t = millis();
  while (millis() - t < 6000) { M5.update(); linkSend(); if (M5.BtnA.wasPressed()) break; delay(10); }
}

// ---------- Setup page ----------
const char PAGE[] = R"HTML(<!doctype html><html lang="ar" dir="rtl"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>HOOTY AI</title>
<style>body{font-family:sans-serif;background:#0b1220;color:#eee;padding:20px;max-width:440px;margin:auto}
input,button{width:100%;box-sizing:border-box;padding:12px;margin:6px 0 16px;border-radius:10px;border:0;font-size:16px}
button{background:#22d3ee;font-weight:bold}</style><h2>إعداد هوتي</h2>
<p>الحقل الفارغ يبقى على قيمته القديمة.</p><form method="post" action="/save">
اسم الواي فاي (2.4GHz)<input name="s" maxlength="32">
رمز الواي فاي<input name="p" type="password" maxlength="64">
مفتاح Gemini API<input name="k" type="password" autocomplete="off">
نموذج المحادثة (اختياري)<input name="c" dir="ltr" placeholder="gemini-3.8-flash">
نموذج الصوت (اختياري)<input name="v" dir="ltr" placeholder="gemini-3.8-flash-lite-tts">
مفتاح Azure Speech (للصوت العراقي)<input name="ak" type="password" autocomplete="off">
منطقة Azure (Region)<input name="ar" dir="ltr" placeholder="westeurope">
عنوان الحاسبة Ollama (اكتب - حتى تطفيه)<input name="oh" dir="ltr" placeholder="192.168.1.50:11434">
موديل الحاسبة (اكتب studio حتى ياخذ الشخصيات من HOOTY Studio)<input name="om" dir="ltr" placeholder="gemma3:4b">
<button>حفظ وتشغيل</button></form></html>)HTML";

void saveArg(const char* arg, const char* key) {
  String v = server.arg(arg); v.trim();
  if (v.length()) prefs.putString(key, v);
}

void startSetup() {
  setupMode = true;
  WiFi.disconnect();
  WiFi.mode(WIFI_AP);
  apPass = String(10000000 + esp_random() % 90000000);
  WiFi.softAP("HOOTY-AI", apPass.c_str());
  server.on("/", HTTP_GET, []() { server.send(200, "text/html; charset=utf-8", PAGE); });
  server.on("/save", HTTP_POST, []() {
    saveArg("s", "ssid"); saveArg("p", "pass"); saveArg("k", "key");
    saveArg("c", "chat"); saveArg("v", "tts");
    saveArg("ak", "azkey"); saveArg("ar", "azreg");
    saveArg("oh", "olhost"); saveArg("om", "olmodel");
    server.send(200, "text/html; charset=utf-8", "<meta charset=utf-8><h2 dir=rtl>تم الحفظ، هوتي يشتغل هسه</h2>");
    delay(800);
    ESP.restart();
  });
  server.begin();
  message("SETUP", "1) Connect phone to WiFi:\n\n   HOOTY-AI\n   Password: " + apPass +
          "\n\n2) Open in browser:\n\n   http://192.168.4.1", TFT_CYAN);
}

// ---------- Conversation ----------
bool startJob(int who, bool audio, bool last, int buf) {
  jobWho = who; jobAudio = audio; jobLast = last; resp = bufs[buf];
  jobDone = false; jobOk = false; jobErr = "";
  if (xTaskCreatePinnedToCore(aiTask, "ai", 16384, nullptr, 1, nullptr, 0) == pdPASS) return true;
  jobErr = "Not enough memory"; jobDone = true;
  return false;
}

// Keeps both faces alive until the job ends; returns true if A was pressed
bool waitJob(int who) {
  bool stop = false;
  while (!jobDone) {
    M5.update();
    if (M5.BtnA.wasPressed()) stop = true;
    mateMood = who == 1 ? THINKING : (duo ? LISTENING : NEUTRAL);
    mateTalk = false;
    drawFace(who == 0 ? THINKING : LISTENING, false);
    delay(30);
  }
  return stop;
}

// Records while A is held
void listen() {
  M5.Speaker.end();
  M5.Mic.begin();
  mateMood = duo ? LISTENING : NEUTRAL; mateTalk = false;
  drawFace(LISTENING, false);
  recN = 0;
  uint32_t lastDraw = millis();
  while (M5.BtnA.isPressed() && recN + CHUNK <= MAX_REC) {
    if (M5.Mic.record(rec + 22 + recN, CHUNK, RATE)) recN += CHUNK;
    M5.update();
    if (millis() - lastDraw > 80) { drawFace(LISTENING, false); lastDraw = millis(); }
  }
  while (M5.Mic.isRecording()) delay(2);
  M5.Mic.end();
  M5.Speaker.begin();
  M5.Speaker.setVolume(volume);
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

void talk() {
  if (WiFi.status() != WL_CONNECTED) {
    showError("WiFi is not connected.\n\nHold B for 2 seconds to open setup.");
    return;
  }
  listen();
  if (recN >= RATE / 2) trimSilence();
  if (recN < RATE / 2) {                       // short tap: duo on/off
    duo = !duo;
    delay(300);
    M5.Speaker.tone(duo ? 1600 : 700, 150);
    return;
  }

  int total = duo ? DUO_REPLIES : 1, buf = 0;
  dialog = "";
  bool stop = false;
  startJob(0, true, total == 1 && duo, buf);
  for (int n = 0; n < total; n++) {
    int who = n % 2;
    stop = waitJob(who);
    if (stop) break;
    if (!jobOk) { showError(jobErr); break; }

    Mood now = jobMood;
    bool remote = jobRemote;                   // mate already said it on its own speaker
    if (!remote) M5.Speaker.playWav((const uint8_t*)bufs[buf], wavLen);
    if (n + 1 < total) {                       // prepare the next reply meanwhile
      buf ^= 1;
      startJob(1 - who, false, n + 2 == total, buf);
    }
    while (M5.Speaker.isPlaying()) {
      M5.update();
      if (M5.BtnA.wasPressed()) { stop = true; break; }
      mateMood = who == 1 ? now : (duo ? LISTENING : NEUTRAL);
      mateTalk = who == 1;
      drawFace(who == 0 ? now : LISTENING, who == 0);
      delay(30);
    }
    mood = who == 0 ? now : HAPPY;
    if (stop) { M5.Speaker.stop(); break; }
  }
  if (!jobDone) waitJob(jobWho);               // never leave a job running
  while (M5.BtnA.isPressed()) { M5.update(); delay(10); }
  mateTalk = false;
  mateMood = duo ? HAPPY : NEUTRAL;
  moodUntil = millis() + 5000;
  timesUntil = millis() + 6000;
}

void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);
  M5.Display.setRotation(1);
  canvas.setColorDepth(16);
  canvas.createSprite(240, 135);
  rec  = (int16_t*)ps_malloc((MAX_REC + 22) * 2);
  bufs[0] = (char*)ps_malloc(RESP_CAP);
  bufs[1] = (char*)ps_malloc(RESP_CAP);
  if (!rec || !bufs[0] || !bufs[1]) {
    message("PSRAM", "PSRAM is off.\nBuild with PSRAM = OPI.", TFT_RED);
    while (true) delay(1000);
  }
  prefs.begin("hooty", false);
  ssid = prefs.getString("ssid", "");
  pass = prefs.getString("pass", "");
  apiKey = prefs.getString("key", "");
  chatModel = prefs.getString("chat", DEF_CHAT);
  ttsModel = prefs.getString("tts", DEF_TTS);
  azKey = prefs.getString("azkey", "");
  azRegion = prefs.getString("azreg", "");
  azRegion.toLowerCase(); azRegion.replace(" ", "");
  olHost = prefs.getString("olhost", "");
  olHost.replace("http://", ""); olHost.replace(" ", "");
  if (olHost == "-") olHost = "";
  if (olHost.length() && olHost.indexOf(':') < 0) olHost += ":11434";
  olModel = prefs.getString("olmodel", "gemma3:4b");
  olModel.trim(); olModel.toLowerCase();
  volume = prefs.getUChar("vol", 255);
  M5.Speaker.setVolume(volume);
  if (!ssid.length() || !apiKey.length()) { startSetup(); return; }
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(ssid.c_str(), pass.c_str());
  linkBegin();
  lastUse = millis();
}

void loop() {
  M5.update();
  if (setupMode) { server.handleClient(); delay(2); return; }

  if (M5.BtnB.pressedFor(2000)) { startSetup(); return; }
  if (M5.BtnB.wasClicked()) {
    volume = volume >= 255 ? 150 : (volume >= 200 ? 255 : 200);   // 150, 200, 255
    M5.Speaker.setVolume(volume);
    prefs.putUChar("vol", volume);
    M5.Speaker.tone(1200, 80);
    lastUse = millis();
  }
  if (M5.BtnA.wasPressed()) { talk(); lastUse = millis(); }

  float x, y, z;
  M5.Imu.update();
  if (M5.Imu.getAccel(&x, &y, &z) && x * x + y * y + z * z > 5.0f) {
    mood = mateMood = SURPRISED; moodUntil = millis() + 2000; lastUse = millis();
  }
  if (millis() > moodUntil) mood = mateMood = (millis() - lastUse > 60000) ? SLEEPY : NEUTRAL;
  drawFace(mood, false);
  delay(25);
}
