# RustyRig Block Identity Contract (v1)

The **plugin type**, **graph instance**, **port symbol**, and **display title** are distinct properties. The type registry in `include/librustyrig/block.registry.h` is independent of GTK and the executing DSP engine.

## IDs

- Builtin plugin: `rr-core:audio/mixer.stereo`
- External native provider: `org.example:filters/notch`
- LV2: preserve the plugin's authoritative URI exactly (do not convert it into a `rr-core` ID).
- GNU Radio: preserve upstream GRC block key and record the provider `gr`.
- Graph instance: `local.dsp0.mic.hq`, `rig0.mix.rx.lq`, `chat.mix`.
- Port symbol: `input.left`, `input.right`, `output.left`, `output.right`, `control.gain`, `control.ptt`, `control.key`.

A plugin type is **never** the instance path. The instance path is **never** a GTK caption. An external provider URI is **never** rewritten to look like an instance path.

## Canonical instance grammar

`<scope>[.<instance>].<function>[.<direction>][.<rate>]`

- Lowercase ASCII tokens, with digits; `-` and `_` within a token. Dot separates tokens.
- The scope establishes an ownership boundary (`local`, `rig0`, `chat`, `ui`, `sdr0`, etc.).
- Keep hardware device identifiers (ALSA, Pulse, USB serial URI) as **properties**, not graph IDs.
- Use `mic` / `speaker` for audio endpoint function, `mix` for mixer, `resample` for converters.
- Directions are `rx` and `tx`, rate tags are `lq` and `hq`; `lq` is currently 16000 Hz and `hq` is 44100/48000 Hz. Actual sample rate remains numeric metadata, not inferred solely from the name.
- Generated instance ordinals are allocated by the **graph owner**, never independently by GTK display order.
- Titles can be localized or user edited without modifying the instance ID.
- Instance IDs are immutable for the life of a graph node; renaming is an explicit graph transaction that atomically updates wires, script references, pages and saved presets.

## Port identity

Stable port symbols are looked up from the plugin descriptor. Do not synthesize port names from the visible label or the ordinal position of a socket. Each port must describe direction, signal domain (PCM audio, complex IQ, number, bool, bytes, MIDI, message, etc.), channels, clock/rate constraints, and multiplicity. A connection stores endpoint `instance_id + port_id` and must be validated against the descriptor. Port symbols are stable across UI changes.

## Breaking beta namespace cutover

The canonical client audio graph uses `local.dsp0.mic.lq`,
`local.dsp0.mic.hq`, `local.dsp0.speaker.hq`,
`local.mix.rx.lq`, `local.mix.rx.hq`, `local.resample.rx.hq`,
and `local.mix.tx.lq`. Server rig slots use `mic.rx.hq`,
`resample.rx.lq`, `resample.tx.hq`, and `speaker.tx.hq`.
Default scripts and pipeline keys use the canonical forms.

This is a **breaking public-beta change**. Old saved graph names and
references are not accepted through compatibility aliases. Clear/recreate
stale presets or routing settings rather than introducing another namespace.
The core provides an atomic rename operation for applications that choose
to update a graph in place.

## Next implementation milestones

1. Add a runtime registry with provider registration, descriptor ownership, port and parameter metadata, and controlled ID allocation.
2. Register all actual client and server block implementations; refuse missing or conflicting plugin IDs.
3. Make both Add menus enumerate registered available plugins, using category and label sorting rather than separate hardcoded menus.
4. Replace the display-title overrides in GTK with canonical core-owned IDs and migrate saved graph references atomically.
5. Have Splices export canonical type and port IDs using descriptor metadata, with round-trip verification tests.
6. Add LV2 URI and GNU Radio GRC metadata adapters without mandatory Python runtime.

Categories intentionally include future block families; their presence does not mean those plugins are installed.
