#!/usr/bin/env bash
# Runs the unit tests (only Docker is needed).
#   - cloud service: pytest (cloud/tests), in a container
#   - shelf counting logic: C++ test (firmware/test), with the local compiler if there is one,
#     otherwise in a container
# Usage: ./scripts/test.sh
set -euo pipefail
cd "$(dirname "$0")/.."

echo "== Cloud service tests (pytest)"
docker run --rm -v "$PWD/cloud:/srv" -w /srv python:3.12-slim sh -c \
  "pip install -q --disable-pip-version-check --root-user-action=ignore -r requirements-dev.txt >/dev/null \
   && python -m pytest -q -p no:cacheprovider"

if [ -f firmware/test/test_counting.cpp ]; then
  echo
  echo "== Shelf counting logic tests (C++)"
  if command -v g++ >/dev/null 2>&1; then
    g++ -std=c++17 -Wall -Werror -Ifirmware/shelf_node firmware/test/test_counting.cpp -o /tmp/test_counting
    /tmp/test_counting
  else
    docker run --rm -v "$PWD/firmware:/fw" -w /fw/test gcc:13 sh -c \
      "g++ -std=c++17 -Wall -Werror -I../shelf_node test_counting.cpp -o /tmp/test_counting && /tmp/test_counting"
  fi
fi

echo
echo "All tests passed."
