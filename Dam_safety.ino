// ============================================================================
// 1. BLYNK 2.0 CREDENTIALS (MUST BE ABOVE #include <BlynkSimpleEsp8266.h>)
// ============================================================================
#define BLYNK_TEMPLATE_ID   "TMPL3pz3iE59i"
#define BLYNK_TEMPLATE_NAME "DamSafetyMonitor"
#define BLYNK_AUTH_TOKEN    "1sZBAGsDJfljIANqh7cJ-MCA3NkB6XAo"
#define BLYNK_PRINT Serial

#include <ESP8266WiFi.h>
#include <BlynkSimpleEsp8266.h>

// ============================================================================
// 2. ENTER YOUR WI-FI CREDENTIALS HERE (2.4 GHz Wi-Fi ONLY)
// ============================================================================
const char* WIFI_SSID = "WIFI NAME";
const char* WIFI_PASS = "WIFI PASSWORD";

// ============================================================================
// 3. PIN DEFINITIONS (MATCHING YOUR WORKING SENSOR WIRING)
// ============================================================================
#define TRIG_PIN       14   // D5 (GPIO14) - Existing Ultrasonic Trig
#define ECHO_PIN       12   // D6 (GPIO12) - Existing Ultrasonic Echo
#define MOISTURE_PIN   A0   // A0 (ADC0)   - Existing Soil Moisture

#define LED_RED_PIN    5    // D1 (GPIO5)  - Critical Seepage LED
#define LED_YELLOW_PIN 4    // D2 (GPIO4)  - High Water Level LED
#define LED_BLUE_PIN   13   // D7 (GPIO13) - Online / Heartbeat LED

// ============================================================================
// 4. CALIBRATION & THRESHOLDS
// ============================================================================
const int   ADC_DRY          = 820;   // Dry air/soil reading (~664-820)
const int   ADC_WET          = 340;   // Wet/submerged reading
const float DAM_HEIGHT_CM    = 40.0;  // Distance from sensor to empty bucket bottom
const float SEEPAGE_CRIT_PCT = 65.0;  // Red Alert threshold (%)
const float LEVEL_WARN_CM    = 25.0;  // Yellow Warning threshold (cm)

// State variables
int   rawMoisture     = 0;
float seepagePct      = 0.0;
float waterLevelCm    = 0.0;
int   latchedSeverity = 0; // 0 = Safe, 1 = Warning, 2 = Critical
int   lastSentSev     = 0;

unsigned long lastSensorMs    = 0;
unsigned long lastBlynkSendMs = 0;
unsigned long lastLedMs       = 0;
unsigned long lastWifiTryMs   = 0;
unsigned long lastCritEventMs = 0;
unsigned long lastWarnEventMs = 0;
uint8_t ledTick = 0;

// ============================================================================
// 5. BLYNK CALLBACKS (SYNC ON CONNECT & REMOTE RESET BUTTON V10)
// ============================================================================
BLYNK_CONNECTED() {
  Serial.println(F("[BLYNK] Connected to blynk.cloud!"));
  Blynk.virtualWrite(V5, 1); // Blue LED ON in dashboard
  Blynk.virtualWrite(V9, F("[SYS] DamSafetyMonitor Online\n"));
}

BLYNK_WRITE(V10) {
  if (param.asInt() == 1) {
    latchedSeverity = 0;
    lastSentSev     = 0;
    digitalWrite(LED_RED_PIN, LOW);
    digitalWrite(LED_YELLOW_PIN, LOW);
    Blynk.virtualWrite(V3, 0);
    Blynk.virtualWrite(V4, 0);
    Blynk.virtualWrite(V6, 0);
    Blynk.virtualWrite(V10, 0);
    Blynk.virtualWrite(V9, F("[RESET] Alarm cleared from dashboard\n"));
    Serial.println(F("[RESET] Alarm cleared!"));
  }
}

void setup() {
  Serial.begin(115200);

  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  pinMode(LED_RED_PIN, OUTPUT);
  pinMode(LED_YELLOW_PIN, OUTPUT);
  pinMode(LED_BLUE_PIN, OUTPUT);

  digitalWrite(TRIG_PIN, LOW);
  digitalWrite(LED_RED_PIN, LOW);
  digitalWrite(LED_YELLOW_PIN, LOW);
  digitalWrite(LED_BLUE_PIN, LOW);

  // Non-blocking Wi-Fi & Blynk setup
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Blynk.config(BLYNK_AUTH_TOKEN, "blynk.cloud", 80);

  Serial.println(F("\n[BOOT] Connecting to Wi-Fi & Blynk..."));
}

