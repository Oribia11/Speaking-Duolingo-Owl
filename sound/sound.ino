// ===============================
// File: Sound.ino
// ===============================
#include <Arduino.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <time.h>
#include "audio_wav.h"
#include "esp_wifi.h"

// -------- USER CONFIG --------
static const char* WIFI_SSID = "Orange_IoT_7B40";
static const char* WIFI_PASS = "ESP32_wifi";

// Duolingo public endpoint (commonly used public, unauth’d)
static const char* DUO_PUBLIC = "https://www.duolingo.com/2017-06-30/users?username=";
static const char* DUO_USER   = "KRZYSZTOF675842";

// Europe/Warsaw timezone with DST rules
static const char* TZ_EUROPE_WARSAW = "CET-1CEST,M3.5.0/2,M10.5.0/3";

// Polling interval for Duolingo (ms)
static const uint32_t POLL_MS = 30000;   // 30s

// Gap between PL and SP files (ms)
static const uint16_t PAIR_GAP_MS = 300;

// Filesystem label
static const char* FS_LABEL = "spiffs";


// -------- AUDIO FILES --------
// Reminders (NOT done yet)
static const char* R_21_00_PL = "/Reminders_converted/Not_done/9pm_pl.wav";
static const char* R_21_00_SP = "/Reminders_converted/Not_done/9pm_sp.wav";
static const char* R_21_15_PL = "/Reminders_converted/Not_done/9pm15_pl.wav";
static const char* R_21_15_SP = "/Reminders_converted/Not_done/9pm15_sp.wav";
static const char* R_21_30_PL = "/Reminders_converted/Not_done/9pm30_pl.wav";
static const char* R_21_30_SP = "/Reminders_converted/Not_done/9pm30_sp.wav";

// DONE windows (play immediately when first detected)
static const char* D_00_08_PL     = "/Reminders_converted/Done/0_8_pl.wav";
static const char* D_00_08_SP     = "/Reminders_converted/Done/0_8_sp.wav";
static const char* D_08_1930_PL   = "/Reminders_converted/Done/8_7pm30_pl.wav";
static const char* D_08_1930_SP   = "/Reminders_converted/Done/8_7pm30_sp.wav";
static const char* D_1930_2359_PL = "/Reminders_converted/Done/7pm30_11pm59_pl.wav";
static const char* D_1930_2359_SP = "/Reminders_converted/Done/7pm30_11pm59_sp.wav";


// -------- STRUCTS --------
struct Reminder {
  uint8_t hour;
  uint8_t minute;
  const char* pl;
  const char* sp;
  const char* nvsKey; // track last played date
};

static const Reminder kReminders[] = {
  {21,  0, R_21_00_PL, R_21_00_SP, "rem2100"},
  {21, 15, R_21_15_PL, R_21_15_SP, "rem2115"},
  {21, 30, R_21_30_PL, R_21_30_SP, "rem2130"},
};

enum DoneBand : uint8_t { BAND_00_08, BAND_08_1930, BAND_1930_2359 };


// -------- GLOBALS --------
Preferences prefs;       // still used for reminder “played today” only
String todayLocal;       // "YYYY-MM-DD"
String todayUTC;         // "YYYY-MM-DD" UTC
bool doneToday = false;  // stops polling once true
unsigned long lastPollMs = 0;
int lastMinuteChecked = -1;

// Wi-Fi diagnostics
volatile uint16_t g_lastDiscReason = 0;
volatile uint32_t g_discCount = 0;


// -------- TIME --------
static bool syncTimeLocalBlocking() {
  configTzTime(TZ_EUROPE_WARSAW, "pool.ntp.org", "time.nist.gov");
  Serial.print("Syncing time");
  for (;;) {
    time_t now = time(nullptr);
    if (now > 1700000000) { Serial.println(" done."); return true; }
    Serial.print('.');
    delay(300);
    yield();
  }
}

static void isoDateStrings(String& outLocal, String& outUTC) {
  time_t now = time(nullptr);
  struct tm lt, ut;
  localtime_r(&now, &lt);
  gmtime_r(&now, &ut);
  char L[11], U[11];
  snprintf(L, sizeof(L), "%04d-%02d-%02d", lt.tm_year+1900, lt.tm_mon+1, lt.tm_mday);
  snprintf(U, sizeof(U), "%04d-%02d-%02d", ut.tm_year+1900, ut.tm_mon+1, ut.tm_mday);
  outLocal = L; outUTC = U;
}

