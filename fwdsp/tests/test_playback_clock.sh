#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
${CC:-cc} -std=gnu11 -I. -Iinclude -ffunction-sections -fdata-sections \
   -DVERSION=\"$(dpkg-parsechangelog -S Version)\" fwdsp/tests/playback_clock.c -Wl,--gc-sections -L. -Wl,-rpath,"$PWD" \
   -lfwdspmgr $(pkg-config --cflags --libs librustyaxe librrprotocol gstreamer-app-1.0 gstreamer-check-1.0) -lm -pthread \
   -o "$work/playback-clock"
"$work/playback-clock"
