#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
python3 fwdsp/tests/hq_media_roundtrip.py