static int minutesNowLocal() {
  time_t now = time(nullptr);
  struct tm lt; localtime_r(&now, &lt);
  return lt.tm_hour*60 + lt.tm_min;
}

static DoneBand pickDoneBand() {
  int m = minutesNowLocal();
  if (m < 8*60) return BAND_00_08;
  if (m < 19*60 + 30) return BAND_08_1930;
  return BAND_1930_2359;
}


// -------- FS --------
static bool mountFS() {
  if (LittleFS.begin(false, "/spiffs", 10, FS_LABEL)) return true;
  Serial.println("Mount failed. Formatting /spiffs (ERASES FILES)...");
  return LittleFS.begin(true, "/spiffs", 10, FS_LABEL);
}

static void reportFs() {
  size_t t = LittleFS.totalBytes(), u = LittleFS.usedBytes();
  Serial.printf("LittleFS total=%u used=%u free=%u\n", (unsigned)t, (unsigned)u, (unsigned)(t-u));
}


// -------- WIFI/HTTP --------
static void onWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
  if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
    g_lastDiscReason = info.wifi_sta_disconnected.reason;
    g_discCount++;
    Serial.printf("WiFi DISCONNECTED, reason=%u (count=%u)\n", g_lastDiscReason, (unsigned)g_discCount);
  }
}

static void tuneWiFiRadio() {
  WiFi.setTxPower(WIFI_POWER_19_5dBm);
  esp_wifi_set_ps(WIFI_PS_NONE);

  wifi_country_t c = { .cc = "PL", .schan = 1, .nchan = 13, .policy = WIFI_COUNTRY_POLICY_AUTO };
  esp_wifi_set_country(&c);
  esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N);
}

static void hardResetRadio() {
  WiFi.disconnect(true, true);
  WiFi.mode(WIFI_OFF);
  delay(300);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  tuneWiFiRadio();
}

static void wifiConnectBlockingRobust() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  tuneWiFiRadio();

  uint32_t attempt = 0;
  for (;;) {
    attempt++;
    Serial.printf("WiFi connect attempt %u...\n", attempt);

    WiFi.begin(WIFI_SSID, WIFI_PASS);
    uint32_t t0 = millis();
    uint32_t lastKick = millis();

    while (WiFi.status() != WL_CONNECTED) {
      delay(300);
      Serial.print('.');
      yield();

      if (millis() - lastKick > 10000) {
        Serial.print("\n(Reinit WiFi radio due to prolonged association wait) ");
        hardResetRadio();
        WiFi.begin(WIFI_SSID, WIFI_PASS);
        lastKick = millis();
      }
      if (millis() - t0 > 35000) break;
    }

    if (WiFi.status() == WL_CONNECTED) {
      Serial.printf("\nConnected. IP=%s RSSI=%d\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
      return;
    }
    Serial.println("\nConnect attempt failed, retrying...");
    hardResetRadio();
    delay(1500);
  }
}

// No-cache GET: add headers + &nocache=<millis> to defeat caching
static bool httpGetString_nocache(const String& urlIn, String& outBody, int& outCode) {
  String url = urlIn;
  url += (url.indexOf('?') >= 0) ? "&nocache=" : "?nocache=";
  url += String(millis());

  WiFiClientSecure client; client.setInsecure(); client.setTimeout(12000);
  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setReuse(false);
  http.setTimeout(12000);
  http.addHeader("User-Agent", "Mozilla/5.0 (DuolingoChecker/1.0)");
  http.addHeader("Accept", "application/json, text/plain, */*");
  http.addHeader("Cache-Control", "no-cache, no-store, must-revalidate");
  http.addHeader("Pragma", "no-cache");

  Serial.print("GET "); Serial.println(url);
  if (!http.begin(client, url)) { Serial.println("http.begin failed"); outCode = -1000; return false; }
  outCode = http.GET();
  if (outCode > 0) {
    outBody = http.getString();
    Serial.printf("HTTP %d, body=%d bytes\n", outCode, outBody.length());
  }
  http.end();
  return (outCode == 200);
}


