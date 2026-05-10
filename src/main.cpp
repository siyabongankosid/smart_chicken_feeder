#include <Arduino.h>
#include <ESP32Servo.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

// ── Pin Definitions ───────────────────────────────────────────────
const int trigPin   = 27;
const int echoPin   = 26;
const int servoPin  = 15;
const int buzzerPin = 25;
const int debugLED  = 2;

// ── WiFi & API Config ─────────────────────────────────────────────
const char* ssid        = "Wokwi-GUEST";
const char* password    = "";
const char* API_BASE    = "http://3330-196-117-47-159.ngrok-free.app";
const char* API_TOKEN   = "1|eRdfLtJWhANwRV4fXmAvJI2Ch8p6FfCT8UkDVkqla3087232";

// ── Servo ─────────────────────────────────────────────────────────
Servo myServo;

// ── Settings (fetched from Laravel) ──────────────────────────────
bool  scheduleEnabled   = false;
bool  autoRefillEnabled = false;
int   scheduleHour      = 8;
int   scheduleMinute    = 0;
int   scheduleThreshold = 40;   // only dispense if level below this %
int   lowLevelThreshold = 15;   // auto-refill trigger %

// ── Timing ────────────────────────────────────────────────────────
unsigned long lastSettingsFetch  = 0;
unsigned long lastLevelPost      = 0;
unsigned long lastDispenseTime   = 0;
const unsigned long SETTINGS_INTERVAL = 60000;  // fetch settings every 60s
const unsigned long LEVEL_INTERVAL    = 30000;  // post level every 30s
const unsigned long DISPENSE_COOLDOWN = 300000; // 5 min between dispenses
bool dispensedRecently = false;

// ── Scheduled feed tracking ───────────────────────────────────────
bool scheduledFedToday = false;
int  lastCheckedDay    = -1;

// ── Function Prototypes ───────────────────────────────────────────
long  microsecondsToInches(long microseconds);
long  microsecondsToCentimeters(long microseconds);
void  dispenseFood(int durationSeconds, const char* trigger);
float distanceTofoodLevelPercent(long cm);
void  fetchSettings();
void  postFeedLevel(float levelPercent);
void  connectWiFi();
void  getCurrentTime(int &hour, int &minute, int &day);

// ─────────────────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);

  pinMode(trigPin,   OUTPUT);
  pinMode(echoPin,   INPUT);
  pinMode(buzzerPin, OUTPUT);
  pinMode(debugLED,  OUTPUT);
  digitalWrite(buzzerPin, LOW);
  digitalWrite(debugLED,  LOW);

  myServo.attach(servoPin);
  myServo.write(0);

  Serial.println("=== SMART CHICKEN FEEDER ===");

  connectWiFi();

  // Fetch settings immediately on boot
  fetchSettings();
}

// ─────────────────────────────────────────────────────────────────
void loop() {
  unsigned long now = millis();

  // ── Read ultrasonic sensor ──
  digitalWrite(trigPin, LOW);
  delayMicroseconds(2);
  digitalWrite(trigPin, HIGH);
  delayMicroseconds(10);
  digitalWrite(trigPin, LOW);

  long duration = pulseIn(echoPin, HIGH);
  long cm       = microsecondsToCentimeters(duration);
  long inches   = microsecondsToInches(duration);
  float levelPercent = distanceTofoodLevelPercent(cm);

  Serial.printf("Distance: %ld cm (%ld in) | Level: %.1f%%\n", cm, inches, levelPercent);

  // ── Buzzer alert (container critically empty > 100cm) ──
  if (cm > 100) {
    digitalWrite(buzzerPin, HIGH);
    digitalWrite(debugLED,  HIGH);
    Serial.println("⚠️  BUZZER ON - Container critically empty!");
  } else {
    digitalWrite(buzzerPin, LOW);
    digitalWrite(debugLED,  LOW);
  }

  // ── Cooldown reset ──
  if (dispensedRecently && (now - lastDispenseTime >= DISPENSE_COOLDOWN)) {
    dispensedRecently = false;
    Serial.println("✅ Cooldown finished - ready to dispense again.");
  }

  // ── AUTO-REFILL MODE ──
  if (autoRefillEnabled && !dispensedRecently) {
    if (levelPercent < lowLevelThreshold) {
      Serial.printf("🍗 AUTO-REFILL: Level %.1f%% below threshold %d%%\n",
                    levelPercent, lowLevelThreshold);
      dispenseFood(2, "auto");
    }
  }

  // ── SCHEDULED MODE ──
  if (scheduleEnabled && !dispensedRecently) {
    int currentHour, currentMinute, currentDay;
    getCurrentTime(currentHour, currentMinute, currentDay);

    // Reset daily flag at midnight
    if (currentDay != lastCheckedDay) {
      scheduledFedToday = false;
      lastCheckedDay = currentDay;
    }

    if (!scheduledFedToday &&
        currentHour   == scheduleHour &&
        currentMinute == scheduleMinute) {

      if (levelPercent < scheduleThreshold) {
        Serial.printf("🕐 SCHEDULED FEED: Time match %02d:%02d, level %.1f%% below threshold %d%%\n",
                      scheduleHour, scheduleMinute, levelPercent, scheduleThreshold);
        dispenseFood(2, "scheduled");
        scheduledFedToday = true;
      } else {
        Serial.printf("🕐 SCHEDULED FEED: Skipped - level %.1f%% above threshold %d%%\n",
                      levelPercent, scheduleThreshold);
        scheduledFedToday = true; // still mark as checked so it doesn't retry every second
      }
    }
  }

  // ── Fetch settings every 60s ──
  if (now - lastSettingsFetch >= SETTINGS_INTERVAL) {
    fetchSettings();
    lastSettingsFetch = now;
  }

  // ── Post feed level every 30s ──
  if (now - lastLevelPost >= LEVEL_INTERVAL) {
    postFeedLevel(levelPercent);
    lastLevelPost = now;
  }

  Serial.println("---------------------------");
  delay(1000);
}

