// Copy this file to config.h and fill in your values.
// config.h is in .gitignore: never commit Wi-Fi or MQTT passwords (NFR-05).
#pragma once

// ---- Wi-Fi (2.4 GHz, WPA2) ----
#define WIFI_SSID "your-wifi-name"
#define WIFI_PASSWORD "your-wifi-password"

// ---- MQTT broker (Mosquitto, TLS on port 8883) ----
// Use the IP or host name that is written in the broker certificate
// (scripts/setup_broker.sh prints it).
#define MQTT_HOST "192.168.1.50"
#define MQTT_PORT 8883
#define DEVICE_ID "shelf-01"            // also the MQTT username
#define MQTT_PASSWORD "device-password" // from scripts/setup_broker.sh

// Contents of broker/certs/ca.crt (the CA that signed the broker certificate)
static const char CA_CERT[] = R"EOF(
-----BEGIN CERTIFICATE-----
PASTE broker/certs/ca.crt HERE
-----END CERTIFICATE-----
)EOF";

// ---- Scales: one HX711 per shelf position (DOUT pin, SCK pin) ----
// Sprint 1 uses position 1 only; add rows to monitor more positions.
static const int POSITION_COUNT = 1;
static const int HX_DOUT[] = {16, 18, 21, 23};
static const int HX_SCK[]  = {17, 19, 22, 25};
