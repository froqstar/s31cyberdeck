#!/usr/bin/env bash
# Build + push firmware to the cyberdeck over the tailnet.
# See docs/ota-feasibility.md.
#
#   ./ota.sh [tailnet-ip]        default: 100.105.115.66
#
# Config-HTTPD auth: the deck runs patched MicroLink (auth off — empty
# ML_CONFIG_HTTPD_PASSWORD, server bound to the deck's tailnet IP only).
# A device with a password set still works: $ML_HTTP_PASSWORD, else
# ~/.config/cyberdeck-httpd-password if present.
set -euo pipefail
cd "$(dirname "$0")/.."

HOST="${1:-100.105.115.66}"
PW="${ML_HTTP_PASSWORD:-}"
[ -n "$PW" ] || PW="$(cat "$HOME/.config/cyberdeck-httpd-password" 2>/dev/null || true)"

idf.py --preview build

ML_HTTP_PASSWORD="$PW" python3 tools/ml_ota.py build/cyberdeck.bin "$HOST"