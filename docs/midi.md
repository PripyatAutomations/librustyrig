# Portable MIDI backend (ABI v1)

MIDI control is a **host-neutral optional extension** of librustyrig.
Both rrclient and rrserver use `<librustyrig/midi.h>` without linking an
OS-specific MIDI API into their core.

## Architecture

```text
              explicit user-selected MIDI device
                     |       |       |
      Linux ALSA Seq   macOS CoreMIDI   Windows WinMM
                     \       |       /
                  rr_midi_backend_v1()
                            |
         librustyrig: MIDI 1 stream parser / event contract
                            |
             stable user alias + control bank
                    |                 |
              0..10 V CV         Boolean gate
                    \                 /
                host control reactor
                          |
               explicit graph pins/wires
```

The core compiles without libasound, CoreMIDI or WinMM. Each native backend
is a separately installed shared module with a versioned function table.
Windows uses the established WinMM MIDI-1 input API; moving to Windows
MIDI Services or MIDI 2.0 need not change host graph or control code.
macOS uses CoreMIDI. Linux uses ALSA Sequencer; ordinary USB class-compliant
MIDI devices appear through ALSA, not direct USB/libusb access.

On Linux, install the optional `rustyrig-midi` package once as part
of server/client setup. **Normal device administration happens in rrclient:**

- **Local Routing → Add → External → MIDI Controller…** discovers the
  computer's own MIDI ports and manages saved local controller aliases.
- **SrvRouting → choose server → Add → External → MIDI Controller…**
  discovers that server's own MIDI ports and saves/removes mappings over
  the existing authenticated admin transport. Remote clients never probe
  their own USB ports on the server's behalf. An admin may inspect; only
  an owner may change bindings.
- **Explorer → [host] → MIDI Devices** shows the read-only device catalog
  for both local and connected nodes. Remote entries use signed, node-owned
  discovery services; the graph editor first consults this inventory, then
  requests fresh owner-host MIDI discovery if devices have changed.

As an optional hardware diagnostic (not a configuration prerequisite):

```sh
rrmidi-monitor list
rrmidi-monitor watch alsa:CLIENT:PORT desk
```

Run `make midi-module`, `make install-midi` to build/install separately
from `make all`. `make test-midi` uses a mock MIDI provider and **no
hardware, ALSA SDK, GUI, radio, network or PTT**. The monitor accepts
`RR_MIDI_MODULE=/path/to/backend.so` for development or non-default layouts.

## Host contract

1. Call `rr_midi_host_load_installed(...)` to resolve the installed
   optional platform backend, or `rr_midi_host_load(path,...)` for an explicit
   diagnostic/developer override. Neither call selects or opens a device
   or invents a graph route.
2. List MIDI inputs with `rr_midi_host_enumerate()`.
3. Assign a user-facing logical alias such as `desk` or `keys` with
   `rr_midi_control_bank_alias()`. This keeps saved graph names stable
   when ALSA/WinMM port indices change.
4. Open the selected device with `rr_midi_host_open_input()`. Its event
   callback calls `rr_midi_control_bank_event()`. On `present=true`, call
   `rr_midi_control_bank_connect()` to arm the device. On `present=false`,
   call `rr_midi_control_bank_disconnect()` to invalidate all device
   sources immediately, including held buttons and notes. Late events
   from a detached device are rejected until another `present=true`.
5. The control bank publishes named sources, e.g.
   `midi.desk.ch1.cc007`, `midi.keys.ch2.note060`,
   `midi.keys.ch1.bend000`. Values use 0..10 V CV; gate is 0/10 V
   based on the same message. Note On with velocity zero is Note Off.
6. Backend callbacks may run on OS MIDI threads. **Queue** control
   updates onto the chosen host's control domain, then apply them through
   explicitly wired graph ports. Never call the graph editor, a media
   worker, PTT authorization, CAT, or the UI directly from MIDI callbacks.
7. Close the device and unload the backend **before** freeing the control
   bank. The bank serializes updates and disconnect invalidation, and its
   callback must not re-enter the bank.

