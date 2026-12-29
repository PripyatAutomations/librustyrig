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

### Native LV2 executable

`rrlv2dsp --list` lists the installed LV2 plugins' canonical URIs.
A native page stores `lv2:<canonical URI>`; a GStreamer page continues
using GStreamer factory IDs. There is no silent backend substitution.

The native recipe now describes a bounded **directed acyclic graph**:

```text
lv2v3|48000|3|3|0|2|split|urn%3Aexample%3Asplit|side|urn%3Aexample%3Aside|join|urn%3Aexample%3Ajoin|0|1|0|2|1|2
```

The header fields are sample rate, node count, PCM-edge count, public-input
node index, and public-output node index. They are followed by pairs of
internal node IDs and percent-encoded canonical plugin URIs, then pairs
of edge indices. The compiler sorts nodes topologically from actual graph
wires; it does not depend on placement order. Native chains allow up to
16 effects and 64 explicit PCM edges, bounded by the 1023-byte process
recipe limit. Source fan-out is supported. A join requires the destination
PCM input to be explicitly marked **allow_mix**; the worker sums source
buffers and clamps nonfinite/out-of-range audio rather than inventing a
hidden mixer or resampler. Cycles, disconnected nodes and invalid clock or
port contracts fail before worker activation.

Lilv instantiates the entire graph in one external process *per placed IC*.
Each scheduled node receives its upstream float buffers; S16LE is converted
only at the process boundary. The shared supervisor provides start, READY,
bounded backpressure, error, pause, flush, shutdown, process identity and
worker-control facilities. The plugin code has no radio/PTT authority.

**CV input:** LV2 `CVPort` input ports receive an audio-rate float buffer
filled with the most recently accepted scalar CV value for that processing
block. An IC may expose a `NUMBER` input pin named `cv:<LV2 symbol>`.
The client reactor resolves the public binding to a specific placed worker
and forwards a finite numeric value with `FWDSP_CTRL_LV2_CV`.
That is a block-held CV value, **not yet a sample-accurate CV graph cable**.
CV output/inter-effect CV wiring remains a separate typed-executor task.

**MIDI input:** the common patchbay signal type is
`RR_SIGNAL_MIDI=9` (distinct from `SERIAL=4` and `MESSAGE=0x10`).
An IC may expose a `MIDI` input pin named `midi`, targeting a native LV2
AtomPort that advertises MIDI event support. The client core reactor resolves
the exact public binding and sends validated MIDI 1.0 short messages
(one to three bytes) over the control channel. `rrlv2dsp` maintains a
shared URID map and a bounded queue per effect; events are written into
LV2 Atom Sequences at the start of the next DSP processing block.
SysEx and arbitrary SERIAL data are rejected. This is **block-timed**,
not yet timestamped/sample-accurate MIDI. Automatic MIDI device/graph
wire subscriptions, MIDI output routing, and synth plugins with no audio
input remain open.

A native plugin may expose normal scalar ControlPorts, mono audio in/out,
CVPorts, and one MIDI Atom input port. Plugins with unsupported required
host features, multichannel audio, unsupported Atom outputs, or other port
classes fail before READY. Stereo, live plugin state transfer, arbitrary
mixed signal edges, server-side worker activation and Windows validation
remain incomplete.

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
