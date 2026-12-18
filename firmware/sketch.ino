/*
  ESP32 IoT Monitor
  Board : ESP32 DevKit
  Author: Olimi Archangel — IRUGA

  Reads temperature/humidity (DHT22) and ambient light (LDR), publishes JSON
  telemetry over MQTT, and accepts remote commands to drive a relay.

  - Wi-Fi and MQTT reconnect without blocking the loop (exponential back-off)
  - Last Will: broker marks the device "offline" if it drops off
  - Retained status topic so a dashboard sees the state instantly on connect
  - Remote commands: relay on/off/auto, publish interval, temperature threshold
  - Auto mode: relay follows a temperature threshold with hysteresis
*/

#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <DHTesp.h>

// ---------- Config ----------
const char* WIFI_SSID   = "Wokwi-GUEST";
const char* WIFI_PASS   = "";
const char* MQTT_HOST   = "broker.hivemq.com";
const uint16_t MQTT_PORT = 1883;
const char* DEVICE_ID   = "iruga-esp32-demo";

const uint8_t PIN_DHT   = 15;
const uint8_t PIN_LDR   = 34;
const uint8_t PIN_RELAY = 26;
const uint8_t PIN_LED   = 2;    // onboard LED: on when MQTT is connected

// ---------- Topics ----------
String tTelemetry, tStatus, tCmd, tState;

// ---------- State ----------
WiFiClient net;
PubSubClient mqtt(net);
DHTesp dht;

enum RelayMode { MODE_AUTO, MODE_ON, MODE_OFF };
RelayMode relayMode = MODE_AUTO;
bool  relayOn = false;
float tempThreshold = 30.0;
const float HYSTERESIS = 1.0;
uint32_t publishIntervalMs = 5000;

float lastTemp = NAN, lastHum = NAN;
int   lastLightPct = 0;

unsigned long lastPublish = 0, lastWifiTry = 0, lastMqttTry = 0;
unsigned long mqttBackoff = 1000;
uint32_t msgCount = 0;

const char* modeName(RelayMode m) { return m == MODE_AUTO ? "auto" : (m == MODE_ON ? "on" : "off"); }

// ---------- Relay ----------
void setRelay(bool on) {
  if (on == relayOn) return;
  relayOn = on;
  digitalWrite(PIN_RELAY, on ? HIGH : LOW);
  Serial.printf("[relay] %s\n", on ? "ON" : "OFF");
}

void applyRelayLogic() {
  if (relayMode == MODE_ON)  { setRelay(true);  return; }
  if (relayMode == MODE_OFF) { setRelay(false); return; }
  if (isnan(lastTemp))       { setRelay(false); return; }   // fail-safe
  if (!relayOn && lastTemp > tempThreshold)               setRelay(true);
  if (relayOn  && lastTemp < tempThreshold - HYSTERESIS)  setRelay(false);
}

// ---------- Publishing ----------
void publishState() {
  JsonDocument doc;
  doc["relay"] = relayOn;
  doc["mode"] = modeName(relayMode);
  doc["threshold"] = tempThreshold;
  doc["interval"] = publishIntervalMs / 1000;
  char buf[160];
  size_t n = serializeJson(doc, buf);
  mqtt.publish(tState.c_str(), (const uint8_t*)buf, n, true);
}

void readSensors() {
  TempAndHumidity th = dht.getTempAndHumidity();
  if (dht.getStatus() == DHTesp::ERROR_NONE) { lastTemp = th.temperature; lastHum = th.humidity; }
  else { lastTemp = NAN; lastHum = NAN; }
  // LDR module: higher voltage = darker, so invert to get "light %"
  int raw = analogRead(PIN_LDR);
  lastLightPct = constrain(map(raw, 4095, 0, 0, 100), 0, 100);
}

void publishTelemetry() {
  JsonDocument doc;
  doc["device"] = DEVICE_ID;
  if (isnan(lastTemp)) doc["temperature"] = nullptr; else doc["temperature"] = round(lastTemp * 10) / 10.0;
  if (isnan(lastHum))  doc["humidity"] = nullptr;    else doc["humidity"] = round(lastHum * 10) / 10.0;
  doc["light"] = lastLightPct;
  doc["relay"] = relayOn;
  doc["rssi"] = WiFi.RSSI();
  doc["uptime"] = millis() / 1000;
  doc["seq"] = ++msgCount;

  char buf[256];
  size_t n = serializeJson(doc, buf);
  bool ok = mqtt.publish(tTelemetry.c_str(), (const uint8_t*)buf, n, false);
  Serial.printf("[mqtt] %s %s\n", ok ? "->" : "FAILED", buf);
}

