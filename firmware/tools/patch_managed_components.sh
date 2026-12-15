#!/bin/sh
# Re-apply local patches to managed_components after a refetch
# (rm -rf managed_components && idf.py reconfigure wipes them — gitignored).
# Run from firmware/: sh tools/patch_managed_components.sh
set -eu

COMP=david-cermak__libssh/port/idf_compat.h
[ -f "$COMP" ] || { echo "missing $COMP — run idf.py reconfigure first" >&2; exit 1; }

# libssh aliases NI_NUMERICHOST to lwIP's AI_NUMERICHOST (0x04); espressif's
# sock_utils getnameinfo() only accepts the POSIX value 0x1 and returns
# EAI_BADFLAGS otherwise → every ssh_connect() dies with
# "getnameinfo failed: Success" before any TCP. Force 0x1.
if grep -q "#define NI_NUMERICHOST AI_NUMERICHOST" "$COMP"; then
    sed -i 's/#define NI_NUMERICHOST AI_NUMERICHOST/#define NI_NUMERICHOST 0x1/' "$COMP"
    echo "patched $COMP"
else
    echo "$COMP already patched (or pattern changed)"
fi