// -------- DUOLINGO DONE TODAY (same logic as your proven tester) --------
static bool did_complete_today_like_python(const String& body, bool debug, const String& todayLocalStr, const String& todayUTCStr) {
  DynamicJsonDocument doc(35000);
  auto err = deserializeJson(doc, body);
  if (err) {
    Serial.printf("JSON parse error: %s\n", err.c_str());
    return false;
  }

  JsonObject root = doc.as<JsonObject>();

  // Unwrap {"users":[{...}]}
  if (root.containsKey("users") && root["users"].is<JsonArray>()) {
    JsonArray users = root["users"].as<JsonArray>();
    if (users.size() > 0 && users[0].is<JsonObject>()) {
      root = users[0].as<JsonObject>();
    }
  }

  if (debug) {
    Serial.print("Top-level keys: ");
    for (JsonPair kv : root) { Serial.print(kv.key().c_str()); Serial.print(' '); }
    Serial.println();
  }

  // 1) streak_today_increase
  if (root.containsKey("streak_today_increase")) {
    if (root["streak_today_increase"].is<bool>()) {
      bool v = root["streak_today_increase"].as<bool>();
      if (debug) Serial.printf("Using boolean streak_today_increase=%s\n", v ? "true" : "false");
      return v;
    }
    if (root["streak_today_increase"].is<int>()) {
      int v = root["streak_today_increase"].as<int>();
      if (debug) Serial.printf("Using int streak_today_increase=%d\n", v);
      return v == 1;
    }
  }

  // 2) calendar: local
  if (root.containsKey("calendar") && root["calendar"].is<JsonArray>()) {
    JsonArray cal = root["calendar"].as<JsonArray>();
    for (JsonVariant v : cal) {
      if (!v.is<JsonObject>()) continue;
      const char* d = v["date"] | "";
      int count = v["count"] | 0;
      if (strcmp(d, todayLocalStr.c_str()) == 0) {
        if (debug) Serial.printf("Calendar entry for local %s -> count=%d\n", d, count);
        if (count > 0) return true;
      }
    }
  }

  // 3) calendar: UTC (fallback)
  if (todayUTCStr != todayLocalStr) {
    if (root.containsKey("calendar") && root["calendar"].is<JsonArray>()) {
      JsonArray cal = root["calendar"].as<JsonArray>();
      for (JsonVariant v : cal) {
        if (!v.is<JsonObject>()) continue;
        const char* d = v["date"] | "";
        int count = v["count"] | 0;
        if (strcmp(d, todayUTCStr.c_str()) == 0) {
          if (debug) Serial.printf("Calendar entry for UTC %s -> count=%d\n", d, count);
          if (count > 0) return true;
        }
      }
    }
  }

  // 4) streakData heuristic
  if (root.containsKey("streakData") && root["streakData"].is<JsonObject>()) {
    JsonObject sd = root["streakData"].as<JsonObject>();
    if (sd.containsKey("currentStreak") && sd["currentStreak"].is<JsonObject>()) {
      JsonObject cs = sd["currentStreak"].as<JsonObject>();
      const char* start = cs["startDate"] | "";
      const char* end   = cs["endDate"]   | "";
      if (debug) Serial.printf("streakData.currentStreak start=%s end=%s\n", start, end);
      if ((start && strcmp(start, todayLocalStr.c_str()) == 0) ||
          (end   && strcmp(end,   todayLocalStr.c_str())   == 0)) {
        return true;
      }
    }
  }

  return false;
}

static bool duolingo_completed_today() {
  String body; int code = 0;
  String url = String(DUO_PUBLIC) + DUO_USER;
  bool ok = httpGetString_nocache(url, body, code);
  if (!ok) return false;
  return did_complete_today_like_python(body, /*debug=*/true, todayLocal, todayUTC);
}


// -------- AUDIO (helpers) --------
static void playPair(const char* pl, const char* sp) {
  Serial.printf("Playing PL: %s\n", pl); playWav(pl);
  delay(PAIR_GAP_MS);
  Serial.printf("Playing SP: %s\n", sp); playWav(sp);
}


