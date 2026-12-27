# First reloadable routing block providers

Scope: **Beep Buster (F), Speech Detector (V), Squelch (S), CNG (C)**.
These are currently inline processors in `rustyrig-client/rrclient/audio.blocks.c`.
The four new provider type IDs are:

| Existing kind | Stable provider type ID |
| --- | --- |
| F | `rr-core:dsp/beep-buster` |
| V | `rr-core:dsp/speech-detector` |
| S | `rr-core:audio/squelch` |
| C | `rr-core:audio/cng` |

## Stage 1 (landed)

`include/librustyrig/block.plugin.h` defines the versioned native C ABI,
with stable type/port symbols, off-thread save/restore and bounded, allocation-free PCM processing.
`plugins/utility-dsp.c` is an independently loadable candidate provider
using the existing library DSP primitives. Run `make test-utility-plugin`
on Linux to build it as a DSO and exercise all four processors plus
state round trips. **This stage does not hot-reload running graph nodes.**
It also intentionally does not install the DSO into the user's live graph.

## Required host integration before enabling Reload

1. Add a provider manager in librustyrig with an explicit trusted module path,
   ABI/port validation and generation-scoped registrations. No arbitrary
   paths from graph files or untrusted remote catalogs.
2. Map each existing F/V/S/C utility instance onto a provider-owned state
   object *without changing its immutable graph ID or external wires*.
   Match the existing property semantics, status pins, COS outputs,
   Beep Buster telemetry, bypass and rate behavior exactly.
3. Prepare a replacement DSO at a unique versioned path before touching the
   active instance. Load it independently (no dlclose/reopen of the same inode).
4. Stage new instances and migrate state on the owning control thread.
   Validate all stable port IDs/types, properties and sample rates. Reject
   incomplete migrations rather than silently losing user settings.
5. Quiesce the affected graph at a PCM frame boundary; drain all in-flight
   callbacks, event handlers, property leases and script invocations. Suspend
   only the affected paths and keep their graph nodes/wiring intact.
6. Atomically publish the replacement instances and re-enable processing.
   On failure resume the old generation. Unmap old modules only when zero
   callbacks/instances remain; preserve the old generation on any uncertainty.
7. Add authenticated Remote Reload permission checks, provider status,
   errors and an in-app Reload Plug-in action. Rebuild provider inventory
   without rebuilding the entire graph or restarting client/server.
8. Test live audio continuity, rapid repeated reload, concurrent RX callbacks,
   stale-pointer/UAF protection, failed and incompatible reload rollback,
   property migration, disconnected inputs, and restoration after reconnect.

**Safety:** Squelch must fail closed when its wired COS source becomes
unavailable. Beep Buster must preserve zero-reduction true bypass. CNG must
never key PTT, and replacing any module must not implicitly rewire audio.
GStreamer execution remains exclusively in fwdsp.
