# Hierarchical compound graphs (core foundation)

Status: **model and planner implementation on `main`**. The GTK Routing and
SrvRouting editors, revisioned client/server persistence, live graph activation
and the proposed `rrgnuradio` worker have **not** yet been wired to this API.
Do not display a compound as executable until the host has activated a validated
plan with its normal permissions and backend checks.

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
render two **virtual glue blocks**: **Compound Inputs** and **Compound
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
5. Add an optional `rrgnuradio` worker backend that accepts the maximal
   connected GNU Radio islands with a native typed-stream bridge. The UI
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
