#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <time.h>

// ---------- Wi-Fi ----------
const char* WIFI_SSID = "Orange_IoT_7B40";
const char* WIFI_PASS = "ESP32_wifi";

// ---------- Duolingo ----------
const char* DUO_PUBLIC = "https://www.duolingo.com/2017-06-30/users?username=";
const char* DUO_USER   = "KRZYSZTOF675842"; // dad's duo id 

// ---------- Time / TZ (Europe/Warsaw, with DST) ----------
static const char* TZ_EUROPE_WARSAW = "CET-1CEST,M3.5.0/2,M10.5.0/3";

// ---------- Wi-Fi events (optional) ----------
void onWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
  if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
    Serial.printf("WiFi DISCONNECTED, reason=%d\n", info.wifi_sta_disconnected.reason);
  }
}

bool wifiConnect(uint8_t tries = 3) {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.disconnect(true, true);
  delay(250);

  for (uint8_t i = 1; i <= tries; i++) {
    Serial.printf("WiFi connect try %u...\n", i);
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    unsigned long t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) {
      delay(300);
      Serial.print('.');
    }
    Serial.println();
    if (WiFi.status() == WL_CONNECTED) {
      Serial.printf("Connected. IP=%s RSSI=%d\n",
                    WiFi.localIP().toString().c_str(), WiFi.RSSI());
      return true;
    }
    delay(800);
  }
  return false;
}

// ---------- Time helpers ----------
bool syncTimeLocal() {
  configTzTime(TZ_EUROPE_WARSAW, "pool.ntp.org", "time.nist.gov"); // TZ+NTP in one call
  Serial.print("Syncing time");
  for (int i = 0; i < 30; ++i) {
    time_t now = time(nullptr);
    if (now > 1700000000) { // sanity (~2023-11-14)
      Serial.println(" done.");
      return true;
    }
    Serial.print('.');
    delay(500);
  }
  Serial.println(" (timeout)");
  return false;
}

String isoDateLocal() {
  time_t now = time(nullptr);
  struct tm lt;
  localtime_r(&now, &lt);
  char buf[11];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
  return String(buf);
}

String isoDateUTC() {
  time_t now = time(nullptr);
  struct tm ut;
  gmtime_r(&now, &ut);
  char buf[11];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02d", ut.tm_year + 1900, ut.tm_mon + 1, ut.tm_mday);
  return String(buf);
}

// ---------- HTTP ----------
bool httpGetString(const String& url, String& outBody, int& outCode) {
  WiFiClientSecure client;
  client.setInsecure();       // simple TLS (no CA bundle)
  client.setTimeout(15000);

  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setReuse(false);
  http.setTimeout(15000);
  http.addHeader("User-Agent", "Mozilla/5.0 (compatible; DuolingoChecker/1.0)");
  http.addHeader("Accept", "application/json, text/plain, */*");

  Serial.print("GET "); Serial.println(url);
  if (!http.begin(client, url)) {
    Serial.println("http.begin failed");
    outCode = -1000; return false;
  }

  outCode = http.GET();
  Serial.printf("HTTP status: %d (%s)\n", outCode, HTTPClient::errorToString(outCode).c_str());
  if (outCode > 0) {
    outBody = http.getString();
    Serial.printf("Body (%d bytes)\n", outBody.length());
  }
  http.end();
  return (outCode == 200);
}

// ---------- Python-equivalent logic ----------
bool did_complete_today_like_python(const String& body, bool debug, String todayLocal, String todayUTC) {
  // Duolingo JSON can be large → use a roomy DynamicJsonDocument
  DynamicJsonDocument doc(35000);

  DeserializationError err = deserializeJson(doc, body);
  if (err) {
    Serial.printf("JSON parse error: %s\n", err.c_str());
    return false;
  }

  JsonObject root = doc.as<JsonObject>();

  // Unwrap {"users":[{...}]}
  if (root.containsKey("users") && root["users"].is<JsonArray>()) {
    JsonArray users = root["users"].as<JsonArray>();
    if (users.size() > 0 && users[0].is<JsonObject>()) {  // ArduinoJson arrays use size(), not empty()
      root = users[0].as<JsonObject>();                   // :contentReference[oaicite:1]{index=1}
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
      if (strcmp(d, todayLocal.c_str()) == 0) {
        if (debug) Serial.printf("Calendar entry for local %s -> count=%d\n", d, count);
        if (count > 0) return true;
      }
    }
  }

  // 3) calendar: UTC (fallback)
  if (todayUTC != todayLocal) {
    if (root.containsKey("calendar") && root["calendar"].is<JsonArray>()) {
      JsonArray cal = root["calendar"].as<JsonArray>();
      for (JsonVariant v : cal) {
        if (!v.is<JsonObject>()) continue;
        const char* d = v["date"] | "";
        int count = v["count"] | 0;
        if (strcmp(d, todayUTC.c_str()) == 0) {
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
      if ((start && strcmp(start, todayLocal.c_str()) == 0) ||
          (end   && strcmp(end,   todayLocal.c_str())   == 0)) {
        return true;
      }
    }
  }

  // no evidence
  return false;
}

void setup() {
  Serial.begin(115200);
  delay(200);
  WiFi.onEvent(onWiFiEvent);

  if (!wifiConnect()) {
    Serial.println("WiFi failed to connect.");
    return;
  }

  // Timezone + NTP so local date is correct
  syncTimeLocal();
  String todayLocal = isoDateLocal();
  String todayUTC   = isoDateUTC();
  Serial.printf("Today local=%s  UTC=%s\n", todayLocal.c_str(), todayUTC.c_str());

  // Fetch Duolingo public endpoint (like your Python)
  String body; int code;
  String url = String(DUO_PUBLIC) + DUO_USER;

  bool ok = httpGetString(url, body, code);
  if (!ok) {
    Serial.println("HTTP failed.");
    return;
  }

  bool completed = did_complete_today_like_python(body, /*debug=*/true, todayLocal, todayUTC);
  Serial.printf("RESULT (python-equivalent): completed=%s\n", completed ? "true" : "false");
}

void loop() { /* no-op */ }
