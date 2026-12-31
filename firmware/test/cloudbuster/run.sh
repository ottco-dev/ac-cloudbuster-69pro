#!/bin/sh
# Host-Test (macOS): baut mit cc + ASan/UBSan in ein Temp-Verzeichnis und prueft gegen die Python-Treiber.
set -e
cd "$(dirname "$0")"
C=../../components/cloudbuster
SRC="${CLOUDBUSTER:-$HOME/Projects/grower-cloudbuster}"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
cc -std=c11 -g -Wall -Wextra -Werror -Wno-unused-parameter -fsanitize=address,undefined -fno-sanitize-recover=all \
   -I$C/include -I$C/proto harness.c $C/proto/*.c -o "$OUT/harness"
HARNESS="$OUT/harness" CLOUDBUSTER="$SRC" PYTHONDONTWRITEBYTECODE=1 "$SRC/.venv/bin/python" test.py "$@"
