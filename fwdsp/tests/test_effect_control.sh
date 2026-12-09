#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
if [[ ! -x fwdsp-worker ]]; then
  echo "SKIP: build fwdsp-worker before running the effect-control IPC test"
  exit 0
fi
python3 fwdsp/tests/effect_control.py
