## Native patchbay IC activation boundary (December 29, 2026)

Server compilation now publishes a single revisioned, immutable IC plan
containing **separately qualified native primitive paths** and their exact
typed pin contracts. The headless planner includes every declared port
(including unconnected ones), and the server exposes:

- `rrserver_audio_routing_ic_native_nodes()` for `rr-core` native
  primitive identity, plugin ID, and execution island.
- `rrserver_audio_routing_ic_native_wires()` for explicitly connected
  typed native-to-native cables only.
- `rrserver_audio_routing_ic_plan_snapshot(&generation)` for the
  **atomic owned copy** of nodes, ports, wires, and matching graph epoch.
  Free it with `rr_compound_plan_free()` and verify its epoch against
  `rrserver_audio_routing_generation()` immediately before activation.

One INSIDE master connector belongs to each reusable definition. Each
outside IC placement gets its own instance-qualified primitive paths.
Labels never affect execution identity. The plan port inventory also
carries public pin contracts of opaque GStreamer/GNU Radio/LV2 hosts;
their internal worker graphs remain private to the backend.

**Native staging update:** `rrserver_audio_routing_ic_stage_modules()`
now snapshots the active IC plan and its graph generation, uses the existing
rrpb registry to pin immutable module leases, validates declared mono-PCM
ports and explicit sample rates against each provider class, and creates a
**separate, inactive DSP instance per qualified IC path** where compatible.
Missing and incompatible modules retain stable path/status rows; they are
not silently removed. A stage owns its instances/leases and releases them
together with `rrserver_audio_routing_ic_stage_free()`. Before publication
the host checks `rrserver_audio_routing_ic_stage_current()` and discards
stale stages. An unspecified/AUTO clock (rate 0), CV/MESSAGE/IQ ports, and
multiport classes are not silently adapted to the v1 mono-PCM processor ABI.

**State-preserving handoff preparation:** Native IC stages now **own the
exact immutable plan** (nodes, qualified ports, wires, and epoch) used
to create their pinned module instances; graph activation must not fetch
a second, possibly newer topology. A stage may be checked with
`rrserver_audio_routing_ic_stage_complete()` and inspected through
`rrserver_audio_routing_ic_stage_plan()` while it remains alive.
`rrserver_audio_routing_ic_stage_transfer_state(previous,replacement,barrier)`
requires the host's callback-draining and PTT-aware `rrpb_graph_barrier`.
It maps surviving blocks by **full qualified instance path**, rejects
module-type or clock changes without an explicit migration adapter,
and uses bounded provider `save_state/load_state` under one suspension.
If any surviving block cannot transfer state, replacement is rejected;
the old stage remains untouched and the replacement is discarded. Resume
is paired with every successful suspend. An epoch change also rejects
the new stage. The v1 processor staging path accepts exactly one
mono-PCM input and one output; other executor shapes must use their
own ABI rather than a cast.

**Explicit AUTO clock and scheduling checks (Dec 29):**
`rr_compound_plan_pcm_clock(plan, instance_path, &rate)` resolves a
single-clock PCM processor from its own declared fixed-rate sockets and
incident, explicitly typed wires. A fixed 44.1 kHz neighbor therefore
resolves an AUTO socket to 44.1 kHz; disconnected AUTO remains unknown;
contradictory 44.1/48 kHz obligations are rejected. It does not silently
assume 48 kHz, traverse an implicit resampler, or guess a clock from an
unconnected nearby node. Server IC staging distinguishes
`RR_SERVER_IC_MODULE_WAITING_CLOCK` from missing and incompatible modules,
creating no DSP instance while the clock is unresolved.

A native stage now builds a deterministic **upstream-first** schedule of
its PCM primitives, rejecting instantaneous internal cycles, unexpected
signals, and unresolved/non-native wire endpoints. The schedule is
control-plane metadata accessed through
`rrserver_audio_routing_ic_stage_schedule_count/at()`; no PCM worker
is launched by this validation. Handoff requires valid schedules on
both sides and validates the saved provider state envelope before
attempting to restore DSP history.

**What remains:** These instances are **not scheduled, connected, or
published into the live PCM graph** yet. The next host step must reconcile
the staged leases with existing graph instances, negotiate AUTO clocks,
validate every cross-boundary pin, and commit the whole graph through
the existing quiescence/PTT interlock with rollback.
Only after that may an IC report live signal-processing health. Physical
PCM ingress/egress and the corresponding Local Routing adapter are not
complete. No second executor or hidden resampler should be introduced.

