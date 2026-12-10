#!/usr/bin/env bash
# Stops the system. Data (database, broker) is kept.
# Usage: ./scripts/stop.sh            stop, keep data
#        ./scripts/stop.sh --reset    stop and delete all data (empty database next time)
set -euo pipefail
cd "$(dirname "$0")/.."

# Placeholders only for reading docker-compose.yml when .env is missing; nothing is started.
export POSTGRES_PASSWORD="${POSTGRES_PASSWORD:-unused}" SIMULATOR_PASSWORD="${SIMULATOR_PASSWORD:-unused}"

if [ "${1:-}" = "--reset" ]; then
  docker compose down --volumes
  echo "Stopped. All stored data was deleted."
else
  docker compose down
  echo "Stopped. Data is kept; start again with ./scripts/run.sh"
fi
