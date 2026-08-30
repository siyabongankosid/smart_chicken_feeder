#include <Arduino.h>
#include <ESP32Servo.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <time.h>
#include <Wire.h>
#include <VL53L0X.h>

// ── Pin Definitions ───────────────────────────────────────────────
const int servoPin  = 13;
const int buzzerPin = 25;
const int debugLED  = 2;

// ── VL53L0X sensor ────────────────────────────────────────────────
VL53L0X sensor;

// ── WiFi & API Config ─────────────────────────────────────────────
const char* ssid     = "La_Fibre_dOrange_BDF8";
const char* password = "P3995RZGENU2A4DZFZ";
const char* API_BASE  = "http://646e-196-127-117-211.ngrok-free.app";
const char* API_TOKEN = "1|eRdfLtJWhANwRV4fXmAvJI2Ch8p6FfCT8UkDVkqla3087232";

// ── Servo ─────────────────────────────────────────────────────────
Servo myServo;

// ── Settings (fetched from Laravel) ──────────────────────────────
bool scheduleEnabled   = false;
bool autoRefillEnabled = false;
int  scheduleHour      = 8;
int  scheduleMinute    = 0;
int  scheduleThreshold = 40;
int  lowLevelThreshold = 15;

// ── Timing ────────────────────────────────────────────────────────
unsigned long lastSettingsFetch = 0;
unsigned long lastLevelPost     = 0;
unsigned long lastDispenseTime  = 0;
const unsigned long SETTINGS_INTERVAL = 30000;
const unsigned long LEVEL_INTERVAL    = 30000;
const unsigned long DISPENSE_COOLDOWN = 30000;
bool dispensedRecently = false;

// ── Scheduled feed tracking ───────────────────────────────────────
bool scheduledFedToday = false;
int  lastCheckedDay    = -1;

// ── Function Prototypes ───────────────────────────────────────────
long  readDistanceCm();
void  dispenseFood(int durationSeconds, const char* trigger);
float distanceToFoodLevelPercent(long cm);
void  fetchSettings();
void  postFeedLevel(float levelPercent);
void  connectWiFi();
void  syncTime();
void  getCurrentTime(int &hour, int &minute, int &day);

// ─────────────────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);

  pinMode(buzzerPin, OUTPUT);
  pinMode(debugLED,  OUTPUT);
  digitalWrite(buzzerPin, LOW);
  digitalWrite(debugLED,  LOW);

  myServo.attach(servoPin);
  myServo.write(0);

  // ── Init VL53L0X ──
  Wire.begin(21, 22); // SDA, SCL
  sensor.setTimeout(500);
  if (!sensor.init()) {
    Serial.println("❌ VL53L0X not found! Check wiring.");
    while (1); // stop here if sensor not found
  }
  sensor.startContinuous(); // keep taking readings
  Serial.println("✅ VL53L0X ready");

  Serial.println("=== SMART CHICKEN FEEDER ===");

  connectWiFi();
  syncTime();
  fetchSettings();
}

// ─────────────────────────────────────────────────────────────────
void loop() {
  unsigned long now = millis();
int dH, dM, dD;
getCurrentTime(dH, dM, dD);
Serial.printf("🕐 Current time: %02d:%02d | Schedule: %02d:%02d\n", 
              dH, dM, scheduleHour, scheduleMinute);

  long cm = readDistanceCm();
  float levelPercent = distanceToFoodLevelPercent(cm);

  Serial.printf("Distance: %ld cm | Level: %.1f%%\n", cm, levelPercent);

  // ── Buzzer alert ──
 if (levelPercent <= 10) {  // buzzes when food is at or below 10%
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
      dispenseFood(2, "AUTO_REFILL");
    }
  }

  // ── SCHEDULED MODE ──
  if (scheduleEnabled && !dispensedRecently) {
    int currentHour, currentMinute, currentDay;
    getCurrentTime(currentHour, currentMinute, currentDay);

    if (currentDay != lastCheckedDay) {
      scheduledFedToday = false;
      lastCheckedDay = currentDay;
    }

    if (!scheduledFedToday &&
        currentHour   == scheduleHour &&
        currentMinute == scheduleMinute) {

      if (levelPercent < scheduleThreshold) {
        Serial.printf("🕐 SCHEDULED FEED: %02d:%02d, level %.1f%%\n",
                      scheduleHour, scheduleMinute, levelPercent);
        dispenseFood(2, "SCHEDULED");
      } else {
        Serial.printf("🕐 SCHEDULED: Skipped - level %.1f%% above threshold\n", levelPercent);
      }
      scheduledFedToday = true;
    }
  }

  // ── Fetch settings every 10s ──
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
// VL53L0X returns distance in mm — convert to cm and average
long readDistanceCm() {
  long total = 0;
  int valid  = 0;
  long readings[5];
  int count = 0;

  for (int i = 0; i < 5; i++) {
    long mm = sensor.readRangeContinuousMillimeters();
    if (!sensor.timeoutOccurred() && mm < 8000) {
      readings[count++] = mm / 10; // store in cm
    }
    delay(10);
  }

  if (count == 0) return 400;

  // Sort readings
  for (int i = 0; i < count - 1; i++)
    for (int j = 0; j < count - i - 1; j++)
      if (readings[j] > readings[j+1]) {
        long tmp = readings[j];
        readings[j] = readings[j+1];
        readings[j+1] = tmp;
      }

  // Drop lowest and highest, average the middle
  // This removes outliers caused by chicken heads
  int start = count > 2 ? 1 : 0;
  int end   = count > 2 ? count - 1 : count;
  for (int i = start; i < end; i++) {
    total += readings[i];
    valid++;
  }

  return valid > 0 ? total / valid : 400;
}

