# Worker integration tests

Run `make test-worker` in librustyrig. These tests use the built `fwdsp-worker`, not an application checkout's removed `bin/fwdsp`. The codec and switching fixtures read configured client/server pipelines from sibling rrpk source checkouts; use `RRCLIENT_TEST_CONFIG`, `RRSERVER_CONFIG`, and `RRSERVER_PIPELINES_CONFIG` to override. Install the appropriate GStreamer codec plugins and development headers for the extended tests. The normal `make test` remains the headless runtime and DSP-manager test suite.

## HQ Opus client/server codec regression

Run from the `librustyrig` checkout after building the fwdsp worker:

```sh
make test-hq-media
```

This test compiles the **actual default fwdsp codec recipes** and runs
real framed subprocess encoders/decoders through a simulated media exchange:
client TX → server RX → server TX → client RX, and the reverse. It covers
`opus` (16 kHz mono), `op48` (48 kHz mono) and `ops2` (48 kHz stereo)
using 20 ms blocks. Both stereo lanes carry different test tones, so an
accidental downmix/duplication is detected. The test validates the 28-byte
RustyRig binary media header (codec ID, direction, stream, sequence, length)
at each simulated network hop.

`make test-worker` also runs it automatically. Install the GStreamer
Opus encoder/decoder plugins; no physical sound card is needed. This
proves worker PCM compatibility and media framing, **not** actual
authentication, PTT arbitration, WebSocket delivery, mesh relaying, or
hardware TX. Those require a real paired rrclient/rrserver test.

The separate `make test-audio-route-compounds` and
`rrserver` audio-routing regressions verify the negotiated PCM rate and
independent L/R transport descriptor shapes.