void loop() {
  unsigned long now = millis();

  // 1. Non-blocking Wi-Fi & Blynk reconnect every 5 seconds
  if (WiFi.status() != WL_CONNECTED) {
    if (now - lastWifiTryMs >= 5000) {
      lastWifiTryMs = now;
      Serial.println(F("[WIFI] Waiting for Wi-Fi..."));
      WiFi.begin(WIFI_SSID, WIFI_PASS);
    }
  } else if (!Blynk.connected()) {
    if (now - lastWifiTryMs >= 5000) {
      lastWifiTryMs = now;
      Blynk.connect(250); // 250ms non-blocking attempt
    }
  }

  // 2. Read sensors every 500ms
  if (now - lastSensorMs >= 500) {
    lastSensorMs = now;

    // Ultrasonic Water Level
    digitalWrite(TRIG_PIN, LOW);
    delayMicroseconds(2);
    digitalWrite(TRIG_PIN, HIGH);
    delayMicroseconds(10);
    digitalWrite(TRIG_PIN, LOW);
    long duration = pulseIn(ECHO_PIN, HIGH, 20000);
    if (duration > 0) {
      float distance = duration * 0.0343 / 2.0;
      waterLevelCm = constrain(DAM_HEIGHT_CM - distance, 0.0, 200.0);
    }

    // Capacitive Soil Moisture (Seepage)
    rawMoisture = analogRead(MOISTURE_PIN);
    float pct = (float)(ADC_DRY - rawMoisture) * 100.0 / (float)(ADC_DRY - ADC_WET);
    seepagePct = constrain(pct, 0.0, 100.0);

    // Priority Evaluation: Critical (2) > Warning (1) > Safe (0)
    int currentSev = 0;
    if (seepagePct >= SEEPAGE_CRIT_PCT) {
      currentSev = 2;
    } else if (waterLevelCm >= LEVEL_WARN_CM) {
      currentSev = 1;
    }

    if (currentSev > latchedSeverity) {
      latchedSeverity = currentSev;
    }

    // Trigger immediate push alert on new severity escalation (60s debounce)
    if (latchedSeverity != lastSentSev && Blynk.connected()) {
      lastSentSev = latchedSeverity;
      if (latchedSeverity == 2 && (lastCritEventMs == 0 || now - lastCritEventMs >= 60000)) {
        lastCritEventMs = now;
        Blynk.logEvent("seepage_breach", F("CRITICAL: Seepage breach detected!"));
        Blynk.virtualWrite(V9, F("[CRITICAL] Seepage breach!\n"));
      } else if (latchedSeverity == 1 && (lastWarnEventMs == 0 || now - lastWarnEventMs >= 60000)) {
        lastWarnEventMs = now;
        Blynk.logEvent("water_level_warn", F("WARNING: Reservoir water level high!"));
        Blynk.virtualWrite(V9, F("[WARNING] High water level!\n"));
      }
    }
  }

  // 3. Local LED controller every 100ms (works even if Wi-Fi drops)
  if (now - lastLedMs >= 100) {
    lastLedMs = now;
    ledTick = (ledTick + 1) % 20;

    if (latchedSeverity == 2) {
      digitalWrite(LED_RED_PIN, (ledTick % 2 == 0) ? HIGH : LOW); // Fast blink
      digitalWrite(LED_YELLOW_PIN, LOW);                          // Force Yellow OFF
    } else if (latchedSeverity == 1) {
      digitalWrite(LED_RED_PIN, LOW);
      digitalWrite(LED_YELLOW_PIN, (ledTick < 10) ? HIGH : LOW);  // Slow pulse
    } else {
      digitalWrite(LED_RED_PIN, LOW);
      digitalWrite(LED_YELLOW_PIN, LOW);
    }

    if (Blynk.connected()) {
      digitalWrite(LED_BLUE_PIN, (ledTick == 0 || ledTick == 2) ? HIGH : LOW); // Online heartbeat
    } else {
      digitalWrite(LED_BLUE_PIN, (ledTick < 10) ? HIGH : LOW);                 // Offline slow blink
    }
  }

  // 4. Push live sensor values to Blynk gauges every 2 seconds
  if (Blynk.connected() && (now - lastBlynkSendMs >= 2000)) {
    lastBlynkSendMs = now;
    Blynk.virtualWrite(V0, rawMoisture);
    Blynk.virtualWrite(V1, seepagePct);
    Blynk.virtualWrite(V2, waterLevelCm);
    Blynk.virtualWrite(V3, (latchedSeverity == 2) ? 1 : 0);
    Blynk.virtualWrite(V4, (latchedSeverity == 1) ? 1 : 0);
    Blynk.virtualWrite(V5, 1);
    Blynk.virtualWrite(V6, latchedSeverity);
    Blynk.virtualWrite(V7, WiFi.RSSI());
    Blynk.virtualWrite(V8, now / 1000);

    Serial.printf("Level: %.1f cm | Seepage: %.1f%% (Raw %d) | Sev: %d\n",
                  waterLevelCm, seepagePct, rawMoisture, latchedSeverity);
  }

  if (Blynk.connected()) {
    Blynk.run();
  }
  yield();
}