// ─────────────────────────────────────────────────────────────────
float distanceToFoodLevelPercent(long cm) {
  const int EMPTY_CM = 32; // adjust to your container
  const int FULL_CM  = 24;  // adjust to your container
  float percent = 100.0 - ((float)(cm - FULL_CM) / (EMPTY_CM - FULL_CM) * 100.0);
  if (percent < 0)   percent = 0;
  if (percent > 100) percent = 100;
  return percent;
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
    Serial.println("\n❌ WiFi failed - running offline.");
  }
}

// ─────────────────────────────────────────────────────────────────
void syncTime() {
  Serial.println("Syncing time via NTP...");
  // UTC+1 for Morocco (3600 seconds offset)
  configTime(3600, 0, "pool.ntp.org", "time.nist.gov");

  struct tm timeinfo;
  int attempts = 0;
  while (!getLocalTime(&timeinfo) && attempts < 20) {
    delay(500);
    Serial.print(".");
    attempts++;
  }

  if (getLocalTime(&timeinfo)) {
    Serial.printf("\n✅ Time synced: %02d:%02d:%02d\n",
                  timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
  } else {
    Serial.println("\n❌ Time sync failed.");
  }
}

// ─────────────────────────────────────────────────────────────────
void getCurrentTime(int &hour, int &minute, int &day) {
  struct tm timeinfo;
  if (getLocalTime(&timeinfo)) {
    hour   = timeinfo.tm_hour;
    minute = timeinfo.tm_min;
    day    = timeinfo.tm_yday;
  } else {
    unsigned long totalMinutes = millis() / 60000;
    hour   = (totalMinutes / 60) % 24;
    minute = totalMinutes % 60;
    day    = totalMinutes / 1440;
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
    Serial.println("📥 Settings: " + body);

    JsonDocument doc;
    deserializeJson(doc, body);

    scheduleEnabled   = doc["schedule_enabled"]   | false;
    autoRefillEnabled = doc["auto_refill_enabled"] | false;
    lowLevelThreshold = doc["low_level_threshold"] | 15;
    scheduleThreshold = doc["schedule_threshold"]  | 40;

    const char* timeStr = doc["scheduled_time"] | "08:00:00";
    if (timeStr) {
      const char* timePart = strchr(timeStr, 'T');
      if (timePart) {
        timePart++;
        sscanf(timePart, "%d:%d", &scheduleHour, &scheduleMinute);
      } else {
        sscanf(timeStr, "%d:%d", &scheduleHour, &scheduleMinute);
      }
      Serial.printf("⏰ Schedule: %02d:%02d | Threshold: %d%%\n",
                    scheduleHour, scheduleMinute, scheduleThreshold);
    }

    Serial.printf("🔧 Mode: %s | Low threshold: %d%%\n",
                  scheduleEnabled ? "Scheduled" : (autoRefillEnabled ? "Auto-refill" : "Off"),
                  lowLevelThreshold);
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

  if (WiFi.status() != WL_CONNECTED) return;

  HTTPClient http;
  String url = String(API_BASE) + "/api/dispense-event";
  http.begin(url);
  http.addHeader("Authorization", String("Bearer ") + API_TOKEN);
  http.addHeader("Content-Type",  "application/json");
  http.addHeader("Accept",        "application/json");
  http.addHeader("ngrok-skip-browser-warning", "true");

  long cm = readDistanceCm();
  float level = distanceToFoodLevelPercent(cm);

  String body = "{\"trigger\":\"" + String(trigger) +
                "\",\"level_percent\":" + String(level, 1) + "}";
  int code = http.POST(body);
  Serial.printf("📤 Dispense event posted → HTTP %d\n", code);
  http.end();
}