## Explicit IC cable boundary (December 2026 beta)

The shared v7 routing document now has bounded, revisioned `ic-link.N`
records with `source`, `output`, `target`, and `input` identifiers.
The connection refers to stable public IC interface IDs, **never** internal
GStreamer pad labels, screen coordinates, or a definition's shared identity.
Each placed instance retains its own runtime path. The model checks public
port direction, type, sample-rate compatibility and nonmixing destination
constraints, rejects missing ICs, and removes crossing links when an IC
placement is deleted. Native endpoints must still be resolved against the
owning host's live registered socket inventory; saved metadata alone
does not enable PCM.

The server preflight lowers IC-to-IC boundary links into the shared
compound planner and rejects zero-delay IC feedback cycles. For the initial
GStreamer-only 1-in/1-out mono S16LE worker, the supervisor can forward
processor output to another worker **only** when an explicit link is in the
active graph, both children report PLAYING and their actual rates match.
Publication clears the previous ready-route table before re-reconciliation.
This is an IC-to-IC runtime segment, not an assertion of working physical
input/output: local GUI cables, native graph endpoint adapters, speaker/rig
output connections, and end-to-end audio tests are still outstanding.
The server does not route IC output to a physical device/PTT by default.

**Provider-neutral contract for follow-up GNU Radio and LV2 integration:**

- Keep the same public instance/pin identities, graph link representation,
  rate/type validation, authorization and revision lifecycle.
- Supply backend-specific worker creation, readiness, sample-buffer
  transport, properties and teardown behind a common host adapter.
- Never infer hidden resamplers, IQ-to-PCM conversion, audio fan-out,
  sink/PTT privilege or source routing from a worker's internal schematic.
- Leave missing provider instances and connections visible/editable but
  inactive. A running subprocess alone is not proof that any external pin
  is carrying samples.
- Preserve legacy config-file-driven fwdsp pipeline execution permanently.

# Hierarchical compound graphs (core foundation)

Status (December 17, 2026): **model, versioned catalog codec, common GTK
compound workbench, local database save and revisioned server-document staging
are committed on `main`**. In Routing and SrvRouting, open
**Add → Routing → Complex Block Library / Schematics…**. Both surfaces use the same
`rrclient/gtk/gtk.compound-editor.h` workbench and
`librustyui/gtk.patchbay.editor.h` navigation/selection controller.
It renders virtual input and output glue blocks using the common GTK painter.
The workbench supports nested navigation, exposed ports/properties, reusable
definitions, independent copies, and collapsing blocks **inside the compound
editor**.

**Important boundary:** This is not yet a complete live parent-graph
integration. Compound instances are not yet regular executable/patchable
blocks in the main Routing/SrvRouting canvases. Collapsing a selection of
ordinary live routing blocks and converting it into a runtime compound requires
authority-specific graph adapters and activation. An optional standalone `rrgnuradio`
worker has been added to the GPLv3 worker repository, but is not yet
supervised or activated by the native graph host. Do not display a compound as executable until the
host has activated a validated plan with its usual sink/PTT authorization,
clocks, provider capabilities and backend health checks.

## Typed graph pages (December 18, 2026)

Local and Remote **Add Page** now select Routing, GStreamer, GNU Radio,
or LV2. The Local page domain is saved under its page ID in the client
database; Remote stores it in the revisioned `[page.N]` section as an
optional `type` value (0=Routing, 1=GStreamer, 2=GNU Radio, 3=LV2).
Legacy documents without `type` are Routing. Page 1 is always Routing.

The ordinary Add menu is disabled for specialized page domains: only
operations in the compound workbench are offered. Trunk creation and
routing-block moves into specialized Remote pages are rejected by the
shared route model. Published compound definitions likewise enforce
provider domains (Graph, gst, gr, lv2). Specialized page metadata does
not launch a worker or authorize any audio/PTT endpoint.

