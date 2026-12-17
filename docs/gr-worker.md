# GNU Radio worker integration (initial runtime boundary)

The first host-neutral GNU Radio worker contract is now in
`<librustyrig/gr.worker.h>`. The standalone GPLv3 worker is implemented separately in
`rustyrig-modems-gpl3/gnuradio/`, with an optional native C++ GNU Radio
3.10 scheduler and the same RRGR/RRGI protocol. The GPL2 library still
contains only control-plane types; it cannot launch or authorize that
worker by itself. Host activation and streaming integration are pending.

## Plan → island

`rr_compound_plan_build()` already flattens nested schematic compound
definitions into native typed wires and maximal connected same-provider
islands. `rr_gr_island_extract(plan, island_id, ...)` selects one `gr`
island, returning native instance/plugin identities, internal typed wires
and ingress/egress edges across the host boundary. Parent compound
boundaries do **not** spawn worker processes. All externally connected
edges require explicit signal type and sample rate; 0 is *not* a
permission to guess 16/48 kHz or insert a resampler.

This inventory is **not** trusted as an execution authorization: the host
must resolve each plugin against an installed, versioned provider
registry and enforce permission, endpoint, clock, resource and TX policy.
A plugin string is data, never executable code or a filesystem path.

## Worker frame v1

A 32-byte little-endian header precedes every packet:

| Bytes | Field |
| --- | --- |
| 0–3 | ASCII `RRGR` |
| 4–5 | version 1 (uint16) |
| 6 | message kind (uint8) |
| 7 | flags (uint8) |
| 8–11 | island ID (uint32) |
| 12–15 | payload byte count (uint32, max 4 MiB) |
| 16–23 | sequence (uint64) |
| 24–27 | typed signal ID (uint32; DATA only) |
| 28–31 | sample rate Hz (uint32; DATA only) |

Kinds: HELLO, CAPABILITIES, PREPARE, PREPARED, ACTIVATE, STOP,
DATA, STATUS, ERROR, HEARTBEAT. Only DATA may set the discontinuity
flag. All headers are checked before a caller consumes payload bytes.
A DATA payload is **not** automatically raw stereo PCM: its signal type
comes from the graph and must be negotiated with the worker (complex IQ,
real float samples, PCM formats, etc). A worker must reject unsupported
formats, clocks and versions rather than guessing.

PREPARE and ACTIVATE are deliberately separate; an executor must not
begin processing based only on a new catalog/page edit.

## PREPARE island manifest v1

`rr_gr_island_manifest_size()`, `rr_gr_island_manifest_encode()` and
`rr_gr_island_manifest_decode()` round-trip a complete **validated island
inventory**. The exact manifest bytes become a PREPARE payload; no base64
and no native structure memcpy over the pipe.

The payload starts with a 20-byte little-endian header: ASCII `RRGI`,
version 1 (u16), zero flags (u16), island ID (u32), node count (u16),
wire count (u16), boundary count (u16), and zero reserved (u16). Nodes
have length-prefixed instance path and plugin ID; wires have four
length-prefixed endpoints plus type/rate u32; boundary records have
four named endpoints, type/rate u32 and four bytes with direction in
the first byte. All identity strings are nonempty printable 7-bit
strings without embedded NUL; decoding rejects duplicates, unknown
internal nodes, unsupported flags, trailing bytes and truncated data.

The control message still needs to be wrapped in the existing 32-byte
RRGR PREPARE frame header. The worker **must not** treat a valid manifest
as permission to execute a plugin or open a device.

This stays in GPL-2.0-only librustyrig, which does not link against GNU
Radio. GNU Radio 3.x libraries are GPLv3-or-later: any actual C++
GNU Radio worker must be independently licensed and launched as a
separate executable using the protocol boundary.

## Pending execution work

- Extend the validated PREPARE manifest with provider-owned typed
  property values and immutable block-descriptor versions; the current
  binary manifest carries node/edge/boundary identities only.
- Expand the optional GPLv3 `rrgnuradio` implementation from its initial
  linear, receive-only IQ CF32 → REAL F32 block chain to multiport islands,
  typed property bindings and rate-changing processing. `make test-gnuradio`
  in `rustyrig-modems-gpl3` exercises its initial independent scheduler.
- Supervise the worker, bridge its typed IQ/real/audio streams to
  RustyRig's host graph, and activate only after all endpoints have
  passed existing graph and safety validation.
- Add RF-rate DDC / FIR / AM / USB / LSB / CW templates and host-owned
  properties. No silent sample-rate change, resampling or PTT grants.

Run `make test-gr-worker` for the portable C contract and compound
island regression; this target does not need the GNU Radio dependency.
