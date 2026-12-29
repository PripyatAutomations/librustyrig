# RustyRig worker and subprocess interfaces

Status: development contract, `v1.2.1-pre`. This document describes the
current interfaces and the boundaries we are converging on; it does **not**
mean every graph page or worker type is already live on both hosts.

## Execution domains

| Graph domain | Implementation | Owner |
| --- | --- | --- |
| Routing / shared native blocks | `librustyrig-patchbay`, `librrpb-core` and modules | Client/server graph host |
| GStreamer | `fwdsp` child process | Shared `libfwdspmgr` supervisor |
| LV2 | `rrlv2dsp` child process using Lilv | Same shared `libfwdspmgr` supervisor |
| GNU Radio | Separate GR worker integration (not the LV2/Gst parser) | Graph host/GR supervisor |
| Modems | Native worker / modem-specific adapters | Modem supervisor |
| Rig backends | Backend instance + serialized operation worker; possibly transport helpers | Server rig/backend owner |

**A page is an execution boundary, not a menu category.** Both GStreamer
and LV2 pages can expose the same typed INSIDE connector interface; placing
an IC creates its own execution instance. The Add menus select plugin types.
GStreamer pages can continue wrapping LV2 factories when deliberately chosen,
but native LV2 pages retain canonical LV2 URIs and run through `rrlv2dsp`.
Do not silently change between the engines.

## Common DSP process protocol (fwdsp and rrlv2dsp)

The current implementation is `libfwdspmgr/fwdsp-mgr.[ch]`. It owns
subprocess spawn, process profiles, restart limits, pipes, reactor callbacks,
lifetime, READY state, typed numeric controls, and worker disposal.
Neither DSP worker owns a room, mixer, graph wire, rig, or PTT decision.

- **fd 0:** input PCM from supervisor; **fd 1:** processed PCM returned to
  supervisor; **fd 2:** logs and one-line readiness/failure handshake.
- **fd 3:** separate control channel. POSIX uses a sequenced-packet socket;
  the Windows fwdsp transport uses a binary pipe. The control packet is
  exactly `struct fwdsp_control_msg` in `libfwdspmgr/fwdsp-mgr.h`.
- PCM is framed: four-byte **big-endian** payload length, followed by raw
  audio bytes. The high bits of the length word are reserved for fwdsp
  stream-header/tap/discontinuity flags; `rrlv2dsp` v1 rejects all flags.
  `rrlv2dsp` v1 expects mono interleaved S16LE and bounds each frame to
  65,536 bytes. Do not write unframed samples or assume the whole frame is
  returned by one `read()`.
- `RRREADY1 PLAYING\n` on stderr authorizes the supervisor to mark a
  native worker READY; `RRFAIL1 PLAYING\n` indicates startup failure.
  Spawn success is **not** proof of an executable DSP chain.
- The supervisor sends `FWDSP_CTRL_SET_PROPERTY` with exact element identity,
  property/port symbol and a finite double stored at the beginning of the
  fixed control packet's payload. `rrlv2dsp` v1 accepts only published LV2
  scalar ControlPort inputs (and never arbitrary function pointers, events,
  filenames, or property objects). `FWDSP_CTRL_SHUTDOWN` ends a worker.
- PCM clocks must be resolved by the host before spawn (LQ 16 kHz, HQ
  44.1 or 48 kHz). No default rate and no hidden converter. A mismatch is
  an invalid graph transition and should retain/disable the affected wire.
- The worker output callback is invoked on the shared manager reactor, not
  a hardware audio callback. Callers must not block, hold GUI state or
  allow a retired generation to publish into a replacement.

Native LV2 startup uses the existing processor API family:
`fwdsp_lv2_processor_start(name,recipe,callback,user)`,
`fwdsp_audio_native_processor_ready(name)`, `fwdsp_processor_write()`,
`fwdsp_processor_set_property()`, and `fwdsp_processor_stop()`.
The source keeps the supervisor's historical prefix; that is **not** a
requirement for future public API names.