**Target integration:** The typed Local/Remote page is still the ordinary
patchbay canvas, with ordinary selection, wires, and extended A/B trunks.
Its type controls the background and *source-enumerated* Add palette:
Routing blocks on normal pages, GStreamer elements from the installed
GStreamer registry, GNU Radio primitives from the configured GNU Radio
provider, and LV2 plugins from the LV2 discovery provider. Reuse the
existing fwdsp/GStreamer/LV2 graph and worker plumbing; do not introduce
a separate editor or a second wire model. Each normal-page IC insertion
references one published definition and creates a **distinct instance
identity and backend process**, even when several instances share one
definition. Its internal page is the schematic for that instance, while
its external block uses typed, explicitly wired trunk-like pins.

**Still outstanding:** This typed Local/Remote page is not yet bound to
its native provider enumeration and actual runtime graph. Its specialized
Add menu currently opens the library rather than populating the page.
The main canvas also cannot yet create live reusable IC instances.
The core compiler already emits distinct instance-qualified subprocess
host paths for reused specialized definitions, but runtime supervisor
activation, explicit boundary pin/wire mapping, and per-instance
lifetime management still need implementation. Never represent a catalog
definition as an executable IC before the host has activated its plan.

## IC placement and server preflight (December 18, 2026)

A first end-to-end **Remote editor IC placement** is available for testing
without running a DSP process: **Add → Special → Complex Block (IC)** lists
the Remote server's published compound catalog. Selecting a definition creates
a separate, stable `ic.N` instance, with `rr-core:compound` as the inert
addon provider and a `definition-id=...` reference. Each instance has
its own position and page placement. The Remote canvas paints an IC symbol
and the definition's public typed pins; their links are disabled until an
authorized worker host exposes real endpoints. The editor records history,
stages the change and sends it through the ordinary revisioned Apply path.

The shared route model now refuses missing definition references on snapshot
parse, format and catalog replacement. The rrserver headless validation
compiles an instance-qualified compound plan before accepting the graph;
this **does not start any worker** or authorize audio, serial, PTT or TX.
Tests check that repeated insertions retain separate stable IDs and that
the server preflight accepts their shared definition while rejecting
dangling references.

### Initial live GStreamer IC worker (December 18, 2026)

The server now reconciles active GStreamer IC host manifests to **real
instance-owned fwdsp processor children**. Eligible definitions must expose
exactly one input and one output of typed audio signal 3, at 16 kHz,
44.1 kHz, or 48 kHz (or unconstrained, which defaults to 16 kHz).
The private GStreamer schematic must be one linear, connected, native
`gst:` chain; its public input binding must target the first element and
its public output binding must originate from the last element.
The existing pipeline recipe compiler validates the native chain before
the fwdsp manager launches it with private appsrc/appsink boundaries.

Each IC gets a separate `proc.ic.N` subprocess, or a deterministic
`proc.ic_<digest>` name for nested instance paths that cannot be used as
literal worker IDs. Reconciliation runs outside PCM callback locks after
each graph publication and periodically checks the worker PID inventory
for unexpected exits. Revision changes replace modified children; deleting
an IC stops only its child. Shutdown stops all server-owned IC children.

**Current safety boundary:** Worker output is intentionally discarded
until normal patchbay wiring can bind the exposed typed ports. The worker
may be running, but the external IC pins are **not connected** and do not
carry audio or control signals; no implicit radio, speaker, PTT or TX
authorization exists. GNU Radio and LV2 worker launch are not enabled by
this initial GStreamer-only path. Remote editor does not yet subscribe
to per-worker health; inspect the server's `ic.worker` and `fwdsp` logs.

For a first process-lifetime smoke test, publish a GStreamer compound
with a single `volume` or `identity` element, expose its `sink` and
`src` ports as typed audio pins, insert two ICs under **Remote →
Special → Complex Block (IC)** and Apply. You should see distinct
`proc.ic.N` children; removing one IC should stop only that instance.
This tests instance lifecycle, **not** audible signal routing.

### Server instance-host lifecycle groundwork

The active rrserver routing revision now owns one immutable, validated
compound execution plan, published atomically with the rate-checked PCM
graph under the existing route lock. Its `rrserver_audio_routing_ic_hosts()`
snapshot returns copied instance paths, provider IDs, definition IDs,
definition revisions and page domains. Inserting two instances of the
same GStreamer definition yields two different `gst-host` entries;
removing the ICs in a later revision retires those entries. Failed graph
publication preserves the previous plan. This is a **prepared host
manifest**, not a worker process table or an activation claim.

