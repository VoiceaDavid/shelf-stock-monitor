// Shelf-Stock Monitor - hardware test sketch (ESP32 + HX711 + load cell)
// No extra libraries needed: the HX711 is read directly.
// Open Serial Monitor at 115200 baud, line ending "Newline".
//
// Commands:
//   t          tare (empty scale = 0)
//   k 200      calibrate: put a KNOWN weight of 200 g on the scale, then type this
//   i 10       learn item weight: put 10 items on the scale, then type this
//   p          print current reading
//
// Order: t  ->  k <grams>  ->  remove weight, t  ->  i <n>  ->  add/remove items.

#include <Preferences.h>

// ---- Pins (scale 1). Change here if you wire differently. ----
const int PIN_DT  = 16;   // HX711 DT  -> GPIO16
const int PIN_SCK = 17;   // HX711 SCK -> GPIO17

const unsigned long STABLE_MS = 6000;  // count must stay the same this long before it is "reported"

Preferences prefs;
long   offsetRaw = 0;       // raw value of empty scale
float  rawPerGram = 1.0f;   // calibration factor
float  itemGrams = 0.0f;    // weight of one item
int    lastReported = -1;
int    candidate = -1;
unsigned long candidateSince = 0;
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

bool hx711Ready() { return digitalRead(PIN_DT) == LOW; }

long hx711ReadRaw() {
  unsigned long t0 = millis();
  while (!hx711Ready()) {
    if (millis() - t0 > 1000) return 0x7FFFFFFF;  // timeout: not connected
    delay(1);
  }
  uint32_t v = 0;
  portENTER_CRITICAL(&mux);
  for (int i = 0; i < 24; i++) {
    digitalWrite(PIN_SCK, HIGH);
    delayMicroseconds(1);
    v = (v << 1) | digitalRead(PIN_DT);
    digitalWrite(PIN_SCK, LOW);
    delayMicroseconds(1);
  }
  // 25th pulse: select channel A, gain 128 for the next reading
  digitalWrite(PIN_SCK, HIGH);
  delayMicroseconds(1);
  digitalWrite(PIN_SCK, LOW);
  portEXIT_CRITICAL(&mux);
  if (v & 0x800000) v |= 0xFF000000;  // sign extend
  return (long)v;
}

// Average of n readings (drops the highest and lowest)
long readAvg(int n = 10) {
  long mn = 0x7FFFFFFF, mx = -0x7FFFFFFF, sum = 0;
  int ok = 0;
  for (int i = 0; i < n; i++) {
    long r = hx711ReadRaw();
    if (r == 0x7FFFFFFF) return 0x7FFFFFFF;
    sum += r; ok++;
    if (r < mn) mn = r;
    if (r > mx) mx = r;
  }
  if (ok > 2) { sum -= mn; sum -= mx; ok -= 2; }
  return sum / ok;
}

float weightGrams() {
  long r = readAvg(10);
  if (r == 0x7FFFFFFF) return NAN;
  return (r - offsetRaw) / rawPerGram;
}

int countItems(float g) {
  if (itemGrams < 1.0f) return -1;      // item weight not learned yet
  float c = g / itemGrams;
  if (c < 0.3f) return 0;               // ignore tiny noise
  return (int)(c + 0.5f);
}

void saveAll() {
  prefs.putLong("off", offsetRaw);
  prefs.putFloat("rpg", rawPerGram);
  prefs.putFloat("item", itemGrams);
}

void setup() {
  Serial.begin(115200);
  delay(500);
  pinMode(PIN_DT, INPUT);
  pinMode(PIN_SCK, OUTPUT);
  digitalWrite(PIN_SCK, LOW);

  prefs.begin("scale", false);
  offsetRaw  = prefs.getLong("off", 0);
  rawPerGram = prefs.getFloat("rpg", 1.0f);
  itemGrams  = prefs.getFloat("item", 0.0f);

  Serial.println("\nShelf scale test. Commands: t | k <grams> | i <items> | p");
  long r = readAvg(3);
  if (r == 0x7FFFFFFF) Serial.println("!! HX711 not responding. Check VCC/GND/DT/SCK wiring.");
  else Serial.printf("HX711 OK, raw = %ld\n", r);
}

void handleCommand(String line) {
  line.trim();
  if (line.length() == 0) return;
  char c = line[0];
  float arg = line.length() > 1 ? line.substring(1).toFloat() : 0;

  if (c == 't') {
    long r = readAvg(20);
    if (r == 0x7FFFFFFF) { Serial.println("No HX711 response."); return; }
    offsetRaw = r; saveAll();
    Serial.printf("Tared. offset = %ld\n", offsetRaw);
  } else if (c == 'k') {
    if (arg <= 0) { Serial.println("Usage: k 200  (grams on the scale)"); return; }
    long r = readAvg(20);
    if (r == 0x7FFFFFFF) { Serial.println("No HX711 response."); return; }
    float f = (r - offsetRaw) / arg;
    if (fabs(f) < 1.0f) { Serial.println("Almost no change in reading. Is the load cell wired and loaded?"); return; }
    rawPerGram = f; saveAll();
    Serial.printf("Calibrated. raw/gram = %.3f%s\n", rawPerGram,
                  rawPerGram < 0 ? "  (negative: swap the A+ and A- wires or it still works, just inverted)" : "");
  } else if (c == 'i') {
    int n = (int)arg;
    if (n <= 0) { Serial.println("Usage: i 10  (number of items on the scale)"); return; }
    float g = weightGrams();
    if (isnan(g)) { Serial.println("No HX711 response."); return; }
    itemGrams = g / n; saveAll();
    Serial.printf("One item = %.2f g\n", itemGrams);
  } else if (c == 'p') {
    float g = weightGrams();
    Serial.printf("weight = %.1f g, items = %d\n", g, countItems(g));
  } else {
    Serial.println("Unknown command. Use t | k <grams> | i <items> | p");
  }
}

void loop() {
  if (Serial.available()) handleCommand(Serial.readStringUntil('\n'));

  static unsigned long lastRead = 0;
  if (millis() - lastRead < 500) return;
  lastRead = millis();

  float g = weightGrams();
  if (isnan(g)) return;
  int n = countItems(g);
  Serial.printf("%.1f g  ->  %d items\n", g, n);

  // Only report a count after it stayed the same for STABLE_MS
  // (picking an item up and putting it back is ignored).
  if (n != candidate) { candidate = n; candidateSince = millis(); }
  if (n >= 0 && n != lastReported && millis() - candidateSince >= STABLE_MS) {
    lastReported = n;
    Serial.printf(">>> STABLE COUNT CHANGED: P1 = %d\n", n);
    // TODO: publish this over MQTT here (use the firmware from the repo's firmware/ folder
    //       for the real topics, JSON format, event number and TLS).
  }
}