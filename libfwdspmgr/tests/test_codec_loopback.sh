#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the actual GStreamer codec elements using 16k mono S16LE PCM.
# Fail on a broken installed codec; explicitly skip absent plugin families.
set -euo pipefail
if ! command -v gst-launch-1.0 >/dev/null 2>&1 || ! command -v gst-inspect-1.0 >/dev/null 2>&1; then
  echo 'SKIP: GStreamer codec loopback (gst-launch/gst-inspect unavailable)'
  exit 0
fi
export GST_DEBUG_NO_COLOR=1
run_codec() {
  local name="$1"; shift
  local element
  for element in "$@"; do
    if ! gst-inspect-1.0 "$element" >/dev/null 2>&1; then
      echo "SKIP: ${name} codec loopback (missing ${element})"
      return 0
    fi
  done
  echo "Testing ${name} codec loopback with real PCM"
  case "$name" in
    opus)
      gst-launch-1.0 -q -e audiotestsrc num-buffers=40 samplesperbuffer=320 wave=sine \
        ! audio/x-raw,rate=16000,channels=1 ! audioconvert ! opusenc frame-size=20 \
        ! opusdec ! audioconvert ! fakesink sync=false ;;
    oggv)
      gst-launch-1.0 -q -e audiotestsrc num-buffers=40 samplesperbuffer=320 wave=sine \
        ! audio/x-raw,rate=16000,channels=1 ! audioconvert ! vorbisenc \
        ! oggmux ! oggdemux ! vorbisdec ! audioconvert ! fakesink sync=false ;;
    flac)
      gst-launch-1.0 -q -e audiotestsrc num-buffers=40 samplesperbuffer=320 wave=sine \
        ! audio/x-raw,rate=16000,channels=1 ! audioconvert ! flacenc blocksize=320 \
        ! flacparse ! flacdec ! audioconvert ! fakesink sync=false ;;
  esac
  echo "PASS: ${name} encode/decode loopback"
}
run_codec opus opusenc opusdec audioconvert fakesink
run_codec oggv vorbisenc vorbisdec oggmux oggdemux audioconvert fakesink
run_codec flac flacenc flacparse flacdec audioconvert fakesink
