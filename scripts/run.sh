#!/usr/bin/env bash
# Starts the whole system (db, mosquitto, api) in Docker and waits until it answers.
# Usage: ./scripts/run.sh
set -euo pipefail
cd "$(dirname "$0")/.."

if [ ! -f .env ] || [ ! -f broker/certs/ca.crt ] || [ ! -f broker/config/passwd ]; then
  echo "Not installed yet. Run ./scripts/install.sh first."
  exit 1
fi

docker compose up -d --build
# Reload the broker so it picks up passwords created by a new install.sh run.
docker compose restart mosquitto >/dev/null

printf "Waiting for the service"
for _ in $(seq 1 45); do
  if curl -fs http://localhost:8000/health >/dev/null 2>&1; then
    echo " ready."
    echo
    echo "  Owner page .... http://localhost:8000"
    echo "  Login ......... user: $(sed -n 's/^OWNER_USERNAME=//p' .env | tail -n 1)   password: see OWNER_PASSWORD in .env"
    echo "  JSON API ...... http://localhost:8000/api/positions  (same login)"
    echo "  API docs ...... http://localhost:8000/docs"
    echo "  Live logs ..... docker compose logs -f api"
    echo "  Fake shelf .... ./scripts/simulate.sh"
    exit 0
  fi
  printf "."
  sleep 2
done
echo
echo "The service did not answer within 90 s. See: docker compose logs api"
exit 1
