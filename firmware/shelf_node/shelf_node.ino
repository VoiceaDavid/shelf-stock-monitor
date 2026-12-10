// Shelf-Stock Monitor - ESP32 shelf node (Sprint 1)
//
// Reads one HX711 load cell per shelf position, turns the weight into an
// item count (counting.h) and publishes count changes to the cloud over
// MQTT with TLS.
//
// Libraries (Arduino Library Manager):
//   HX711 by Bogdan Necula, PubSubClient by Nick O'Leary, ArduinoJson 7
// Board: "ESP32 Dev Module" (esp32 by Espressif Systems)
//
// MQTT topics (DEVICE_ID = MQTT username, enforced by the broker ACL):
//   shelf/<id>/event      device -> cloud  {"pos":1,"old":5,"new":4,"seq":12,"ok":true}
//   shelf/<id>/heartbeat  device -> cloud  every 30 s, current counts
//   shelf/<id>/calib      device -> cloud  result of tare / calibrate
//   shelf/<id>/cmd        cloud -> device  {"pos":1,"action":"tare"}
//                                          {"pos":1,"action":"calibrate","items":10}

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <HX711.h>
#include <time.h>

#include "config.h"
#include "counting.h"

static const uint32_t READ_INTERVAL_MS = 500;
static const uint32_t HEARTBEAT_MS = 30000;
static const int SAMPLES = 5;  // HX711 readings averaged per measurement

WiFiClientSecure net;
PubSubClient mqtt(net);
Preferences prefs;

HX711 scales[4];
StableCounter counters[4];
uint32_t seq = 0;  // event number, persisted so the cloud can drop duplicates

String topic(const char* leaf) { return String("shelf/") + DEVICE_ID + "/" + leaf; }

// ---------- persistence (calibration + sequence number) ----------
void saveCalibration(int i) {
  char key[8];
  snprintf(key, sizeof key, "e%d", i);
  prefs.putLong(key, counters[i].emptyRaw());
  snprintf(key, sizeof key, "r%d", i);
  prefs.putFloat(key, counters[i].rawPerItem());
  snprintf(key, sizeof key, "c%d", i);
  prefs.putInt(key, counters[i].count());
}

void loadCalibration(int i) {
  char key[8];
  snprintf(key, sizeof key, "e%d", i);
  long empty = prefs.getLong(key, 0);
  snprintf(key, sizeof key, "r%d", i);
  float perItem = prefs.getFloat(key, 0.0f);
  snprintf(key, sizeof key, "c%d", i);
  int count = prefs.getInt(key, 0);
  counters[i].setCalibration(empty, perItem);
  counters[i].resetTo(count);
}

// ---------- publishing ----------
void publishEvent(int i, int oldCount, int newCount) {
  seq++;
  prefs.putUInt("seq", seq);
  prefs.putInt((String("c") + i).c_str(), newCount);

  JsonDocument doc;
  doc["pos"] = i + 1;
  doc["old"] = oldCount;
  doc["new"] = newCount;
  doc["seq"] = seq;
  doc["ok"] = counters[i].verified();
  char buf[160];
  size_t n = serializeJson(doc, buf);
  bool sent = mqtt.publish(topic("event").c_str(), (const uint8_t*)buf, n, false);
  Serial.printf("event pos %d: %d -> %d (seq %u) %s\n", i + 1, oldCount, newCount, seq,
                sent ? "sent" : "NOT SENT");
  // Sprint 2: keep unsent events in a queue and resend in order (AC-12).
}

void publishHeartbeat() {
  JsonDocument doc;
  doc["uptime_s"] = millis() / 1000;
  doc["rssi"] = WiFi.RSSI();
  JsonArray arr = doc["positions"].to<JsonArray>();
  for (int i = 0; i < POSITION_COUNT; i++) {
    JsonObject p = arr.add<JsonObject>();
    p["pos"] = i + 1;
    p["count"] = counters[i].count();
    p["ok"] = counters[i].verified();
    p["calibrated"] = counters[i].isCalibrated();
  }
  char buf[384];
  size_t n = serializeJson(doc, buf);
  mqtt.publish(topic("heartbeat").c_str(), (const uint8_t*)buf, n, false);
}

void publishCalib(int i, const char* action, bool ok, const char* msg) {
  JsonDocument doc;
  doc["pos"] = i + 1;
  doc["action"] = action;
  doc["ok"] = ok;
  doc["msg"] = msg;
  doc["empty_raw"] = counters[i].emptyRaw();
  doc["raw_per_item"] = counters[i].rawPerItem();
  doc["count"] = counters[i].count();
  char buf[256];
  size_t n = serializeJson(doc, buf);
  mqtt.publish(topic("calib").c_str(), (const uint8_t*)buf, n, false);
}

