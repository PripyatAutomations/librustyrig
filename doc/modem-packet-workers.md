# Stateful packet modems in RustyRig (work in progress)

MODEM73, Mercury and Data2G will use the **existing external modem worker
supervisor**, rather than their own independent radio/PTT/audio owners.
Their upstream TNCs differ: MODEM73 exposes a KISS TCP interface, while
Mercury and Data2G expose VARA-style control/data interfaces. The common
RustyRig boundary is *opaque packet bytes plus link status*.

- Host application port: KISS binary on fd0 (to worker) and fd1 (from worker).
  Explicit `RR_DSP_PORT_PACKETS` is required; the existing text decoder mode
  continues to use `RR_DSP_PORT_BYTES` without behavior changes.
- Worker FD3: bounded, validated status records `LINK STATE`, `LINK SNR`,
  `LINK RATE`, `LINK BUFFER`, `LINK TX_REQUEST`, `LINK TX_DONE` (see
  `modem-link.h`). These are untrusted telemetry; TX_REQUEST cannot key a rig
  or bypass host route/permission/PTT checks.
- FD4: receive-only PCM from the **actual radio source** at its declared
  rate; FD5: generated TX PCM **only after the host's lease/echo gate**.
  Neither worker nor TNC may open a rig, capture soundcard or assert PTT.
- Packet frames: KISS DATA frames, up to `RR_MODEM_LINK_MAX_PACKET` bytes (8191 bytes). This preserves MODEM73's 6144-byte frames; the APRS-specific parser retains its 2048-byte limit.
  KISS commands/non-data frames are rejected at the RustyRig application
  boundary. KISS payloads remain opaque—do not assume AX.25/APRS framing.
- Half-duplex ownership: request PTT through the existing radio permission
  path; wait for an actual rig/server PTT echo before accepting worker PCM.
  Drain/discard all unsolicited FD5 traffic. Release on timeout, disconnect,
  cancellation, route/permission change or worker death. No native upstream
  automatic keying may bypass this gate.
- Existing PSK/Olivia are explicitly reviewed TX engines. All new packet
  engine names default to RX-only until the complete sample-clock, backpressure,
  session, timeout and rig/PTT tests pass. Do not infer TX permissions from
  installed files or upstream capabilities.
- RRserver should own the modem whenever the radio audio/PTT clock is there;
  rrclient sends permitted session requests and renders status. Store
  application payloads locally by default, not in global chat or cluster logs.

Implementation stages:
1. **Implemented:** shared bounded KISS parser/encoder, split request/packet/
   PCM authorization gates, binary worker ABI documentation and standalone CI.
2. Next: unify the host's typed application packet port, backpressure and
   bounded session/status event parser. Reuse the existing DSP worker launcher.
3. Add individual opt-in adapters for MODEM73 (KISS), Mercury and Data2G
   (control+data). Each must operate on host-provided PCM without opening
   sound devices or direct rig PTT.
4. Add optional separate worker packages and deterministic loopback RF/ARQ
   tests before enabling any packet TX. Native source availability, build
   options and licenses are checked at pinned upstream revisions.

No packet modem is currently enabled for TX by this foundation.