The following worker work must consume that manifest on the server's
manager thread: compare instance path and definition revision, start an
isolated fwdsp or GNU Radio worker for each changed host, await readiness,
bind only explicitly wired public typed ports, atomically switch valid
PCM connections, and stop superseded instances after drain. A failed
worker must not inherit a different IC's state or any implicit TX/PTT
permission.

**Not finished:** Local editor IC insertion, typed wiring from the IC's public
interface to existing PCM/control pins, per-instance worker supervision and
activation, provider registry enumeration on specialized pages, and worker
health/state reporting. The visible Remote IC is a saved graph object, not
an operational signal-processing pipeline. Do not claim that an accepted
routing revision means a DSP subprocess has started.

**Native pad discovery (December 20, 2026):** The shared
`rr_audio_gst_pad_foreach()` dynamically loads the installed GStreamer
registry on the execution host and publishes `ALWAYS` PCM pads plus
`REQUEST` templates such as `tee.src_%u`. Explicit ports `src_0`
and `src_1` become independent, wireable output terminals; they do
not create automatic fan-out. The native GRC YAML scanner discovers
statically declared complex/IQ and real stream pins, skipping unresolved
parameter-driven types. LV2 factories use the same GStreamer pad scanner.
Local and Remote typed pages serialize these pins into the same compound
definition schema. The Remote admin factory catalog carries server-owned
pad templates, rather than substituting GTK's local registry.

The shared typed-page renderer shows **Complex Inputs** and
**Complex Outputs** virtual connectors, independently stacked left/right
pins, and explicit binding wires. Ordinary IC faces carry **See pg N**
references for printed/exported schematics. Public typed ports are
declarative until a matching host worker is validated and connected
through the authorized runtime graph. Static fwdsp configuration-file
pipelines remain a permanent supported interface.

## Model

The provider-neutral API is `<librustyrig/compound.graph.h>`.
A definition owns a child graph and a stable ID, e.g.
`user.radio.ssb_receiver`. Its published revision increases whenever
the definition changes. Many instances reference that same definition;
their native execution identities are distinct, e.g.
`rx0/ssb/demod` and `rx1/ssb/demod`. A **Make Independent Copy**
is a cloned child graph published under a new ID, not a copied UI group.

The editor can obtain a borrowed read-only child schematic using
`rr_compound_catalog_graph()`. The `node_at`, `wire_at`, and
`interface_at` APIs expose its visual inventory. Each child schematic should
render two **virtual glue blocks**: **Complex Inputs** and **Compound
Outputs**. Their pins are derived from published interface bindings;
they are not runtime/DSP nodes. A binding is typed and has an immutable
external pin ID. An input binding may fan out to several child inputs;
an output binding has one producer. Pin labels and drawing order never
constitute identities.

The definition may expose live provider properties with
`rr_compound_graph_expose_property()`: the aliases contain a
node/property path only. `rr_compound_resolve_property()` walks nested
instances to the native provider, which remains responsible for type
descriptors, permission checks, reads, updates and persistence of values.
Do not create a second property schema or copy property values into the
compound catalog.

## Collapse selection

`rr_compound_graph_collapse_selection()` copies the selected nodes and
internal wires into a new child graph and automatically creates one input
interface for each incoming crossing wire and a shared output interface
for each unique outgoing child pin. Unselected nodes and wires retain
their identities. The resulting parent contains one instance with an
average selected-node position. The candidate parent and definition are
validated **before** publication; failures leave both originals untouched.

When collapsing the internal page of an existing definition, targets
already used by its published input/output or property interface are
currently protected. The editor should explain that these bindings
must first be moved or explicitly remapped; silently orphaning a public
interface is not allowed.

## Execution plans

`rr_compound_plan_build()` recursively resolves virtual interface
bindings and emits only native nodes and typed wires. Compounds do not
force an execution boundary. An island ID identifies each maximal connected
component of same-provider native nodes (for example `gr`, `lv2`,
`rr-core`). Thus directly connected GNU Radio primitives across nested
compounds can be assigned to one `rrgnuradio` worker; no subprocess
is created per UI block.

Rate/type mismatches, dangling ports, duplicate nonmix input producers,
missing definitions and recursive definitions fail compilation. A rate of
zero is unspecified, never an implicit resampler. No catalog operation
authorizes PTT, physical audio, serial, network, or TX endpoints. The
host MUST still check permissions, source/sink capabilities, clocks,
resource limits, cycles/feedback policies and live worker health before
activating the plan. Publish/change is a control-plane operation, not
permission to run it.

