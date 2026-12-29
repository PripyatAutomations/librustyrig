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

`rrlv2dsp --list` lists installed plugins' canonical LV2 URIs using Lilv.
A native LV2 page stores `lv2:<canonical URI>`, not a GStreamer factory.

The versioned worker recipe is a **complete, explicit serial chain**:

```text
lv2v2|48000|2|equalizer|urn%3Aexample%3Aeq|compressor|urn%3Aexample%3Acompressor
```

The fields are PCM rate, effect count, then pairs of stable internal block
ID and percent-encoded canonical LV2 URI in **execution order**. The pure
compiler in `libfwdspmgr/lv2.recipe.h` follows saved `src → sink`
cables rather than editor insertion order, requires one public IN and one
public OUT, rejects disconnected/cyclic/branched layouts, and validates
every typed PCM pin and clock. Maximum 16 effects and 1023 bytes of
serialized recipe. This is prerelease v2; the old experimental v1 format
is intentionally not supported.

`rrlv2dsp` validates each plugin and its required host features *before*
reporting READY, instantiates each plugin with Lilv, and connects its
float audio input/output buffers in the compiled order. Framed S16LE mono
crosses the subprocess boundary only once per chain, not once per effect.
Numeric control packets address an **individual effect's stable node ID**
and its LV2 port symbol, so similarly named controls on adjacent effects
do not collide. Pause suppresses output; shutdown retires all effects.

**Current restrictions:** a linear mono chain with exactly one audio input
and output per effect, scalar ControlPorts, and explicit 16/44.1/48 kHz
PCM contract. Branched graphs, multiple independent taps, stereo,
Atom/MIDI/CV/event ports, plugin-required host features, state snapshots
and seamless multi-generation replacement remain unsupported. Plugins
requiring those features fail before READY. One process belongs to each
*placed IC*, regardless of the number of effects inside. This stage is
POSIX-oriented; Windows requires separate validation.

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

Some steps remain TODO for server-side LV2 activation, branched native LV2 graphs and taps,
state snapshot/restore and generic hot replacement. Those should
not be confused with the existence of `rrlv2dsp` source.

`make test` includes pure LV2 recipe validation. No automatic build/CI is
implied by editing this document.