// ─────────────────────────────────────────────────────────────────
void connectWiFi() {
  Serial.printf("Connecting to WiFi: %s\n", ssid);
  WiFi.begin(ssid, password);

  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 20) {
    delay(500);
    Serial.print(".");
    attempts++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("\n✅ WiFi connected! IP: %s\n", WiFi.localIP().toString().c_str());
  } else {
    Serial.println("\n❌ WiFi failed - running in offline mode.");
  }
}

// ─────────────────────────────────────────────────────────────────
void fetchSettings() {
  if (WiFi.status() != WL_CONNECTED) return;

  HTTPClient http;
  String url = String(API_BASE) + "/api/settings";
  http.begin(url);
  http.addHeader("Authorization", String("Bearer ") + API_TOKEN);
  http.addHeader("Accept", "application/json");
  http.addHeader("ngrok-skip-browser-warning", "true");

  int code = http.GET();
  if (code == 200) {
    String body = http.getString();
    Serial.println("📥 Settings fetched: " + body);

    JsonDocument doc;
    deserializeJson(doc, body);

    scheduleEnabled    = doc["schedule_enabled"]    | false;
    autoRefillEnabled  = doc["auto_refill_enabled"] | false;
    lowLevelThreshold  = doc["low_level_threshold"] | 15;
    scheduleThreshold  = doc["schedule_threshold"]  | 40;

    // Parse "HH:MM:SS" time string
    const char* timeStr = doc["scheduled_time"] | "08:00:00";
    if (timeStr) {
      sscanf(timeStr, "%d:%d", &scheduleHour, &scheduleMinute);
      Serial.printf("⏰ Schedule set to %02d:%02d\n", scheduleHour, scheduleMinute);
    }
  } else {
    Serial.printf("❌ Settings fetch failed: HTTP %d\n", code);
  }
  http.end();
}

// ─────────────────────────────────────────────────────────────────
void postFeedLevel(float levelPercent) {
  if (WiFi.status() != WL_CONNECTED) return;

  HTTPClient http;
  String url = String(API_BASE) + "/api/feed-level";
  http.begin(url);
  http.addHeader("Authorization", String("Bearer ") + API_TOKEN);
  http.addHeader("Content-Type",  "application/json");
  http.addHeader("Accept",        "application/json");
  http.addHeader("ngrok-skip-browser-warning", "true");

  String body = "{\"level_percent\":" + String(levelPercent, 1) + "}";
  int code = http.POST(body);
  Serial.printf("📤 Level posted (%.1f%%) → HTTP %d\n", levelPercent, code);
  http.end();
}

// ─────────────────────────────────────────────────────────────────
void dispenseFood(int durationSeconds, const char* trigger) {
  myServo.write(90);
  Serial.println("🔓 Servo OPEN - dispensing...");
  delay(durationSeconds * 1000);
  myServo.write(0);
  Serial.println("🔒 Servo CLOSED");

  lastDispenseTime  = millis();
  dispensedRecently = true;

  // POST dispense event to Laravel
  if (WiFi.status() != WL_CONNECTED) return;

  HTTPClient http;
  String url = String(API_BASE) + "/api/dispense-event";
  http.begin(url);
  http.addHeader("Authorization", String("Bearer ") + API_TOKEN);
  http.addHeader("Content-Type",  "application/json");
  http.addHeader("Accept",        "application/json");
  http.addHeader("ngrok-skip-browser-warning", "true");

  // Read level again for the log
  digitalWrite(trigPin, LOW);  delayMicroseconds(2);
  digitalWrite(trigPin, HIGH); delayMicroseconds(10);
  digitalWrite(trigPin, LOW);
  long dur = pulseIn(echoPin, HIGH);
  float level = distanceTofoodLevelPercent(microsecondsToCentimeters(dur));

  String body = "{\"trigger\":\"" + String(trigger) +
                "\",\"level_percent\":" + String(level, 1) + "}";
  int code = http.POST(body);
  Serial.printf("📤 Dispense event posted → HTTP %d\n", code);
  http.end();
}

// ─────────────────────────────────────────────────────────────────
// Converts distance to food level %
// 0 cm  = full  (100%)
// 30 cm = empty (0%)
float distanceTofoodLevelPercent(long cm) {
  const int EMPTY_CM = 30;
  const int FULL_CM  = 0;
  float percent = 100.0 - ((float)(cm - FULL_CM) / (EMPTY_CM - FULL_CM) * 100.0);
  if (percent < 0)   percent = 0;
  if (percent > 100) percent = 100;
  return percent;
}

// ─────────────────────────────────────────────────────────────────
void getCurrentTime(int &hour, int &minute, int &day) {
  // Wokwi doesn't have NTP so we simulate time using millis()
  // millis() / 1000 = seconds since boot
  // Adjust START_HOUR to match your test time
  const int START_HOUR   = 7;  // boot time hour
  const int START_MINUTE = 58; // boot time minute

  unsigned long totalSeconds  = millis() / 1000;
  unsigned long totalMinutes  = (START_HOUR * 60 + START_MINUTE) + (totalSeconds / 60);

  hour   = (totalMinutes / 60) % 24;
  minute = totalMinutes % 60;
  day    = totalMinutes / 1440; // changes every 24h
}

// ─────────────────────────────────────────────────────────────────
long microsecondsToInches(long microseconds) {
  return microseconds / 74 / 2;
}

long microsecondsToCentimeters(long microseconds) {
  return microseconds / 29 / 2;
}