### Native LV2 executable and the INSIDE boundary

A specialized page is still a **typed RustyRig graph**, not a PCM-only
canvas. Its normal graph representation permits BOOL, NUMBER/CV, PCM,
SERIAL, SPECTRUM, STRING, IQ, REAL, MIDI, MESSAGE/RPC, and other registered
signal contracts. Types, clock constraints and explicit fan-in belong to
each pin. A connection is always private to that definition unless the
user explicitly **Exposes** it on the single **INSIDE** connector. The
outside parent graph references only those public IC pins and cannot
address or share a private block. Every placed IC owns its own graph
execution identity and plugin state; sharing a definition never shares
live state. This is a permanent topology rule, not a compatibility shim.

The type-neutral graph model is broader than the execution capabilities
of any one backend. Do **not** coerce unsupported events to PCM, export
private pins implicitly, or claim all signal types are executable by the
current Lilv host.

`rrlv2dsp --list` enumerates canonical LV2 URIs. A native page stores
`lv2:<canonical URI>`, while GStreamer pages retain factory IDs.

The **v4** native recipe serializes a bounded mixed-type DAG:

```text
lv2v4|48000|2|1|0|1|2|source|urn%3Aexample%3Asrc|target|urn%3Aexample%3Adst|0|1|0|1|2|cv%3Aout|cv%3Ain|0|1|9|midi%3Aout|midi%3Ain
```

Header: sample rate, node count, number of PCM edges, public PCM input
and output node indices, and number of auxiliary edges. Next come
instance-private node/URI pairs, PCM edge pairs, and auxiliary edges
`source-index|target-index|signal-type|source-port|destination-port`.
Port names are percent-encoded and must match the actual plugin symbols.
All edges participate in cycle rejection and topological scheduling;
PCM connectivity and explicit mix policy are validated separately.

The worker currently schedules up to 16 native LV2 nodes with up to 64 private
typed edges, subject to the 1023-byte recipe budget. PCM fan-out and
opt-in PCM joins remain supported; processing converts S16LE to float
only at the subprocess boundary.

**NUMBER/CV:** `cv:<LV2 port symbol>` connects real LV2 CVPort
float buffers or scalar ControlPorts between scheduled effects.
An input may also be exposed through INSIDE, where a saved outer
NUMBER cable and the core reactor deliver held CV values. The worker
refreshes each block from the held value before applying internal
modulation, preventing cumulative offsets.

**MIDI:** `midi:<LV2 Atom port symbol>` identifies an actual Atom MIDI
input or output. Plugins may carry both directions under distinct names.
The subprocess uses a shared URID table and bounded per-effect Atom queues
to forward validated MIDI 1.0 short events along private MIDI edges.
Public MIDI inputs must be explicitly exposed through INSIDE and wired
to a typed parent MIDI source. Worker control messages carry both the
private effect identity and Atom input symbol. MIDI events are currently
block-timed, not sample-accurately timestamped. SysEx is not supported.

**Typed output through INSIDE:** native LV2 CV outputs and MIDI Atom
outputs now publish separate typed frames, distinguished from PCM on the
subprocess stdout protocol. The shared supervisor validates and dispatches
those frames on the core reactor. The client resolves each private LV2
node/port to an explicitly published INSIDE output binding, then to
type-matched, saved parent wires feeding another placed LV2 IC. No private
block can address another instance directly. CV output values are
refreshed periodically even if unchanged, to survive asynchronous READY
publication; MIDI remains a block-timed event stream. Cross-IC zero-delay
feedback loops are rejected. Non-IC consumers of those public outputs
still need graph-host adapters.

**Instrument execution:** an LV2 definition may expose MIDI/CV inputs
and PCM output **without any public PCM input**. In a v4 recipe, the
public-input node index is equal to the node count. The child supplies
its own monotonic 20 ms DSP clock (16, 44.1 or 48 kHz), independent of
incoming control events; it never creates a dummy parent PCM cable.
Audio-only and CV/MIDI helper nodes may participate in the DAG if they
contribute causally to the published audio output. The editor can place
an instrument block without a sink pin, and can browse installed plugin
URIs by invoking `rrlv2dsp --list`, without linking Lilv into GTK.

