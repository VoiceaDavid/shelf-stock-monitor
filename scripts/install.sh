#!/usr/bin/env bash
# One-time setup. Creates the TLS certificates, the MQTT logins and the .env file.
# Needs only Docker (the Python helper runs inside a container).
#
# Usage:
#   ./scripts/install.sh                 # broker address "localhost" (simulator only)
#   ./scripts/install.sh 192.168.43.20   # laptop IP, needed when a real ESP32 connects
#
# Running it again creates new passwords; afterwards run ./scripts/run.sh again.
set -euo pipefail
cd "$(dirname "$0")/.."

HOST="${1:-localhost}"

command -v docker >/dev/null 2>&1 || {
  echo "Docker is not installed. Get Docker Desktop: https://www.docker.com/products/docker-desktop/"
  exit 1
}
docker info >/dev/null 2>&1 || {
  echo "Docker is installed but not running. Open Docker Desktop, wait for it to start, then try again."
  exit 1
}

[ -f .env ] || cp .env.example .env

# Replace KEY=... in .env, or add it (works with the sed of macOS and Linux).
set_env() {
  grep -v "^$1=" .env > .env.tmp || true
  echo "$1=$2" >> .env.tmp
  mv .env.tmp .env
}
get_env() { sed -n "s/^$1=//p" .env | tail -n 1; }

echo "== Creating TLS certificates and MQTT passwords (broker address: $HOST)"
OUT=$(docker run --rm -v "$PWD:/w" -w /w python:3.12-slim sh -c \
  "pip install -q --disable-pip-version-check --root-user-action=ignore cryptography >/dev/null \
   && python scripts/setup_broker.py '$HOST' shelf-01 shelf-sim")

CLOUD_PW=$(printf '%s\n' "$OUT" | sed -n 's/^MQTT_PASSWORD=//p')
device_pw() {
  printf '%s\n' "$OUT" | awk -v d="$1" '
    index($0, "DEVICE_ID \"" d "\"") { getline; sub(/.*MQTT_PASSWORD "/, ""); sub(/"$/, ""); print }'
}
SHELF01_PW=$(device_pw shelf-01)
SIM_PW=$(device_pw shelf-sim)

if [ -z "$CLOUD_PW" ] || [ -z "$SHELF01_PW" ] || [ -z "$SIM_PW" ]; then
  echo "Could not read the passwords from setup_broker.py. Its output was:"
  printf '%s\n' "$OUT"
  exit 1
fi

set_env MQTT_PASSWORD "$CLOUD_PW"
set_env SIMULATOR_PASSWORD "$SIM_PW"
set_env SHELF01_PASSWORD "$SHELF01_PW"
set_env BROKER_HOST "$HOST"

random_secret() { openssl rand -hex 16 2>/dev/null || LC_ALL=C tr -dc 'a-f0-9' < /dev/urandom | head -c 32; }

# Owner page login: keep an existing password, otherwise create a random one.
OWNER_PW=$(get_env OWNER_PASSWORD)
if [ ${#OWNER_PW} -lt 12 ]; then
  OWNER_PW=$(random_secret)
  set_env OWNER_PASSWORD "$OWNER_PW"
fi
[ -n "$(get_env OWNER_USERNAME)" ] || set_env OWNER_USERNAME owner

# Database password: replace the default "shelf" with a random one. Postgres keeps
# the password it was first created with, so only do this when no database exists yet.
DB_PW=$(get_env POSTGRES_PASSWORD)
PROJECT=$(basename "$PWD" | tr '[:upper:]' '[:lower:]')
if [ -z "$DB_PW" ] || [ "$DB_PW" = "shelf" ]; then
  if docker volume inspect "${PROJECT}_pgdata" >/dev/null 2>&1; then
    [ -n "$DB_PW" ] || set_env POSTGRES_PASSWORD shelf   # the password the old database was created with
    echo "Note: an old database exists, so POSTGRES_PASSWORD stays \"shelf\"."
    echo "      For a random one: ./scripts/stop.sh --reset, then run install.sh again."
  else
    set_env POSTGRES_PASSWORD "$(random_secret)"
  fi
fi

# No Shopify keys yet: run in test mode (stock updates are only logged).
if [ -z "$(get_env SHOPIFY_CLIENT_ID)" ]; then
  set_env SHOPIFY_DRY_RUN true
  DRY="yes"
else
  DRY="no"
fi

cat <<EOF

Done. Secrets were written to .env and broker/ (both are git-ignored).

  Owner page login .... user: $(get_env OWNER_USERNAME)   password: $OWNER_PW

  Broker address ...... $HOST
  Shopify test mode ... $DRY   (fill in SHOPIFY_* in .env and set SHOPIFY_DRY_RUN=false for the real shop)

For the real ESP32, put these in firmware/shelf_node/config.h:
  #define MQTT_HOST "$HOST"
  #define DEVICE_ID "shelf-01"
  #define MQTT_PASSWORD "$SHELF01_PW"
  and paste the contents of broker/certs/ca.crt into CA_CERT.

Next: ./scripts/run.sh
EOF
