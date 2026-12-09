#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
${CC:-cc} -I. $(pkg-config --cflags glib-2.0 librustyaxe librrprotocol) libfwdspmgr/tests/quality.c -L. -Wl,-rpath,"$PWD" -lfwdspmgr $(pkg-config --libs librrprotocol librustyaxe glib-2.0) -o "$work/quality"
"$work/quality"
