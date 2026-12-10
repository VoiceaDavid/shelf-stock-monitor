#!/usr/bin/env bash
# Opens the keyboard of the shelf simulator, which runs as the "simulator" service.
# Type "1 7" = position 1 now holds 7 items.
# Leave with Ctrl+P then Ctrl+Q (the simulator keeps running).
set -euo pipefail
cd "$(dirname "$0")/.."

if [ -z "$(docker compose ps -q simulator 2>/dev/null)" ]; then
  echo "The simulator is not running. Start everything with ./scripts/run.sh"
  exit 1
fi

echo "Shelf simulator: type '<position> <count>' (e.g. 1 7), then Enter."
echo "Leave with Ctrl+P then Ctrl+Q. Press Enter once to see the prompt."
exec docker attach "$(docker compose ps -q simulator)"
