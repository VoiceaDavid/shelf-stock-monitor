# Shelf-Stock Monitor

Load cells under the shelves of a small shop count the items, and the shop's **online stock in Shopify follows the shelf automatically**. When a customer takes the last chocolate bar from the shelf, the website stops selling it a few seconds later, and nobody has to update it by hand.

Team: **Gheorghe Alin** (hardware, ESP32), **Voicea David** (cloud service, Shopify, security), **Popovici Andra** (owner page, alerts, testing).

---

## Contents
1. [Architecture](#1-architecture)
2. [Services](#2-services)
3. [APIs and interfaces](#3-apis-and-interfaces)
4. [Install and run](#4-install-and-run)
5. [Security and input validation](#5-security-and-input-validation)
6. [Unit tests](#6-unit-tests)
7. [Hardware](#7-hardware)
8. [Repository layout](#8-repository-layout)

---

## 1. Architecture

```mermaid
flowchart LR
    subgraph SHOP["Physical shop"]
        LC["Load cell + HX711<br/>one per shelf position"] --> ESP["ESP32 shelf node<br/>counts items by weight"]
    end

    subgraph DOCKER["docker compose · started with one command"]
        SIM["simulator<br/>fake shelf for tests and demo"]
        MQ["mosquitto<br/>MQTT broker · TLS :8883"]
        API["api<br/>FastAPI service · :8000"]
        DB[("db<br/>PostgreSQL 16")]
        MQ -- "shelf events" --> API
        API -- "tare / calibrate commands" --> MQ
        API <--> DB
    end

    ESP -- "MQTT over TLS<br/>own login per device" --> MQ
    MQ -- "commands" --> ESP
    SIM -. "same messages as the ESP32<br/>(testing and demo)" .-> MQ
    API -- "Admin GraphQL API<br/>inventorySetQuantities" --> SHOPIFY["Shopify store"]
    OWNER(("Shop owner")) -- "browser · login" --> API
```

**What happens when a customer takes an item:**

1. **Shelf:** the scale gets lighter. The ESP32 accepts a new count only after it has been stable for **6 s**, so an item that is picked up and put back is ignored.
2. **Broker:** the ESP32 publishes `{"pos": 1, "old": 7, "new": 6, "seq": 42}` to `shelf/<device>/event`. The connection is encrypted (TLS), and the device logs in with its own username and password.
3. **API service:** it stores the change in PostgreSQL. Each message carries a sequence number (`seq`), so a message delivered twice is stored once.
4. **Shopify:** a background worker sets the product's *available* quantity to the shelf count through the official Admin API. It always sends the full number, never "−1", so a retry can never remove stock twice.
5. **Owner page:** the owner sees the shelf count, the online stock and every change, and links each shelf position to a Shopify product.

The ESP32 is a physical board, so it is the one component that cannot run in Docker. Every other component, including the **simulator** that stands in for the ESP32 in tests and demos, runs in Docker and starts with one `docker compose up`.

---

## 2. Services

All server components are defined in [`docker-compose.yml`](docker-compose.yml) and start together with `./scripts/run.sh` (or `docker compose up -d`).

| Service | Image / build | Port | What it does |
| --- | --- | --- | --- |
| `db` | `postgres:16` | internal only | Stores devices, shelf positions, linked products and the history of stock changes. Data is kept in the `pgdata` volume. Has a health check; `api` waits for it. |
| `mosquitto` | `eclipse-mosquitto:2.0` | **8883** (MQTT over TLS) | Message broker between shelves and the cloud. TLS only, no anonymous access, a password per device, and topic rules (ACL) so a device can only use its own topics. Config: [`broker/config/`](broker/config). |
| `api` | built from [`cloud/Dockerfile`](cloud/Dockerfile) (Python 3.12) | **8000** (HTTP) | The FastAPI service: MQTT listener, Shopify sync worker, owner web page and JSON API (behind a login). Refuses to start if a secret in `.env` is missing or weak. |
| `simulator` | built from [`tools/Dockerfile`](tools/Dockerfile) (Python 3.12, non-root user) | – | A fake shelf (`shelf-sim`, 3 positions) that speaks exactly the ESP32's MQTT messages. Logs in to the broker like a real device. Type counts into it with `./scripts/simulate.sh`. |

Components outside Docker:

| Component | Where | What it does |
| --- | --- | --- |
| ESP32 shelf node | [`firmware/`](firmware) | Reads the HX711/load cell, counts items, publishes changes over MQTT/TLS. A physical board, so it cannot run in Docker. |
| Shopify store | Shopify (external) | The online shop. Reached only through its documented Admin API. |

### Configuration (`.env`)

`./scripts/install.sh` creates `.env` from [`.env.example`](.env.example) and fills in **random** passwords. `.env` is git-ignored and is the only place secrets live.

| Variable | Used by | Meaning |
| --- | --- | --- |
| `OWNER_USERNAME`, `OWNER_PASSWORD` | api | Login for the owner page and the JSON API (random, at least 12 characters) |
| `MQTT_PASSWORD` | api | Password of the `cloud` MQTT user (generated) |
| `SIMULATOR_PASSWORD`, `SHELF01_PASSWORD` | simulator, ESP32 | Device passwords (generated) |
| `BROKER_HOST` | info | Address written in the broker certificate |
| `SHOPIFY_SHOP` | api | e.g. `shelf-stock-demo.myshopify.com` |
| `SHOPIFY_CLIENT_ID`, `SHOPIFY_CLIENT_SECRET` | api | Keys of the Shopify Dev Dashboard app |
| `SHOPIFY_API_VERSION` | api | Admin API version, default `2026-10` |
| `SHOPIFY_LOCATION_ID` | api | Optional; the store's first location is used if empty |
| `SHOPIFY_DRY_RUN` | api | `true` = log the Shopify update instead of sending it (test mode) |
| `POSTGRES_PASSWORD` | db, api | Database password (random; compose refuses to start without it) |

---

## 3. APIs and interfaces

### 3.1 HTTP API of the `api` service (port 8000)

The owner page is server-rendered HTML. **Every route except `/health` requires the owner login** (HTTP Basic: the browser asks once for `OWNER_USERNAME` / `OWNER_PASSWORD`; wrong or missing login → `401`). FastAPI also serves interactive API docs at **`/docs`**.

| Method | Path | Input | What it does |
| --- | --- | --- | --- |
| GET | `/` | `msg` (optional, query) | Owner page: shelf positions with count, status, linked product, online stock; devices with last-seen time and Wi-Fi signal; last 15 stock changes. Refreshes every 5 s. |
| GET | `/positions/{id}/link` | – | Form to link a position to a Shopify product. Lists the store's product variants; variants already linked elsewhere or without quantity tracking are disabled. |
| POST | `/positions/{id}/link` | form: `variant` (Shopify ids), `threshold` (0–20) | Links the position to one product variant and sets its low-stock threshold, then pushes the current count to Shopify. |
| POST | `/positions/{id}/unlink` | – | Removes the link. |
| POST | `/positions/{id}/tare` | – | Sends a *tare* command to the shelf device (plate must be empty). |
| POST | `/positions/{id}/calibrate` | form: `items` (1–20) | Sends a *calibrate* command: the device learns the weight of one item from `items` items on the plate. |
| POST | `/positions/{id}/sync` | – | Pushes the position's count to Shopify now. |
| GET | `/api/positions` | – | JSON list of positions: `id, device, channel, count, status, calibrated, product, threshold, online_count`. |
| GET | `/health` | – | `{"status": "ok"}`, used by `run.sh` to know the service is up. The only public route. |

Example:

```bash
curl -u owner:<OWNER_PASSWORD> http://localhost:8000/api/positions
# [{"id":1,"device":"shelf-sim","channel":1,"count":6,"status":"ok","calibrated":true,
#   "product":"Chocolate bar 100 g","threshold":2,"online_count":6}, ...]
```

### 3.2 MQTT interface (broker `mosquitto`, port 8883, TLS)

`<id>` is the device name, which is also its MQTT username (for example `shelf-01`). Every incoming message is checked against the schema below before anything is stored ([`cloud/app/validation.py`](cloud/app/validation.py)): exact types, allowed ranges (`pos` 1–4, counts 0–20, `seq` ≥ 0), no missing or unknown fields, at most 2 KB. Anything else is rejected and logged.

| Topic | Direction | QoS | Payload (JSON) |
| --- | --- | --- | --- |
| `shelf/<id>/event` | device → cloud | 1 | A count change: `{"pos": 1, "old": 7, "new": 6, "seq": 42, "ok": true}`. `seq` increases with every event and survives restarts; `ok: false` means the reading is doubtful. |
| `shelf/<id>/heartbeat` | device → cloud | 0 | Every 30 s: `{"uptime_s": 360, "rssi": -55, "positions": [{"pos": 1, "count": 6, "ok": true, "calibrated": true}]}` |
| `shelf/<id>/calib` | device → cloud | 1 | Result of a command: `{"pos": 1, "action": "calibrate", "ok": true, "msg": "...", "empty_raw": 81234, "raw_per_item": 1042.5, "count": 10}` |
| `shelf/<id>/cmd` | cloud → device | 1 | `{"pos": 1, "action": "tare"}` or `{"pos": 1, "action": "calibrate", "items": 10}` |

### 3.3 Shopify Admin API (used by the `api` service)

Only documented Shopify interfaces are used ([`cloud/app/shopify.py`](cloud/app/shopify.py)).

| Call | Purpose |
| --- | --- |
| `POST /admin/oauth/access_token` (client credentials grant) | Gets an access token for the Dev Dashboard app; renewed automatically before it expires (about 24 h). |
| GraphQL `productVariants` | Lists the store's products for the link form. |
| GraphQL `locations` | Finds the store location (if `SHOPIFY_LOCATION_ID` is empty). |
| GraphQL `inventoryItem → inventoryLevel → quantities` | Reads the current *available* quantity. |
| GraphQL mutation `inventorySetQuantities` with `@idempotent(key:)` | Sets *available* to the shelf count. Sends `changeFromQuantity` (the value just read), so a change made meanwhile in Shopify is detected; on `CHANGE_FROM_QUANTITY_STALE` it reads again and retries (up to 3 times). Nothing is sent if the value is already right. |

Required app scopes: `read_products`, `read_inventory`, `write_inventory`, `read_locations`.

### 3.4 Database tables

| Table | Holds |
| --- | --- |
| `device` | One row per ESP32 (or simulator): id = MQTT username, last seen, Wi-Fi signal |
| `position` | One row per scale: device, channel 1–4, current count, status (`ok` / `unverified`), calibration |
| `product` | A Shopify variant linked to at most one position (FR-04), its low-stock threshold, last synced value and last sync error |
| `stock_change` | Every accepted change: old → new count, reason, time. `(device_id, seq)` is unique, which drops duplicates |

---

## 4. Install and run

**Requirement: Docker Desktop** (macOS, Windows or Linux). Nothing else needs to be installed: the helper tools run in containers. On Windows, run the scripts in **Git Bash**.

| Script | What it does |
| --- | --- |
| [`scripts/install.sh`](scripts/install.sh) `[broker-address]` | One-time setup: creates the TLS certificates (`broker/certs/`), the MQTT logins (`broker/config/passwd`) and `.env` with random passwords (owner login, database, devices). Without Shopify keys it turns on test mode. Prints the owner login. |
| [`scripts/run.sh`](scripts/run.sh) | Builds and starts all four services (`db`, `mosquitto`, `api`, `simulator`), waits until the service answers, then prints the URLs. |
| [`scripts/simulate.sh`](scripts/simulate.sh) | Opens the keyboard of the running `simulator` service. Type `1 7` to set position 1 to 7 items; leave with Ctrl+P, Ctrl+Q. |
| [`scripts/test.sh`](scripts/test.sh) | Runs all unit tests in containers. |
| [`scripts/stop.sh`](scripts/stop.sh) `[--reset]` | Stops everything; `--reset` also deletes the stored data. |
| [`scripts/setup_broker.py`](scripts/setup_broker.py) | Certificate and password generator used by `install.sh`. `--cert-only <ip>` renews only the certificate when the laptop's IP changes. |

### Quick start (simulator, about 5 minutes)

```bash
git clone https://github.com/VoiceaDavid/shelf-stock-monitor.git
cd shelf-stock-monitor
./scripts/install.sh          # once; prints the owner login
./scripts/run.sh              # owner page: http://localhost:8000
./scripts/simulate.sh         # in a second terminal; type: 1 7
```

Log in with the user and password printed by `install.sh` (also in `.env`). Then on the owner page, click **Link product** on `shelf-sim / P1`, choose a product and save. Type `1 6` in the simulator: the shelf count and the online stock both become 6, and the change appears under *Latest stock changes*.

### With the real shelf and the real shop

1. Find the laptop's IP on the shop Wi-Fi or phone hotspot (`ipconfig getifaddr en0` on macOS) and run `./scripts/install.sh <that-ip>`.
2. Put the printed `MQTT_HOST`, `DEVICE_ID`, `MQTT_PASSWORD` and the contents of `broker/certs/ca.crt` into `firmware/shelf_node/config.h`, then upload the firmware (see [Hardware](#7-hardware)).
3. For Shopify: create a dev store and a Dev Dashboard app with the scopes from 3.3, install it on the store, and put `SHOPIFY_SHOP`, `SHOPIFY_CLIENT_ID` and `SHOPIFY_CLIENT_SECRET` in `.env`. Set `SHOPIFY_DRY_RUN=false`.
4. `./scripts/run.sh`

### Without the scripts

```bash
pip install cryptography
python scripts/setup_broker.py localhost shelf-01 shelf-sim   # prints the passwords
cp .env.example .env    # fill in MQTT_PASSWORD, SIMULATOR_PASSWORD, OWNER_PASSWORD, POSTGRES_PASSWORD
docker compose up -d --build
```

---

## 5. Security and input validation

**New in Sprint 2:** owner login on every page and API route, strict schema checks on every device message, stricter form checks, the service refusing to start with missing or weak secrets, random passwords for everything (no more default database password), and the simulator running as a non-root container.

| Area | What is in place | Where |
| --- | --- | --- |
| **Owner login** *(new)* | Every page and API route except `/health` needs the owner username and password (HTTP Basic, FastAPI's built-in `HTTPBasic`). Credentials are compared in constant time; wrong or missing → `401`. | `cloud/app/security.py` |
| **Secrets management** | All secrets live only in `.env` and `broker/certs/`, both git-ignored; `.env.example` has no values. `install.sh` creates **random** passwords. The service **refuses to start** if `OWNER_PASSWORD` is missing, shorter than 12 characters or a common word, if `MQTT_PASSWORD` is missing, or if real-Shopify mode has no keys *(new)*. Compose refuses to start without `POSTGRES_PASSWORD` and `SIMULATOR_PASSWORD` *(new)*. The ESP32 stores only the Wi-Fi password and its own MQTT login, never Shopify keys; Shopify tokens are short-lived and fetched at runtime. | `cloud/app/security.py`, `docker-compose.yml`, `scripts/install.sh`, `.gitignore` |
| **Checking incoming device data** *(new: strict schemas)* | Every MQTT message is checked before use: topic shape and device name, size ≤ 2 KB, valid JSON, and a strict schema per message type (exact types, `pos` 1–4, counts 0–20, `seq` ≥ 0, `rssi` −120–0, only `tare`/`calibrate` actions, no missing or unknown fields). Invalid messages are rejected and logged, and change nothing. A repeated `seq` from the same device is not stored twice (unique key). | `cloud/app/validation.py`, `stock.py`, `mqtt_worker.py`, `models.py` |
| **Checking form input** *(stricter)* | The product choice must be real Shopify ids (`gid://shopify/ProductVariant/<n>` and `…/InventoryItem/<n>`) and a clean title; threshold must be 0–20; calibration items 1–20 → otherwise `400`. Non-numbers → `422`. Unknown positions → `404`. A product already linked to another position is refused. HTML output is escaped by the template engine. | `cloud/app/validation.py`, `main.py` |
| **Encryption** | The broker listens only on TLS (port 8883); there is no plain MQTT port. Devices and the simulator verify the broker certificate. | `broker/config/mosquitto.conf` |
| **Device authentication** | `allow_anonymous false`. Each device has its own username/password, stored as PBKDF2-SHA512 hashes. An unregistered device cannot connect. | `broker/config/passwd` (generated) |
| **Authorization** | ACL: a device may only publish to `shelf/<its own name>/…` and read its own `cmd` topic, so a device cannot pretend to be another one. | `broker/config/acl` |
| **Doubtful readings** | If the weight is not close to a whole number of items, the position is marked *unverified* and its number is **not** pushed to Shopify. | `firmware/shelf_node/counting.h`, `cloud/app/sync.py` |
| **Safe stock updates** | Full quantity, never a delta. Compare-and-set with `changeFromQuantity` plus an idempotency key. | `cloud/app/shopify.py` |
| **Least privilege** *(new)* | The simulator container runs as a normal user, not root. | `tools/Dockerfile` |

---

## 6. Unit tests

Run everything with `./scripts/test.sh`: **64 cloud tests** and the counting tests, all in containers. GitHub Actions ([`.github/workflows/ci.yml`](.github/workflows/ci.yml)) runs the same tests and compiles the ESP32 firmware on every push and pull request.

| Test file | Critical feature it checks |
| --- | --- |
| `cloud/tests/test_stock.py` (7 tests) | Shelf events are stored; restock vs. taken; **duplicate events are ignored**; the same `seq` from a different device is kept; **malformed events are rejected**; unverified readings are flagged; heartbeats set the first count only and update the device. |
| `cloud/tests/test_shopify.py` (7 tests) | Token request and caching; **compare-and-set stock update**; no update when the value is already right; **retry on a stale value**; token failure raises an error; the full path shelf event → database → Shopify; unverified and unlinked positions are **not** pushed. |
| `cloud/tests/test_security.py` (19 tests, new) | **Every owner route returns 401 without login**; wrong password and wrong username are refused; the right login works; `/health` stays public; **the service refuses to start** with a missing, short or common owner password, a missing MQTT password, or real-Shopify mode without keys. |
| `cloud/tests/test_validation.py` (25 tests, new) | **Device messages:** out-of-range position or count, negative `seq`, wrong types (`"6"`, `1.5`), unknown fields, missing fields, bad topics or device names, non-JSON and oversized payloads are all rejected, and an invalid event or heartbeat changes nothing in the database. **Owner forms:** fake product ids, threshold outside 0–20, non-numbers, calibration outside 1–20 and unknown positions are rejected. |
| `cloud/tests/test_web.py` (6 tests) | Owner page shows positions and counts; linking a product and threshold; **one product cannot be linked to two positions**; re-linking frees the old product; calibrate without a broker shows an error; health check. |
| `firmware/test/test_counting.cpp` | Counting logic: every count 0–20; a change is reported only after 6 s; restock; **pick-up-and-put-back ignored**; noise tolerated; foreign object → unverified; more than 20 items rejected; uncalibrated scale never reports. |

The Shopify tests use a fake Shopify server (`httpx.MockTransport`), so they run offline and never touch a real store.

---

## 7. Hardware

**Parts per shelf unit** (from the technical offer, about 46 EUR for 4 positions): 1 ESP32 DevKit, 1 USB power supply + data cable, 1 box, wires, and per position 1 HX711 amplifier, 1 bar load cell (5 kg) and a two-plate scale platform.

**Wiring for position 1:**

| From | To |
| --- | --- |
| Load cell red / black | HX711 E+ / E− |
| Load cell white / green | HX711 A− / A+ |
| HX711 VCC / GND | ESP32 3V3 / GND |
| HX711 DT | ESP32 GPIO16 |
| HX711 SCK | ESP32 GPIO17 |

Wire colours vary between sellers. If the reading goes down when weight is added, swap A+ and A−; the software handles either direction.

### Scale test sketch: [`firmware/scale_test/scale_test.ino`](firmware/scale_test/scale_test.ino)

A stand-alone sketch to check the wiring and the counting before connecting to the cloud. It needs no extra libraries (it reads the HX711 directly). Open the Serial Monitor at **115200 baud**, line ending *Newline*:

| Command | Meaning |
| --- | --- |
| `t` | Tare: the empty scale becomes 0 |
| `k 200` | Calibrate with a known weight of 200 g on the scale |
| `i 10` | Learn the weight of one item from 10 items on the scale |
| `p` | Print the current weight and item count |

Order: `t` → `k <grams>` → remove the weight, `t` → `i <n>` → add or remove items. The sketch prints `>>> STABLE COUNT CHANGED` when a count has held for 6 s. Calibration is saved in flash and survives a restart.

### Shelf firmware: `firmware/shelf_node/`

The full firmware connects to Wi-Fi and the broker over TLS, publishes `event` / `heartbeat` / `calib` messages and handles the `tare` / `calibrate` commands from the owner page. Copy `config.example.h` to `config.h` (git-ignored) and fill it in from the output of `install.sh`. Libraries: *HX711* (Bogdan Necula), *PubSubClient*, *ArduinoJson*; board *ESP32 Dev Module*.

---

## 8. Repository layout

```
.
├── docker-compose.yml        # db + mosquitto + api + simulator
├── .env.example              # settings template (no secrets)
├── broker/config/            # mosquitto.conf, acl  (passwd and certs/ are generated, git-ignored)
├── cloud/
│   ├── Dockerfile
│   ├── app/                  # FastAPI service
│   │   ├── main.py           #   HTTP routes and owner page
│   │   ├── mqtt_worker.py    #   MQTT listener and commands
│   │   ├── security.py       #   owner login and start-up secret checks
│   │   ├── validation.py     #   schemas for device messages and form input
│   │   ├── stock.py          #   handling of device messages
│   │   ├── sync.py           #   background Shopify sync
│   │   ├── shopify.py        #   Shopify Admin API client
│   │   ├── models.py, db.py  #   database tables
│   │   └── templates/        #   HTML pages
│   └── tests/                # pytest unit tests
├── firmware/
│   ├── scale_test/           # stand-alone hardware test sketch
│   └── shelf_node/           # full ESP32 firmware (+ firmware/test for the counting tests)
├── scripts/                  # install, run, simulate, test, stop, setup_broker.py
├── .github/workflows/ci.yml  # automatic tests on GitHub
├── tools/                    # simulator.py (fake shelf) + its Dockerfile
└── CONTRIBUTING.md           # branches, pull requests, definition of done
```
