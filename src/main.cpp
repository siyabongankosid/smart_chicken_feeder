#include <Arduino.h>
#include <ESP32Servo.h>

// Pin Definitions
const int trigPin = 27;
const int echoPin = 26;
const int servoPin = 15;
const int buzzerPin = 25;
const int debugLED = 2;   // Built-in LED on ESP32 (GPIO 2)

// Create servo object
Servo myServo;

// Feed management
bool dispensedRecently = false;
unsigned long lastDispenseTime = 0;
const unsigned long dispenseCooldown = 10000;  // 10 seconds between dispenses

// Function prototypes (declare before use)
long microsecondsToInches(long microseconds);
long microsecondsToCentimeters(long microseconds);
void dispenseFood(int durationSeconds);

void setup() {
  Serial.begin(115200);
  
  // Initialize pins
  pinMode(trigPin, OUTPUT);
  pinMode(echoPin, INPUT);
  pinMode(buzzerPin, OUTPUT);
  pinMode(debugLED, OUTPUT);
  digitalWrite(buzzerPin, LOW);
  digitalWrite(debugLED, LOW);
  
  // Attach servo and set to closed position (0°)
  myServo.attach(servoPin);
  myServo.write(0);       // 0° = closed, no food released
  
  Serial.println("=== SMART CHICKEN FEEDER ===");
  Serial.println("ESP32 + Ultrasonic + Servo + Buzzer");
  Serial.println("================================");
}

void loop() {
  long duration, inches, cm;
  
  // --- Read ultrasonic sensor ---
  digitalWrite(trigPin, LOW);
  delayMicroseconds(2);
  digitalWrite(trigPin, HIGH);
  delayMicroseconds(10);
  digitalWrite(trigPin, LOW);
  
  duration = pulseIn(echoPin, HIGH);
  inches = microsecondsToInches(duration);
  cm = microsecondsToCentimeters(duration);
  
  // --- Buzzer alert (distance > 100 cm) ---
  if (cm > 100) {
    digitalWrite(buzzerPin, HIGH);
    digitalWrite(debugLED, HIGH);
    Serial.print("⚠️ BUZZER ON - Distance: ");
    Serial.print(cm);
    Serial.println(" cm (over 100cm)");
  } else {
    digitalWrite(buzzerPin, LOW);
    digitalWrite(debugLED, LOW);
    Serial.print("✅ Buzzer OFF - Distance: ");
    Serial.print(cm);
    Serial.println(" cm");
  }
  
  // --- Servo dispensing logic (threshold = 20 cm) ---
  if (cm > 20 && !dispensedRecently) {
    Serial.println("🍗 LOW FEED LEVEL! Dispensing food...");
    dispenseFood(2);            // Open servo for 2 seconds
    lastDispenseTime = millis();
    dispensedRecently = true;
  }
  
  // Reset cooldown flag after the cooldown period
  if (dispensedRecently && (millis() - lastDispenseTime >= dispenseCooldown)) {
    dispensedRecently = false;
    Serial.println("✅ Cooldown finished – ready to dispense again if needed.");
  }
  
  // --- Print readings ---
  Serial.print("  → ");
  Serial.print(inches);
  Serial.print(" inches, ");
  Serial.print(cm);
  Serial.println(" cm");
  Serial.println("---------------------------");
  
  delay(1000);
}

// Function to convert microseconds to inches
long microsecondsToInches(long microseconds) {
  return microseconds / 74 / 2;
}

// Function to convert microseconds to centimeters
long microsecondsToCentimeters(long microseconds) {
  return microseconds / 29 / 2;
}

// Function to release food using the servo
void dispenseFood(int durationSeconds) {
  myServo.write(90);           // 90° = open position (release food)
  Serial.println("Servo OPEN - food releasing...");
  delay(durationSeconds * 1000);
  myServo.write(0);            // Back to closed position
  Serial.println("Servo CLOSED - dispensing finished");
}