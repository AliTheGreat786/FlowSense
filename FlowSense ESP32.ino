#include <ESP32Servo.h>
#include <math.h>
#include <WiFi.h>
#include <WebServer.h>

/* =========================================================
   🔧 USER-ADJUSTABLE PARAMETERS
   ========================================================= */

// ----- SERVO ANGLES (degrees) -----
const int SERVO_CLOSED_ANGLE = 165;   // Valve fully closed
const int SERVO_LOW_DRIP     = 135;   // Small drip
const int SERVO_HIGH_DRIP    = 100;   // Strong drip

// ----- TEMPERATURE THRESHOLDS (°F) -----
const float PIPE_TEMP_LOW_RISK_F   = 75.0; // Start dripping
const float PIPE_TEMP_HIGH_RISK_F  = 60.0; // More drip
const float PIPE_TEMP_FREEZE_F     = 32.0; // Emergency full open
const float AIR_TEMP_COLD_F        = 45.0; // Cold air influence

// ----- SAMPLING -----
const unsigned long SAMPLE_INTERVAL_MS = 5000; // 5 seconds

// ----- THERMISTOR VALUES -----
const float SERIES_RESISTOR = 10000;
const float NOMINAL_RESISTANCE = 10000;
const float NOMINAL_TEMPERATURE_C = 25;
const float BETA_COEFFICIENT = 3950;

// ----- RISK WEIGHTS (optional tuning) -----
const float PIPE_WEIGHT  = 0.4;
const float AIR_WEIGHT   = 0.3;
const float RATE_WEIGHT  = 0.2;
const float DELTA_WEIGHT = 0.1;

// ----- WIFI (HOTSPOT SETTINGS) -----
const char* WIFI_SSID = "Nasir's S22";
const char* WIFI_PASS = "bxva2390";

/* =========================================================
   ⚠️ DO NOT EDIT BELOW UNLESS YOU KNOW WHAT YOU'RE DOING
   ========================================================= */

// ----- PINS -----
#define THERM_PIPE 34
#define THERM_AIR  36
#define SERVO_PIN  18

Servo valveServo;
WebServer server(80);

// ----- STATE VARIABLES -----
unsigned long lastSampleTime = 0;
float lastPipeTemp = NAN;
int lastServoAngle = SERVO_CLOSED_ANGLE;

// ----- WEB VARIABLES -----
float webPipeTemp = 0;
float webAirTemp  = 0;
String webRisk    = "LOW";

// ----- HELPER FUNCTIONS -----
float clamp(float x, float a, float b) {
  return max(a, min(b, x));
}

// ----- THERMISTOR READ (°F) -----
float readThermistorF(int pin) {
  int adc = analogRead(pin);
  adc = constrain(adc, 1, 4094);

  float resistance = SERIES_RESISTOR * (4095.0 / adc - 1.0);

  float steinhart = log(resistance / NOMINAL_RESISTANCE);
  steinhart /= BETA_COEFFICIENT;
  steinhart += 1.0 / (NOMINAL_TEMPERATURE_C + 273.15);
  steinhart = 1.0 / steinhart - 273.15;

  return steinhart * 9.0 / 5.0 + 32.0;
}

// ----- SERVO CONTROL -----
void moveServo(int angle) {
  if (angle == lastServoAngle) return;

  valveServo.attach(SERVO_PIN, 1000, 2000);
  valveServo.write(angle);
  delay(400);
  valveServo.detach();

  lastServoAngle = angle;
}