// ---------- Commands ----------
// Payload examples:
//   {"relay":"on"} | {"relay":"off"} | {"relay":"auto"}
//   {"threshold":28.5}   {"interval":10}
void onMessage(char* topic, byte* payload, unsigned int len) {
  JsonDocument doc;
  if (deserializeJson(doc, payload, len)) { Serial.println("[cmd] invalid JSON ignored"); return; }

  bool changed = false;
  if (doc["relay"].is<const char*>()) {
    String v = doc["relay"].as<String>();
    if (v == "on")   { relayMode = MODE_ON;   changed = true; }
    if (v == "off")  { relayMode = MODE_OFF;  changed = true; }
    if (v == "auto") { relayMode = MODE_AUTO; changed = true; }
  }
  if (doc["threshold"].is<float>()) {
    float t = doc["threshold"];
    if (t > 0 && t < 80) { tempThreshold = t; changed = true; }
  }
  if (doc["interval"].is<int>()) {
    int s = doc["interval"];
    if (s >= 2 && s <= 3600) { publishIntervalMs = s * 1000UL; changed = true; }
  }

  if (changed) {
    Serial.printf("[cmd] mode=%s threshold=%.1f interval=%lus\n",
                  modeName(relayMode), tempThreshold, publishIntervalMs / 1000);
    applyRelayLogic();
    publishState();
  }
}

// ---------- Connectivity (non-blocking) ----------
void maintainWifi() {
  if (WiFi.status() == WL_CONNECTED) return;
  if (millis() - lastWifiTry < 5000) return;
  lastWifiTry = millis();
  Serial.println("[wifi] connecting...");
  WiFi.disconnect();
  WiFi.begin(WIFI_SSID, WIFI_PASS, 6);
}

void maintainMqtt() {
  if (WiFi.status() != WL_CONNECTED) { digitalWrite(PIN_LED, LOW); return; }
  if (mqtt.connected()) { digitalWrite(PIN_LED, HIGH); return; }
  digitalWrite(PIN_LED, LOW);
  if (millis() - lastMqttTry < mqttBackoff) return;
  lastMqttTry = millis();

  String clientId = String(DEVICE_ID) + "-" + String((uint32_t)ESP.getEfuseMac(), HEX);
  Serial.printf("[mqtt] connecting to %s as %s\n", MQTT_HOST, clientId.c_str());
  // Last Will: retained "offline" on the status topic if we vanish
  if (mqtt.connect(clientId.c_str(), tStatus.c_str(), 1, true, "offline")) {
    Serial.println("[mqtt] connected");
    mqttBackoff = 1000;
    mqtt.publish(tStatus.c_str(), "online", true);
    mqtt.subscribe(tCmd.c_str(), 1);
    publishState();
    publishTelemetry();
  } else {
    Serial.printf("[mqtt] failed rc=%d, retry in %lus\n", mqtt.state(), mqttBackoff / 1000);
    mqttBackoff = min(mqttBackoff * 2, 30000UL);
  }
}

// ---------- Main ----------
void setup() {
  Serial.begin(115200);
  pinMode(PIN_RELAY, OUTPUT);
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_RELAY, LOW);

  String base = String("iruga/") + DEVICE_ID;
  tTelemetry = base + "/telemetry";
  tStatus    = base + "/status";
  tCmd       = base + "/cmd";
  tState     = base + "/state";

  dht.setup(PIN_DHT, DHTesp::DHT22);
  WiFi.mode(WIFI_STA);
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMessage);
  mqtt.setBufferSize(512);

  Serial.println("\nESP32 IoT Monitor — IRUGA");
  Serial.printf("Topics: %s/{telemetry,status,state,cmd}\n", base.c_str());
}

void loop() {
  maintainWifi();
  maintainMqtt();
  mqtt.loop();

  if (millis() - lastPublish >= publishIntervalMs) {
    lastPublish = millis();
    readSensors();
    applyRelayLogic();
    if (mqtt.connected()) publishTelemetry();
  }
}
