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

## Stage 2: versioned discovery and inactive staging (landed)

The shared library now includes `block.plugin.discovery.h` and
`src/block.plugin.discovery.c`. A configured, trusted native module directory
uses the filename convention:

```
rrblock-utility-dsp-0.1.0.so
rrblock-utility-dsp-0.2.0.so
rrblock-utility-dsp-1.0.0.so
```

The platform extension is obtained from `G_MODULE_SUFFIX`; extensions
may differ on macOS and Windows. Discovery accepts only strict numeric
three-component versions and regular non-symlink files. Discovery does **not**
execute module code. `rr_block_plugin_stage_best()` tries candidates in
descending version order, checks the versioned ABI, unique class/port
descriptors, expected provider ID and filename/version agreement, then returns
a pinned, **inactive** provider generation. Invalid candidates are rejected
without altering the running graph.

On Linux run `make test-utility-discovery`. It compiles a separately
loadable `build/plugins/rrblock-utility-dsp-0.1.0.so` and exercises both
discovery and staging. The Linux package now installs this candidate in
`$(LIBDIR)/rustyrig/blocks` for metadata discovery, but it is **not**
activated or connected to any running DSP block.

A production implementation should grant only administrator-managed
module directories, create a new immutable versioned file for each update,
and never overwrite a loaded library inode. Filesystem access controls and
deployment signature/trust policy remain an explicit hardening task.

## Stage 3: startup inventory and graph settings Rescan (landed)

Client GTK graph initialization calls `rr_block_plugin_catalog_rescan()`
at startup. The server independently scans during startup after logger
initialization. Both use the system library's default `rustyrig/blocks`
directory; an administrator can set the absolute `RR_BLOCK_PLUGIN_DIR`
environment variable to override it.

Local graph Settings offers **Rescan Plugins**. The Remote graph Settings
offers **Rescan Plugins (This Client)**: this is deliberately labeled
local-only and does not falsely claim to discover server-side modules.
The server performs its own startup scan; an authenticated remote inventory
rescan RPC remains to be implemented.

Scans only enumerate regular, non-symlink files matching
`rrblock-<slug>-<major>.<minor>.<patch>.<platform extension>`.
They sort by slug and descending numeric version and publish a
refcount-safe metadata snapshot. They do not `dlopen` a candidate, alter
current registrations, or touch graph instances. Count and file list
are available through `block.plugin.discovery.h`; clients can rescan
without restarting the application.

## Stage 4: replacement preparation with rollback (landed)

`block.plugin.migrate.h` provides a host-side, **off-audio-thread**
migration planner. Given a pinned old provider, a staged replacement, and
the existing block instances, it validates matching provider and stable
port types/directions/channels and supported rates. It saves bounded
per-instance state and creates fully restored replacement instances.

The old instances remain untouched until the graph owner explicitly
adopts them with `rr_block_plugin_migration_take()`. A failed prepare
discards every staged replacement; no graph state is changed. Run
`make test-utility-migration` on Linux for a small smoke test.

**Not yet provided:** a graph-owned quiescence barrier, callback drain,
atomic swap, or safe retirement of old loaded module generations. It would
be unsafe to call `take()` on a live graph without those mechanisms.
Versioned discovery is not equivalent to live DSP reload.

The new Remote graph **Rescan Plugins (Server)** button sends
`block-plugins-rescan` through the normal owner-scoped admin channel.
Server authorization requires owner/superadmin, and the response includes
module names and versions but never absolute server paths. No modules
execute during this scan, and the existing DSP graph is unchanged.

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