// ----- WEB PAGE -----
void handleRoot() {
  String riskClass = "low";
  if (webRisk == "MEDIUM") riskClass = "medium";
  if (webRisk == "HIGH")   riskClass = "high";

  String html = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Pipe Freeze Monitor</title>
<style>
body { background:#0f172a; color:white; font-family:Arial; text-align:center; padding:20px; }
.card { background:#1e293b; border-radius:14px; padding:20px; margin:15px auto; max-width:320px; }
.value { font-size:2.2em; }
.low { color:#22c55e; }
.medium { color:#facc15; }
.high { color:#ef4444; }
</style>
<meta http-equiv="refresh" content="5">
</head>
<body>
<h1>❄️ Pipe Freeze Monitor</h1>
<div class="card"><h3>Pipe Temperature</h3><div class="value">)rawliteral";

  html += String(webPipeTemp, 1) + " °F";
  html += R"rawliteral(</div></div>
<div class="card"><h3>Air Temperature</h3><div class="value">)rawliteral";
  html += String(webAirTemp, 1) + " °F";
  html += R"rawliteral(</div></div>
<div class="card"><h3>Freeze Risk</h3><div class="value )rawliteral";
  html += riskClass + "\">" + webRisk;
  html += R"rawliteral(</div></div></body></html>)rawliteral";

  server.send(200, "text/html", html);
}

// ----- SETUP -----
void setup() {
  Serial.begin(115200);

  valveServo.attach(SERVO_PIN, 1000, 2000);
  valveServo.write(SERVO_CLOSED_ANGLE);
  delay(500);
  valveServo.detach();

  Serial.println("❄️ Pipe Freeze Protection System READY");

  // ----- CONNECT WIFI -----
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Connecting to WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\n✅ WiFi connected!");
  Serial.print("🌐 Open browser to: ");
  Serial.println(WiFi.localIP());

  // ----- START SERVER -----
  server.on("/", handleRoot);
  server.begin();
}

// ----- LOOP -----
void loop() {
  // ----- CHECK SERIAL INPUT -----
  if (Serial.available()) {
    char c = Serial.read();
    if (c == '+') {  // reset servo to closed
      Serial.println("🔄 Resetting servo to closed position");
      moveServo(SERVO_CLOSED_ANGLE);
      webRisk = "LOW"; // update web display
    }
    else if (c == '-') { // manual high-risk override
      Serial.println("⚡ Setting servo to HIGH RISK mode");
      moveServo(SERVO_HIGH_DRIP);
      webRisk = "HIGH"; // update web display
    }
  }

  // ----- SAMPLE TEMP -----
  if (millis() - lastSampleTime < SAMPLE_INTERVAL_MS) {
    server.handleClient(); // still handle web requests
    return;
  }
  lastSampleTime = millis();

  float pipeTemp = readThermistorF(THERM_PIPE);
  float airTemp  = readThermistorF(THERM_AIR);

  float dTdt = 0;
  if (!isnan(lastPipeTemp)) {
    dTdt = (pipeTemp - lastPipeTemp) / (SAMPLE_INTERVAL_MS / 1000.0);
  }
  lastPipeTemp = pipeTemp;

  float deltaT = pipeTemp - airTemp;

  // ----- HARD FREEZE OVERRIDE -----
  if (pipeTemp <= PIPE_TEMP_FREEZE_F) {
    moveServo(SERVO_HIGH_DRIP);
    webRisk = "HIGH";
    Serial.println("🚨 FREEZE RISK — FULL DRIP");
  }
  // ----- DIRECT TEMP CONTROL -----
  else if (pipeTemp <= PIPE_TEMP_HIGH_RISK_F) {
    moveServo(SERVO_HIGH_DRIP);
    webRisk = "MEDIUM";
  }
  else if (pipeTemp <= PIPE_TEMP_LOW_RISK_F) {
    moveServo(SERVO_LOW_DRIP);
    webRisk = "MEDIUM";
  }
  else {
    moveServo(SERVO_CLOSED_ANGLE);
    webRisk = "LOW";
  }

  // ----- OPTIONAL RISK SCORE (EXTRA SAFETY) -----
  float pipeRisk = clamp((PIPE_TEMP_LOW_RISK_F - pipeTemp) / 6.0, 0, 1);
  float airRisk  = clamp((AIR_TEMP_COLD_F - airTemp) / 15.0, 0, 1);
  float rateRisk = clamp(-dTdt / 0.05, 0, 1);
  float deltaRisk = clamp(deltaT / 20.0, 0, 1);
  float riskScore =
      PIPE_WEIGHT  * pipeRisk +
      AIR_WEIGHT   * airRisk +
      RATE_WEIGHT  * rateRisk +
      DELTA_WEIGHT * deltaRisk;

  // ----- UPDATE WEB VARIABLES -----
  webPipeTemp = pipeTemp;
  webAirTemp  = airTemp;

  // ----- DEBUG OUTPUT -----
  Serial.print("Pipe: "); Serial.print(pipeTemp);
  Serial.print(" F | Air: "); Serial.print(airTemp);
  Serial.print(" F | dT/dt: "); Serial.print(dTdt, 3);
  Serial.print(" | Risk: "); Serial.println(riskScore, 2);

  // ----- HANDLE WEB CLIENT -----
  server.handleClient();
}
