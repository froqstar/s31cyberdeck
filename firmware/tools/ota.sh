#!/usr/bin/env bash
# Build + push firmware to the cyberdeck over the tailnet.
# See docs/ota-feasibility.md.
#
#   ./ota.sh [tailnet-ip]        default: 100.105.115.66
#
# Config-HTTPD password: $ML_HTTP_PASSWORD, else ~/.config/cyberdeck-httpd-password.
# The deck generates it on the first boot with the OTA server enabled and
# prints it to the log once ("Config UI password generated") — stash it in the
# file above; it is never committed.
set -euo pipefail
cd "$(dirname "$0")/.."

HOST="${1:-100.105.115.66}"
PW="${ML_H…?""}"
[ -n "$PW" ] || PW="$(cat "$HOME/.config/cyberdeck-httpd-password" 2>/dev/null || true)"
[ -n "$PW" ] || { echo "no password: set ML_HTTP_PASSWORD or ~/.config/cyberdeck-httpd-password" >&2; exit 2; }

idf.py --preview build

ML_HTTP_PASSWORD="$PW" python3 tools/ml_ota.py build/cyberdeck.bin "$HOST"