**Standard host features:** the native processor now advertises URID
map/unmap, an LV2 options array (sample rate, min/max/nominal block
length, Atom sequence capacity), and bounded block processing. Plugins
requiring unsupported features still fail explicitly before READY.

**Open runtime work:** outside graph adapters for non-IC CV/MIDI consumers,
sample-accurate CV buffers and MIDI timestamps, native typed adapters
for BOOL, SERIAL, SPECTRUM, STRING, IQ, REAL, MESSAGE/RPC and custom
signal classes, stereo/multiple independent PCM outputs, LV2 plugin
state snapshots and transactional rollback, server-side execution and
Windows validation. The graph may store these typed wires through
INSIDE, but an unsupported worker execution contract must be reported
rather than coerced into PCM. Control-only graphs with **no audio
output at all** still require a dedicated event-driven worker mode.

## Modem subprocess boundary

The **different** generic modem contract is
`libfwdspmgr/dsp-worker.h` (`rr_dsp_worker_ports_t`):

- Child fd 0/1: application serial/bytes/packets (duplex); supervisor holds
  the corresponding `serial_fd`.
- Child fd 3: out-of-band control channel.
- Child fd 4: radio RX PCM **into** the modem; child fd 5: modem TX PCM
  **out** to the server.
- A typed format declares S16LE or F32LE, actual sample rate, channels and
  bytes vs. packets vs. PCM for each side. The modem may internally convert
  but must declare its external clock contract.
- Only the authenticated rig/server host decides whether the modem's TX
  output can reach a radio. Spawning a decoder or receiving modem bytes
  is not authorization to key a transmitter.
- Node.js/npm/JS/WASM bridges are not valid modem execution backends:
  native C/C++ worker code only.

This is intentionally not interchangeable byte-for-byte with the **framed**
fwdsp/rrlv2dsp stdout stream. The shared abstractions are typed ports,
supervised lifecycle, explicit permissions and failure reporting. Do not
relabel fd 4/5 modem audio as fd 0/1 fwdsp PCM without an adapter.

## Radio backend interface

`rrserver/backend.instance.c` owns backend registration, instance
creation/destruction and control dispatch. `rrserver/backend.worker.c`
serializes hardware operations per backend instance using an operation
queue and completion/observation path. That *worker* is normally a
thread-owned backend executor, not by definition an external executable.
Specific backends may additionally use out-of-process transports.

- Backend identity, VFO control and observation belong to `rrserver`.
- Graph nodes may request rig control but do not bypass the authenticated
  server's authorization, TX/PTT watchdog or hardware safety policy.
- Backend-specific subprocess transports must document their arguments,
  fd map, control protocol, error semantics and restart policy before
  sharing supervisor primitives with modem/DSP workers.
- A backend reporting an error or disappearing must fail closed for
  transmit and leave published graph socket identities inspectable.

## Lifecycle and release gates

1. Parse and validate a definition with no side effects.
2. Resolve signal types, public pins, plugin availability and sample clocks.
3. Allocate an instance-private worker ID from the complete placement path.
4. Start an isolated candidate. Require READY and bounded warm-up if needed;
   warm-up must not escape through an external graph wire.
5. Only the owning graph's quiesced publish step activates actual wires,
   with PTT inhibited during unsafe transitions.
6. On graph edit, retarget or hot replacement: preserve identity/wires,
   drain prior callback generations, activate new state only after validation;
   roll back if any step fails.
7. On disconnect, shutdown or crash: stop publication, retire the process,
   record errors and clean up outstanding input frames.

Some steps remain TODO for server-side LV2 activation, multi-output PCM taps,
full CV/MIDI graph scheduling, state snapshot/restore and generic hot replacement. Those should
not be confused with the existence of `rrlv2dsp` source.

`make test` includes pure LV2 recipe validation. No automatic build/CI is
implied by editing this document.
