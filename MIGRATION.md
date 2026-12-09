# Shared-code extraction

The initial library owns reusable IQ descriptor validation and the shared `librustyrig/` header namespace. `librrprotocol` remains the compact wire/mesh API; `librustyaxe` owns generic audio/DSP; `librustyui` owns patchbay widgets.

Client/server implementation-specific objects are not yet exported as a stable ABI. Future source migrations should move each independently testable common component into `src/` with an explicit header and tests, then remove its duplicate implementation from its old owner.