Current ABI supports MIDI 1 channel voice messages: CC, notes, velocity,
poly/channel pressure, program changes and 14-bit pitch bend. Normalization
for pitch bend is unipolar 0..10 V (5 V center); the consuming graph may
map that to bipolar modulation. SysEx, transport clock, MIDI output/LED
feedback, motorized surfaces, MIDI 2.0 UMP, synthesizer audio, and remote
forwarding are deliberately outside v1.

## Permissions and graph safety

Device-specific source IDs are discovery/runtime identities: the backend
may renumber them on reconnect. Saved graph cables should refer to the
**logical alias**, not the backend ID. Opening a device does not create
wires, transmit audio or change RF controls. The owning host chooses
which explicitly wired inputs may consume MIDI CV. Server PTT policy
and any real-world transmitter interlocks remain authoritative.

A MIDI controller disconnect invalidates all corresponding graph-source
values; no held 10 V gate is retained. No raw MIDI is forwarded over a
RustyRig connection by this module.

## Integration status

**Implemented in this package:** portable header, parser, CV/control bank,
versioned loader, three native input adapters, a USB-device monitor, a
standalone mock-provider regression, and the optional Debian package.

**Implemented in rrclient and rrserver:** local and server device
inventory, signed read-only catalog entries in Explorer, and in-app
creation/configuration dialogs for persistent controller aliases. The
server accepts authenticated `midi-list`, `midi-bind`, and
`midi-remove` operations over the existing administration channel.
No SSH, external monitor, or system shell is needed for routine mapping.

**Still required before MIDI can control a running graph:** client/server
runtime adapters that expose each mapped controller as real CV/gate output
pins, serialized event delivery through their control reactors, MIDI Learn,
and graph-preserved wiring/Properties for each MIDI block. Current
creation dialogs deliberately save **device mappings only**; they do not
yet place a functional control block or open a MIDI input. This avoids
pretending an inert block can operate PTT or a live DSP parameter.

**Catalog access policy:** the discovery entries are currently
read-only, default-visible node-owned services. A future per-user catalog
filter can hide individual devices without changing the backend API.
Catalog visibility is never authorization: the owner server still
checks credentials for MIDI binding changes and eventually for any
control graph attachment.

## Shared note and widget control primitives

The shared `midi.graph.h` API supplies reactor-owned, monophonic
last-note-priority Note to CV state. Each block owns independent state
and selects a device alias (resolved by the host), channel, zero-voltage
note (suggested default MIDI 12), and bend range (suggested ±2 semitones).
Expose PITCH (1 V/oct), GATE (0/10 V), VELOCITY, BEND (5 V center),
MODULATION (CC1), and PRESSURE (channel aftertouch) as CV outputs.
Pitch is held on note release; sustain and overlapping notes are tracked.
On disconnect the gate releases and incoming packets are ignored until
presence is restored. This is monophonic; polyphonic voice allocation
and sample-accurate trigger scheduling are separate future extensions.

For a knob or slider, persist an explicit MIDI binding from the logical
source ID (e.g. `midi.desk.ch1.cc007`) to its stable instance/control ID,
including range and gate/continuous mode. The shared binding evaluator
maps the bank's 0–10 V notifications to the configured target range,
including inversion. Continuous controls hold on unplug; gate targets
release to their configured inactive value. Do not bind an inverted
gate to a safety-sensitive output without an explicit safe-state policy.

MIDI Learn must run through the host control reactor, with explicit
arming and cancellation and no automatic PTT targets. Commit bindings
through the normal graph edit/authorization path and show them in
Properties and on the widget. Apply learned values via the existing
core parameter setter so both the output pin and UI observe one value;
never simulate GTK slider events or write the downstream pin directly.
GTK observes core changes on its main context without feedback loops.
The server publishes changes to subscribed clients using its normal
authorized graph/control channel. Live value changes are not topology
edits and should not create undo entries. Device aliases, binding config,
and block IDs persist; live gates do not. Host adapters, binding
persistence, MIDI Learn UI and graph pin registration remain to be
implemented; this API alone does not activate any hardware routing.