// ---------- commands from the owner web page ----------
void onMessage(char* t, byte* payload, unsigned int len) {
  JsonDocument doc;
  if (deserializeJson(doc, payload, len)) return;
  int i = (doc["pos"] | 0) - 1;
  const char* action = doc["action"] | "";
  if (i < 0 || i >= POSITION_COUNT) return;

  if (strcmp(action, "tare") == 0) {
    // Plate must be empty: remember its weight as "0 items".
    long empty = scales[i].read_average(20);
    int oldCount = counters[i].count();
    counters[i].setCalibration(empty, counters[i].rawPerItem());
    counters[i].resetTo(0);
    saveCalibration(i);
    publishCalib(i, "tare", true, "empty weight saved");
    if (oldCount != 0) publishEvent(i, oldCount, 0);
  } else if (strcmp(action, "calibrate") == 0) {
    // Owner placed `items` items on the plate: learn the weight of one item.
    int items = doc["items"] | 10;
    long raw = scales[i].read_average(20);
    float perItem = (float)(raw - counters[i].emptyRaw()) / (float)items;
    if (items <= 0 || fabsf(perItem) < 50.0f) {
      publishCalib(i, "calibrate", false, "weight too small: tare first, then add the items");
      return;
    }
    int oldCount = counters[i].count();
    counters[i].setCalibration(counters[i].emptyRaw(), perItem);
    counters[i].resetTo(items);
    saveCalibration(i);
    publishCalib(i, "calibrate", true, "weight of one item saved");
    if (oldCount != items) publishEvent(i, oldCount, items);
  }
}

// ---------- connectivity ----------
void connectWifi() {
  if (WiFi.status() == WL_CONNECTED) return;
  Serial.printf("Wi-Fi: connecting to %s", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  for (int i = 0; i < 40 && WiFi.status() != WL_CONNECTED; i++) {
    delay(500);
    Serial.print('.');
  }
  Serial.println(WiFi.status() == WL_CONNECTED ? " ok" : " failed");
}

// TLS checks the certificate dates, so get the real time once (needs internet,
// e.g. the phone hotspot). If it fails we go on; most ESP32 builds still connect.
void syncClock() {
  configTime(0, 0, "pool.ntp.org", "time.google.com");
  for (int i = 0; i < 20 && time(nullptr) < 1700000000; i++) delay(250);
  Serial.println(time(nullptr) > 1700000000 ? "clock: synced" : "clock: not synced");
}

void connectMqtt() {
  if (mqtt.connected() || WiFi.status() != WL_CONNECTED) return;
  Serial.printf("MQTT: connecting to %s:%d as %s ... ", MQTT_HOST, MQTT_PORT, DEVICE_ID);
  if (mqtt.connect(DEVICE_ID, DEVICE_ID, MQTT_PASSWORD)) {
    Serial.println("ok");
    mqtt.subscribe(topic("cmd").c_str());
    publishHeartbeat();
  } else {
    Serial.printf("failed, state %d\n", mqtt.state());
  }
}

void setup() {
  Serial.begin(115200);
  prefs.begin("shelf", false);
  seq = prefs.getUInt("seq", 0);

  for (int i = 0; i < POSITION_COUNT; i++) {
    scales[i].begin(HX_DOUT[i], HX_SCK[i]);
    loadCalibration(i);
    Serial.printf("pos %d: calibrated=%d count=%d\n", i + 1, counters[i].isCalibrated(),
                  counters[i].count());
  }

  net.setCACert(CA_CERT);  // TLS: verify the broker certificate (NFR-04)
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setBufferSize(512);
  mqtt.setCallback(onMessage);
  connectWifi();
  syncClock();
  connectMqtt();
}

void loop() {
  static uint32_t lastRead = 0, lastBeat = 0, lastConnect = 0;
  uint32_t now = millis();

  if (!mqtt.connected() && now - lastConnect > 5000) {
    lastConnect = now;
    connectWifi();
    connectMqtt();
  }
  mqtt.loop();

  if (now - lastRead >= READ_INTERVAL_MS) {
    lastRead = now;
    for (int i = 0; i < POSITION_COUNT; i++) {
      if (!scales[i].is_ready()) continue;
      long raw = scales[i].read_average(SAMPLES);
      CountChange ch = counters[i].feed(raw, now);
      if (ch.changed) publishEvent(i, ch.oldCount, ch.newCount);
    }
  }

  if (now - lastBeat >= HEARTBEAT_MS && mqtt.connected()) {
    lastBeat = now;
    publishHeartbeat();
  }
}
