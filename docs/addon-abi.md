# Add-on ABI v1 and server graph nodes

The add-on host interface lives in `<librustyrig/addon.h>`. A compiled module
exports `bool rr_addon_init_v1(const rr_addon_host_v1_t *host)`; reject an
unsupported `abi_major` or undersized `struct_size`.

The host supplies callbacks to register stable implementation descriptors
(`plugin_id`, label, category, description) and dynamic property resolvers.
Resolver registrations use `<librustyrig/block.registry.h>`, not a separate
catalog. A component must report its actual live owner, descriptors and values.
Consumers use `rr_block_property_access_begin/end` around dispatch, including
all error paths. A successful begin must always be balanced with end.

## Lifetime

`rr_addon_load(absolute_path, &error)` explicitly loads a trusted local module
using GModule. Merely loading a server graph containing an unknown
`plugin_id` never loads code. Add-on initialization stages registrations, and
duplicate implementation IDs are rejected. Callbacks and descriptors are
host-visible only after successful initialization.

Loaded modules are **pinned for the process lifetime**. `rr_addon_unload`
returns false. This is intentional while legacy consumers may still borrow
property callbacks without a scoped lease. No runtime hot-unload guarantee is
claimed. Avoid loading untrusted code into the privileged rrserver process.

## Server graph snapshots

Revisioned v6 documents may contain `[addon.INSTANCE_ID]` sections:

```ini
[addon.experiment.filter0]
plugin_id=org.example:dsp/filter
state=frequency=1200
x=120
y=80
```

The common document parser preserves the implementation ID, opaque UTF-8 state
and position even if the implementation is absent. Generic fields are available
through `rr_audio_route_document_property_provider`, with `plugin_id`
read-only and `state`, `x`, `y` writable. Ordinary revisioned graph
activation/persistence remains the authority for server mutations.

**Current execution boundary:** generic stored nodes are inert; this change
does not add arbitrary DSP execution, new signal ports, routing links, GTK
rendering or automatic module discovery. Those require a separately authorized
executor/factory contract, with rate/type validation and hardware TX gating.

Tests: `make test-addon-loader test-addon-graph test-block-properties`, or
`make check`.