## Integration work remaining

1. Bind the model's read-only graph views and edit operations to the common
   `librustyui` patchbay adapter for Routing and SrvRouting, using the
   two virtual glue blocks and breadcrumbs for nested schematic pages.
2. Persist definitions, versions, instance references and positions in the
   client's layout database and the server's **revisioned** routing document.
   Apply edits only on the existing authorized activation path. Reject
   references to missing definitions rather than silently flattening them.
3. Register `rr-core:compound` in the real Add menu, implement
   Collapse Selection, Enter Compound, Edit Definition, Make Independent
   Copy, and Promote Property using the core operations. Undo/redo must
   span definition + parent graph changes as a transaction.
4. Convert an approved flattened plan into live host endpoint contracts
   without bypassing the existing signal validation and TX/PTT restrictions.
5. Integrate the separate GPLv3 `rrgnuradio` worker with a supervised
   host process and validated typed-stream bridge. Its first implementation
   handles receive-only, linear CF32 IQ → F32 REAL GNU Radio primitives;
   arbitrary islands and property bindings remain unsupported. The UI
   must not control worker boundaries.
6. Add revisioned snapshot roundtrip, nested undo/redo, script access,
   and live GTK/headless server integration tests.

## Tests

`make test-compound-graph` builds the portable C model with
`-std=c11 -Wall -Wextra -Werror -pedantic`. Tests cover nested instances,
typed boundaries, same-provider islands, IQ rate mismatch, shared
definitions, independent copies, property resolution, input fanout,
recursive-definition rejection, and transactional selection collapse.

These tests are added to `make check`. They must be run on a configured
build host; compilation and a live UI test have not been verified in this
repository-editing environment.

## GTK workbench, persistence and safety

The shared workbench uses `rrui_gtk_patch_editor_new()`,
`rr_gtk_graph_draw()` and `rr_gtk_graph_hit()` from RustyUI. A compound
node receives an IC-style glyph with the ordinary typed named pins.
The two glue faceplates exist in the schematic view only; they never
allocate DSP nodes or grant authority. Double-click a nested compound to
enter it; choose **Return to Parent** to navigate outward. Both local and
server menus use the same implementation and typed property alias contract.

The catalog serializer in `compound.graph.c` writes a bounded, versioned
GLib keyfile. The client stores the text in
`audio.graph.compounds.v1` in the local settings database. SrvRouting stores
it in the `audio-routing` section as the escaped `compound-catalog` field
of the existing revisioned server routing document (v6); it must still be
committed via the existing authorized **APPLY** workflow. No base64 and no
separate graph revision are introduced.

Workbench saves reject edits from another window which changed the same
catalog after opening. SrvRouting also pins the editor to its selected server,
document identity and graph revision to avoid cross-server writes. Read-only
server viewers can inspect compound definitions, but not edit them.
Closing a workbench without Save discards its current unsaved definition
draft; server Save only stages the definition catalog until APPLY.

### Known outstanding integration

The core execution planner's provider islands are **not** yet connected
to actual fwdsp/modem/GNU Radio worker lifetime. Ordinary Routing block
selection, parent live canvas pins/cables, live-graph collapsing, and
per-instance provider values still need host-level integration and tests.
Do not treat catalog publication as permission to transmit or activate any
stream or worker. Unit tests are committed but native compilation has
not been verified in the repository editing environment.


## Shared default codec IC recipes

The shared audio routing model exposes an inert inventory of eight built-in
GStreamer launch recipes named exactly like fwdsp's configuration entries:
`pc16.rx`, `pc16.tx`, `opus.rx`, `opus.tx`, `oggv.rx`, `oggv.tx`,
`flac.rx`, `flac.tx`.
Each template points directly to the same `fwdsp/default-pipelines.h`
definition used by headless execution. The GTK IC library can seed separate
reusable GStreamer definitions from these names, preserving the complete
launch string as an archival reference through catalog serialization.

**These are templates, not graph edges or running workers.** Missing
plugins and unresolved dynamic pads must remain visible as inert/partial
drafts. An IC instance needs its own identity and explicit external wires,
validated at its owning host's runtime boundary. User configuration-file
pipeline overrides remain supported and retain precedence over defaults.