// -------- NVS (per-day flags for reminders only) --------
static bool wasPlayedToday(const char* key) { return prefs.getString(key, "") == todayLocal; }
static void markPlayedToday(const char* key){ prefs.putString(key, todayLocal); }

// (INTENTIONALLY removed any “doneDate” persistence so reboot always speaks)


// -------- REMINDER SCHEDULER --------
static void tryReminderFire(const Reminder& r) {
  if (doneToday) return;
  if (wasPlayedToday(r.nvsKey)) return;

  time_t now = time(nullptr);
  struct tm lt; localtime_r(&now, &lt);

  if (lt.tm_hour == r.hour && lt.tm_min == r.minute) {
    Serial.printf("Reminder firing %02d:%02d\n", r.hour, r.minute);
    playPair(r.pl, r.sp);
    markPlayedToday(r.nvsKey);
  }
}


// -------- SETUP / LOOP --------
void setup() {
  Serial.begin(115200);
  delay(150);
  WiFi.onEvent(onWiFiEvent);

  // FS first (for audio)
  if (!mountFS()) {
    Serial.println("FATAL: LittleFS mount failed (check partitions + upload data).");
  } else {
    reportFs();
  }

  audioInit();                  // I2S init (pins set in audio_wav.cpp)
  prefs.begin("duoSched", false); // keep for reminders only

  // === STARTUP FLOW (blocking as requested) ===
  wifiConnectBlockingRobust();       // wait till connected
  syncTimeLocalBlocking();           // wait till time is valid
  isoDateStrings(todayLocal, todayUTC);
  Serial.printf("Today local=%s  UTC=%s\n", todayLocal.c_str(), todayUTC.c_str());

  // Check once at boot and ALWAYS speak once based on status
  bool completed = duolingo_completed_today();
  Serial.printf("Startup status: completed=%s\n", completed ? "true" : "false");

  if (completed) {
    // ALWAYS speak DONE at startup (no persistence block)
    switch (pickDoneBand()) {
      case BAND_00_08:     playPair(D_00_08_PL, D_00_08_SP); break;
      case BAND_08_1930:   playPair(D_08_1930_PL, D_08_1930_SP); break;
      case BAND_1930_2359: playPair(D_1930_2359_PL, D_1930_2359_SP); break;
    }
    doneToday = true;  // stop polls for the rest of the day
  } else {
    // Not done yet → play 21:30 pair once at boot
    playPair(R_21_30_PL, R_21_30_SP);
    doneToday = false;
  }
}

void loop() {
  // Midnight rollover → new day
  String curLocal, curUTC;
  isoDateStrings(curLocal, curUTC);
  if (curLocal != todayLocal) {
    todayLocal = curLocal;
    todayUTC   = curUTC;
    doneToday  = false;
    Serial.printf("New day: %s (UTC %s) → reset doneToday=false\n", todayLocal.c_str(), todayUTC.c_str());
  }

  // Once per minute → check reminders
  int m = minutesNowLocal();
  if (m != lastMinuteChecked) {
    lastMinuteChecked = m;
    for (const Reminder& r : kReminders) {
      tryReminderFire(r);
      yield();
    }
  }

  // Every POLL_MS → check Duolingo (only while not done)
  unsigned long nowMs = millis();
  if (!doneToday && nowMs - lastPollMs >= POLL_MS) {
    lastPollMs = nowMs;

    if (WiFi.status() != WL_CONNECTED) {
      // Quick recovery attempt
      hardResetRadio();
      WiFi.begin(WIFI_SSID, WIFI_PASS);
      uint32_t t0 = millis();
      while (WiFi.status() != WL_CONNECTED && millis() - t0 < 5000) { delay(200); yield(); }
    }

    bool completed = duolingo_completed_today();
    Serial.printf("Poll: completed=%s\n", completed ? "true" : "false");

    if (completed) {
      // Speak once, then stop polling for the day (no NVS gate)
      switch (pickDoneBand()) {
        case BAND_00_08:     playPair(D_00_08_PL, D_00_08_SP); break;
        case BAND_08_1930:   playPair(D_08_1930_PL, D_08_1930_SP); break;
        case BAND_1930_2359: playPair(D_1930_2359_PL, D_1930_2359_SP); break;
      }
      doneToday = true;
    }
  }

  delay(40);
  yield();
}
