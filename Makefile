.DEFAULT_GOAL := all
DARWIN_HOST := $(filter Darwin,$(shell uname -s))
PREFIX ?= $(if $(filter UCRT64,$(MSYSTEM)),/ucrt64,/usr)
CC ?= cc
PKG_CONFIG ?= pkg-config
DEB_HOST_MULTIARCH ?= $(shell dpkg-architecture -qDEB_HOST_MULTIARCH 2>/dev/null)
LIBDIR ?= $(if $(or $(filter UCRT64,$(MSYSTEM)),$(DARWIN_HOST)),$(PREFIX)/lib,$(PREFIX)/lib/$(DEB_HOST_MULTIARCH))
CFLAGS ?= -O2 -g -Wall -Wextra -std=gnu11
CPPFLAGS ?=
LDFLAGS ?=
ifeq ($(MSYSTEM),UCRT64)
LIB := librustyrig.dll
LIB_IMPORT := librustyrig.dll.a
else ifeq ($(DARWIN_HOST),Darwin)
LIB := librustyrig.1.dylib
else
LIB := librustyrig.so.1
endif

# Explicit opt-in/opt-out: Debian follows rrpk's build profile and
# standalone builds may use WITH_LV2DSP=no. No ambient SDK auto-detection.
WITH_LV2DSP ?= $(if $(filter pkg.rustyrig.no-lv2,$(DEB_BUILD_PROFILES)),no,yes)
ifeq ($(MSYSTEM),UCRT64)
LV2DSP_TARGET :=
else ifeq ($(WITH_LV2DSP),yes)
LV2DSP_TARGET := rrlv2dsp
else ifeq ($(WITH_LV2DSP),no)
LV2DSP_TARGET :=
else
$(error WITH_LV2DSP must be yes or no)
endif

.PHONY: all clean check test install world deb
ifeq ($(MSYSTEM),UCRT64)
# Native client runtime includes a real audio codec/DSP helper process.
all: $(LIB) libfwdspmgr.dll fwdsp.exe
else ifeq ($(DARWIN_HOST),Darwin)
# Shared graph and native fwdsp subprocess both serve client and server.
all: $(LIB) libfwdspmgr.0.dylib fwdsp-worker $(LV2DSP_TARGET)
else
all: $(LIB) libfwdspmgr.so fwdsp-worker build/plugins/rrblock-utility-dsp-0.2.0.so $(LV2DSP_TARGET)
endif

build/iq.o: src/iq.c include/librustyrig/iq.h
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude -fPIC -c -o $@ $<

build/modem.link.o: src/modem.link.c include/librustyrig/modem-link.h include/librustyrig/kiss.h
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude -fPIC -c -o $@ $<

build/kiss.o: src/kiss.c include/librustyrig/kiss.h
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude -fPIC -c -o $@ $<

build/directory.sources.o: src/directory.sources.c include/librustyrig/directory.sources.h
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude $(shell $(PKG_CONFIG) --cflags glib-2.0) -fPIC -c -o $@ $<

build/directory.schema.o: src/directory.schema.c include/librustyrig/directory.schema.h
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude $(shell $(PKG_CONFIG) --cflags glib-2.0 librustyaxe) -fPIC -c -o $@ $<

build/directory.normalize.spyserver.o: src/directory.normalize.spyserver.c include/librustyrig/directory.normalize.h
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude $(shell $(PKG_CONFIG) --cflags glib-2.0 librustyaxe) -fPIC -c -o $@ $<

build/ionosonde.o: src/ionosonde.c include/librustyrig/ionosonde.h
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude $(shell $(PKG_CONFIG) --cflags glib-2.0 librustyaxe) -fPIC -c -o $@ $<

build/directory.normalize.public.o: src/directory.normalize.public.c include/librustyrig/directory.normalize.h
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude $(shell $(PKG_CONFIG) --cflags glib-2.0 librustyaxe) -fPIC -c -o $@ $<

GRAPH_PKGS := glib-2.0 gio-2.0 gthread-2.0 gmodule-2.0 librustyaxe librustyscript librustyrig-patchbay
GRAPH_OBJS := build/graph/block.plugin.migrate.o build/graph/block.plugin.discovery.o build/graph/message.audio.o build/graph/message.route.o build/graph/rpc.service.o build/graph/message.trunk.o build/graph/rpc.message.o build/graph/message.graph.o build/graph/tci.o build/graph/tci.session.o build/graph/tci.graph.o build/graph/tci.iq.o build/graph/tci.spectrum.o build/graph/gr.worker.o build/graph/compound.graph.o build/graph/addon.o build/graph/block.properties.o build/graph/audio.rate.transition.o build/graph/audio.rate.compile.o build/graph/audio.rate.plan.o build/graph/audio.graph.o build/graph/audio.route.model.o build/graph/audio.pulse-profiles.o build/graph/control.graph.codec.o build/graph/midi.o build/graph/midi.graph.o build/graph/audio.engine.o build/graph/audio.processors.o build/graph/script.host.o build/graph/script.audio.o build/graph/script.sequence.o
GRAPH_CFLAGS = $(shell $(PKG_CONFIG) --cflags $(GRAPH_PKGS)) -DRR_PB_ENGINE_MODULE_DIR='"$(shell $(PKG_CONFIG) --variable=moduledir librustyrig-patchbay)"' -DRR_BLOCK_PLUGIN_DEFAULT_DIR='"$(LIBDIR)/rustyrig/blocks"'
GRAPH_LIBS = $(shell $(PKG_CONFIG) --libs $(GRAPH_PKGS))

build/graph/%.o: src/%.c Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu2x -Iinclude $(GRAPH_CFLAGS) -DRR_LIBEXECDIR='"$(PREFIX)/libexec/rustyrig"' -fPIC -MMD -MP -c -o $@ $<

-include $(GRAPH_OBJS:.o=.d)

$(LIB): build/iq.o build/kiss.o build/modem.link.o build/directory.sources.o build/directory.schema.o build/directory.normalize.spyserver.o build/directory.normalize.public.o build/ionosonde.o $(GRAPH_OBJS)
ifeq ($(MSYSTEM),UCRT64)
	$(CC) -shared -Wl,--out-implib,$(LIB_IMPORT) $(LDFLAGS) -o $@ $^ $(GRAPH_LIBS) -lm
else ifeq ($(DARWIN_HOST),Darwin)
	$(CC) -dynamiclib -Wl,-install_name,@rpath/$(LIB) $(LDFLAGS) -o $@ $^ $(GRAPH_LIBS) -lm
	ln -sfn $(LIB) librustyrig.dylib
else
	$(CC) -shared -Wl,-soname,$(LIB) -Wl,-z,defs $(LDFLAGS) -o $@ $^ $(GRAPH_LIBS) -lm
endif

ifeq ($(DARWIN_HOST),)
ifneq ($(MSYSTEM),UCRT64)
librustyrig.so: $(LIB)
	ln -sfn $(LIB) $@
endif
endif

# Candidate reloadable inline DSP provider. Do not install or use it for
# active graph execution until the host's quiescent swap transaction lands.
# Linux test target: compile the plugin as a separately loadable DSO and
# validate its four types and state round trip independently of the UI.
ifeq ($(MSYSTEM)$(DARWIN_HOST),)
.PHONY: test-utility-plugin
test-utility-plugin: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -fPIC -shared -Iinclude $(GRAPH_CFLAGS) \
		-o build/utility-dsp.so plugins/utility-dsp.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) $(GRAPH_LIBS) -lm
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude $(GRAPH_CFLAGS) \
		-o build/test-utility-plugin tests/utility_plugin.c $(GRAPH_LIBS) -lm
	./build/test-utility-plugin $(CURDIR)/build/utility-dsp.so
endif

# Isolated headless ionosonde data test; not part of automatic builds.
.PHONY: test-ionosonde
test-ionosonde:
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude $(shell $(PKG_CONFIG) --cflags glib-2.0 librustyaxe) \
		src/ionosonde.c tests/ionosonde.c -o build/test-ionosonde \
		$(shell $(PKG_CONFIG) --libs glib-2.0 librustyaxe) -lm
	./build/test-ionosonde

# The first native provider is shipped as an inactive candidate. Existing
# inline utility DSP remains authoritative until safe live swap is implemented.
ifeq ($(MSYSTEM)$(DARWIN_HOST),)
build/plugins/rrblock-utility-dsp-0.2.0.so: plugins/utility-dsp.c include/librustyrig/block.plugin.h $(LIB)
	@mkdir -p build/plugins
	$(CC) $(CPPFLAGS) $(CFLAGS) -fPIC -shared -Iinclude $(GRAPH_CFLAGS) \
		-o $@ $< -L. -l:$(LIB) $(GRAPH_LIBS) -lm
endif

# Versioned candidate name. Runtime discovery scans a trusted directory
# and sorts semantic versions, so graph files never pin a DSO filename.
.PHONY: test-utility-discovery
ifeq ($(MSYSTEM)$(DARWIN_HOST),)
test-utility-discovery: $(LIB) build/plugins/rrblock-utility-dsp-0.2.0.so
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude $(GRAPH_CFLAGS) \
		-o build/test-utility-discovery tests/utility_discovery.c \
		-L. -Wl,-rpath,$(CURDIR) -l:$(LIB) $(GRAPH_LIBS) -lm
	./build/test-utility-discovery $(CURDIR)/build/plugins
endif

.PHONY: test-utility-migration
ifeq ($(MSYSTEM)$(DARWIN_HOST),)
test-utility-migration: $(LIB) build/plugins/rrblock-utility-dsp-0.2.0.so
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -fPIC -shared -Iinclude $(GRAPH_CFLAGS) \
		-o build/test-utility-migration-probe.so tests/utility_migration_probe.c \
		-L. -Wl,-rpath,$(CURDIR) -l:$(LIB) $(GRAPH_LIBS) -lm
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude $(GRAPH_CFLAGS) \
		-o build/test-utility-migration tests/utility_migration.c \
		-L. -Wl,-rpath,$(CURDIR) -l:$(LIB) $(GRAPH_LIBS) -lm
	./build/test-utility-migration $(CURDIR)/build/plugins/rrblock-utility-dsp-0.2.0.so \
		$(CURDIR)/build/test-utility-migration-probe.so

# Linux packages must test all candidate provider stages before shipping.
check test: test-utility-plugin test-utility-discovery test-utility-migration test-graph-pin-contract
endif

.PHONY: test-addon-loader
test-addon-loader: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu2x -fPIC -shared -Iinclude $(GRAPH_CFLAGS) -o build/addon-sample.so tests/addon_sample.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu2x -Iinclude $(GRAPH_CFLAGS) -o build/test-addon-loader tests/addon_loader.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) $(GRAPH_LIBS)
	./build/test-addon-loader $(CURDIR)/build/addon-sample.so

.PHONY: test-addon-graph
test-addon-graph: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu2x -Iinclude $(GRAPH_CFLAGS) -o build/test-addon-graph tests/addon_graph.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) $(GRAPH_LIBS) -lm
	./build/test-addon-graph

# Regression for preserved dormant PCM paths and HQ target discovery.
.PHONY: test-script-uptime
test-script-uptime: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude $(GRAPH_CFLAGS) -o build/test-script-uptime \
		tests/script_uptime.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) $(GRAPH_LIBS) -lm
	./build/test-script-uptime

.PHONY: test-iq-graph
test-iq-graph: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude $(GRAPH_CFLAGS) \
		tests/iq_graph.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
		$(GRAPH_LIBS) -o build/test-iq-graph
	./build/test-iq-graph

.PHONY: test-graph-downstream
test-graph-downstream: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude $(GRAPH_CFLAGS) \
		tests/audio_graph_downstream.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
		$(GRAPH_LIBS) -o build/test-graph-downstream
	./build/test-graph-downstream

.PHONY: test-graph-pin-contract
test-graph-pin-contract: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu2x -Iinclude $(GRAPH_CFLAGS) \
		tests/audio_graph_pin_contract.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
		$(GRAPH_LIBS) -o build/test-graph-pin-contract
	./build/test-graph-pin-contract

.PHONY: test-graph-rename
test-graph-rename: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Iinclude $(GRAPH_CFLAGS) \
		tests/audio_graph_rename.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
		$(GRAPH_LIBS) -o build/test-graph-rename
	./build/test-graph-rename

.PHONY: test-tci
test-tci:
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -D_GNU_SOURCE -std=gnu11 -Wall -Wextra -Werror -Iinclude src/tci.c tests/tci.c -lm -o build/test-tci
	./build/test-tci
	$(CC) $(CPPFLAGS) $(CFLAGS) -D_GNU_SOURCE -std=gnu11 -Wall -Wextra -Werror -Iinclude src/tci.c src/tci.session.c tests/tci.session.c -lm -o build/test-tci-session
	./build/test-tci-session
	$(CC) $(CPPFLAGS) $(CFLAGS) -D_GNU_SOURCE -std=gnu11 -Wall -Wextra -Werror -Iinclude tests/tci.role.c -o build/test-tci-role
	./build/test-tci-role

.PHONY: test-tci-graph
test-tci-graph: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu2x -Iinclude $(GRAPH_CFLAGS) \
		tests/tci.graph.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
		$(GRAPH_LIBS) -lm -o build/test-tci-graph
	./build/test-tci-graph

.PHONY: test-tci-spectrum
test-tci-spectrum: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror -Iinclude \
		tests/tci.spectrum.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
		$(shell $(PKG_CONFIG) --libs librrprotocol) -lm -o build/test-tci-spectrum
	./build/test-tci-spectrum

.PHONY: test-tci-iq
test-tci-iq: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror -Iinclude \
		tests/tci.iq.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
		-lm -o build/test-tci-iq
	./build/test-tci-iq

# Catch stale/partial build manifests before users hit undefined MESSAGE
# routing symbols while linking the complete shared graph.
.PHONY: check-message-linkage
check-message-linkage: $(LIB)
ifeq ($(MSYSTEM)$(DARWIN_HOST),)
	@nm -D --defined-only "$(LIB)" | grep -Fq ' rr_audio_route_message_trunk_config' || { echo "Missing exported MESSAGE symbol: rr_audio_route_message_trunk_config" >&2; exit 1; }
	@nm -D --defined-only "$(LIB)" | grep -Fq ' rr_audio_route_message_trunk_pin' || { echo "Missing exported MESSAGE symbol: rr_audio_route_message_trunk_pin" >&2; exit 1; }
	@nm -D --defined-only "$(LIB)" | grep -Fq ' rr_audio_route_document_message_graph' || { echo "Missing exported MESSAGE symbol: rr_audio_route_document_message_graph" >&2; exit 1; }
endif

.PHONY: test-message-audio
test-message-audio: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror -Iinclude $(GRAPH_CFLAGS) \
		tests/message.audio.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
		$(GRAPH_LIBS) -lm -o build/test-message-audio
	./build/test-message-audio

.PHONY: test-message-pair
test-message-pair: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror -Iinclude $(GRAPH_CFLAGS) \
		tests/message.pair.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
		$(GRAPH_LIBS) -lm -o build/test-message-pair
	./build/test-message-pair

.PHONY: test-message-route
test-message-route: check-message-linkage
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu2x -Wall -Wextra -Werror -Iinclude $(GRAPH_CFLAGS) \
		tests/message.route.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
		$(GRAPH_LIBS) -lm -o build/test-message-route
	./build/test-message-route

.PHONY: test-message-integration
test-message-integration: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror -Iinclude $(GRAPH_CFLAGS) \
		tests/message.integration.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
		$(GRAPH_LIBS) -lm -o build/test-message-integration
	./build/test-message-integration

.PHONY: test-rpc-service
test-rpc-service: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror -Iinclude $(GRAPH_CFLAGS) \
		tests/rpc.service.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
		$(GRAPH_LIBS) -lm -o build/test-rpc-service
	./build/test-rpc-service

.PHONY: test-message-trunk
test-message-trunk: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror -Iinclude $(GRAPH_CFLAGS) \
		tests/message.trunk.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
		$(GRAPH_LIBS) -lm -o build/test-message-trunk
	./build/test-message-trunk

.PHONY: test-rpc-message
test-rpc-message: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror -Iinclude $(GRAPH_CFLAGS) \
		tests/rpc.message.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
		$(GRAPH_LIBS) -lm -o build/test-rpc-message
	./build/test-rpc-message

.PHONY: test-message-blocks
test-message-blocks: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror -Iinclude $(GRAPH_CFLAGS) \
		tests/message.blocks.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
		$(GRAPH_LIBS) -lm -o build/test-message-blocks
	./build/test-message-blocks

.PHONY: test-message-graph
test-message-graph: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror -Iinclude $(GRAPH_CFLAGS) \
		tests/message.graph.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
		$(GRAPH_LIBS) -lm -o build/test-message-graph
	./build/test-message-graph

.PHONY: test-modem-link
test-modem-link:
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror -Iinclude \
		src/kiss.c src/modem.link.c tests/modem_link.c -o build/test-modem-link
	./build/test-modem-link

.PHONY: test-directory-schema
test-directory-schema: $(LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude $(shell $(PKG_CONFIG) --cflags glib-2.0 librustyaxe) \
	  -o build/test-directory-schema tests/directory_schema.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
	  $(shell $(PKG_CONFIG) --libs glib-2.0 librustyaxe)
	./build/test-directory-schema
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude $(shell $(PKG_CONFIG) --cflags glib-2.0 librustyaxe) \
	  -o build/test-directory-spyserver tests/directory_spyserver.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
	  $(shell $(PKG_CONFIG) --libs glib-2.0 librustyaxe)
	./build/test-directory-spyserver
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude $(shell $(PKG_CONFIG) --cflags glib-2.0 librustyaxe) \
	  -o build/test-directory-public tests/directory_public.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
	  $(shell $(PKG_CONFIG) --libs glib-2.0 librustyaxe)
	./build/test-directory-public

# The binary is a real target: make build/test-audio-route-compounds
# must recompile on source/library changes rather than accept a stale
# executable. The phony test target also executes it.
build/test-audio-route-compounds: tests/audio_route_compounds.c $(LIB) Makefile
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu2x -Iinclude $(GRAPH_CFLAGS) \
		$< -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) \
		$(GRAPH_LIBS) -lm -o $@

.PHONY: test-audio-route-compounds
test-audio-route-compounds: build/test-audio-route-compounds fwdsp-worker
	RR_FWDSP_CATALOG_PATH="$(CURDIR)/fwdsp-worker" ./build/test-audio-route-compounds

.PHONY: test-gr-worker
test-gr-worker:
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -pedantic -Iinclude \
		$(shell $(PKG_CONFIG) --cflags glib-2.0) src/compound.graph.c \
		src/gr.worker.c tests/gr_worker.c -o build/test-gr-worker \
		$(shell $(PKG_CONFIG) --libs glib-2.0) -lm
	./build/test-gr-worker

# Standalone headless recipe compiler: exercises Gst/LV2 composition
# without creating a GStreamer worker or touching audio hardware.
.PHONY: test-compound-worker-recipe
test-compound-worker-recipe:
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -I. -Iinclude \
		$(shell $(PKG_CONFIG) --cflags glib-2.0) src/compound.graph.c \
		libfwdspmgr/pipeline.recipe.c libfwdspmgr/tests/compound_recipe.c \
		-o build/test-compound-worker-recipe \
		$(shell $(PKG_CONFIG) --libs glib-2.0) -lm
	./build/test-compound-worker-recipe

# Supervisor-mocked end-to-end compound runtime bridge; no GStreamer or worker spawn.
.PHONY: test-compound-runtime
test-compound-runtime:
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -I. -Iinclude \
		$(GRAPH_CFLAGS) src/compound.graph.c \
		libfwdspmgr/pipeline.recipe.c libfwdspmgr/tests/compound_runtime.c \
		-o build/test-compound-runtime $(GRAPH_LIBS) -lm
	./build/test-compound-runtime

# Pure native LV2 recipe validation (no plugin host loaded).
# Pure MIDI message validation: no Lilv, audio worker, or hardware.
# Native subprocess typed-output framing (no Lilv/worker).
.PHONY: test-lv2-aux-frame
test-lv2-aux-frame:
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -I. -Iinclude \
		libfwdspmgr/tests/lv2_aux_frame.c -o build/test-lv2-aux-frame -lm
	./build/test-lv2-aux-frame

.PHONY: test-lv2-midi-short
test-lv2-midi-short:
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -I. -Iinclude \
		libfwdspmgr/tests/lv2_midi_short.c -o build/test-lv2-midi-short
	./build/test-lv2-midi-short

.PHONY: test-lv2-recipe
test-lv2-recipe:
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -I. -Iinclude \
		$(shell $(PKG_CONFIG) --cflags glib-2.0 librustyaxe) src/compound.graph.c \
		libfwdspmgr/tests/lv2_recipe.c -o build/test-lv2-recipe \
		$(shell $(PKG_CONFIG) --libs glib-2.0) -lm
	./build/test-lv2-recipe

.PHONY: test-compound-graph
test-compound-graph:
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -pedantic -Iinclude \
		$(shell $(PKG_CONFIG) --cflags glib-2.0) src/compound.graph.c \
		tests/compound_graph.c -o build/test-compound-graph \
		$(shell $(PKG_CONFIG) --libs glib-2.0) -lm
	./build/test-compound-graph

.PHONY: test-block-properties
test-block-properties: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude $(GRAPH_CFLAGS) -o build/test-block-properties tests/block_properties.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) $(GRAPH_LIBS) -lm
	./build/test-block-properties

check test: test-message-audio test-message-pair test-message-route test-message-integration test-rpc-service test-message-trunk test-rpc-message test-message-blocks test-message-graph test-tci test-tci-graph test-tci-iq test-tci-spectrum test-audio-route-compounds test-compound-graph test-compound-worker-recipe test-compound-runtime test-lv2-recipe test-lv2-midi-short test-lv2-aux-frame test-gr-worker test-script-uptime test-graph-downstream test-iq-graph test-block-properties test-addon-graph test-addon-loader test-directory-schema test-modem-link test-graph-rename libfwdspmgr.so fwdsp-worker
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude -o build/test-iq tests/iq.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB)
	./build/test-iq
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude -o build/test-aprs-kiss tests/aprs_kiss.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB)
	./build/test-aprs-kiss
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu2x -Iinclude $(GRAPH_CFLAGS) -o build/test-audio-fanout tests/audio_fanout.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) $(GRAPH_LIBS) -lm
	./build/test-audio-fanout
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu2x -Iinclude $(GRAPH_CFLAGS) -o build/test-audio-rate-plan tests/audio_rate_plan.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) $(GRAPH_LIBS) -lm
	./build/test-audio-rate-plan
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude -o build/test-audio-processors tests/audio_processors.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) -lm
	./build/test-audio-processors
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu2x -Iinclude $(GRAPH_CFLAGS) -o build/test-script-pcm tests/script_pcm.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB) $(GRAPH_LIBS) -lm
	./build/test-script-pcm
	@set -e; for test in libfwdspmgr/tests/test_*.sh; do bash "$$test"; done

# Extended worker integration needs the application's configured pipelines
# and codec plugins. Run it from a full rrpk checkout or override the
# RRCLIENT_TEST_CONFIG/RRSERVER_CONFIG/RRSERVER_PIPELINES_CONFIG variables.
.PHONY: test-hq-media
test-hq-media: all
	bash fwdsp/tests/test_hq_media_roundtrip.sh

# MIDI backends are separate plugins, not a mandatory core dependency.
.PHONY: midi-module install-midi test-midi
midi-module: $(LIB)
	$(MAKE) -C midi PREFIX="$(PREFIX)" LIBDIR="$(LIBDIR)"

install-midi: midi-module
	$(MAKE) -C midi install DESTDIR="$(DESTDIR)" PREFIX="$(PREFIX)" LIBDIR="$(LIBDIR)"

test-midi: $(LIB)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Iinclude $(GRAPH_CFLAGS) \
		-fPIC -shared -o build/rrmidi-test.so tests/midi_mock.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
		-Iinclude $(GRAPH_CFLAGS) -o build/test-midi tests/midi.c \
		-L. -Wl,-rpath,$(CURDIR) -l:$(LIB) $(GRAPH_LIBS) -lm
	./build/test-midi ./build/rrmidi-test.so
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
		-Iinclude $(GRAPH_CFLAGS) -o build/test-midi-graph tests/midi_graph.c \
		-L. -Wl,-rpath,$(CURDIR) -l:$(LIB) $(GRAPH_LIBS) -lm
	./build/test-midi-graph

.PHONY: test-worker
test-worker: all
	@set -e; for test in fwdsp/tests/test_*.sh; do bash "$test"; done

ifeq ($(MSYSTEM),UCRT64)
install: all
	install -Dm755 $(LIB) "$(DESTDIR)$(PREFIX)/bin/$(LIB)"
	install -Dm644 $(LIB_IMPORT) "$(DESTDIR)$(LIBDIR)/$(LIB_IMPORT)"
	install -Dm755 libfwdspmgr.dll "$(DESTDIR)$(PREFIX)/bin/libfwdspmgr.dll"
	install -Dm644 libfwdspmgr.dll.a "$(DESTDIR)$(LIBDIR)/libfwdspmgr.dll.a"
	install -Dm755 fwdsp.exe "$(DESTDIR)$(PREFIX)/bin/fwdsp.exe"
	install -Dm644 fwdsp/default-pipelines.h "$(DESTDIR)$(PREFIX)/include/fwdsp/default-pipelines.h"
	@set -e; for header in libfwdspmgr/*.h; do install -Dm644 "$$header" "$(DESTDIR)$(PREFIX)/include/$$header"; done
else ifeq ($(DARWIN_HOST),Darwin)
install: all
	install -Dm755 $(LIB) "$(DESTDIR)$(LIBDIR)/$(LIB)"
	ln -sfn $(LIB) "$(DESTDIR)$(LIBDIR)/librustyrig.dylib"
	install -Dm755 libfwdspmgr.0.dylib "$(DESTDIR)$(LIBDIR)/libfwdspmgr.0.dylib"
	ln -sfn libfwdspmgr.0.dylib "$(DESTDIR)$(LIBDIR)/libfwdspmgr.dylib"
	install -Dm755 fwdsp-worker "$(DESTDIR)$(PREFIX)/libexec/rustyrig/fwdsp"
	$(if $(filter yes,$(WITH_LV2DSP)),install -Dm755 rrlv2dsp "$(DESTDIR)$(PREFIX)/libexec/rustyrig/rrlv2dsp",@true)
	@set -e; for header in libfwdspmgr/*.h fwdsp/default-pipelines.h; do install -Dm644 "$$header" "$(DESTDIR)$(PREFIX)/include/$$header"; done
else
install: all librustyrig.so
	install -Dm755 libfwdspmgr.so.0 "$(DESTDIR)$(LIBDIR)/libfwdspmgr.so.0"
	ln -sfn libfwdspmgr.so.0 "$(DESTDIR)$(LIBDIR)/libfwdspmgr.so"
	@set -e; for header in libfwdspmgr/*.h fwdsp/default-pipelines.h; do install -Dm644 "$$header" "$(DESTDIR)$(PREFIX)/include/$$header"; done
	install -Dm755 fwdsp-worker "$(DESTDIR)$(PREFIX)/libexec/rustyrig/fwdsp"
	$(if $(filter yes,$(WITH_LV2DSP)),install -Dm755 rrlv2dsp "$(DESTDIR)$(PREFIX)/libexec/rustyrig/rrlv2dsp",@true)
	install -Dm755 $(LIB) "$(DESTDIR)$(LIBDIR)/$(LIB)"
	install -Dm755 build/plugins/rrblock-utility-dsp-0.2.0.so "$(DESTDIR)$(LIBDIR)/rustyrig/blocks/rrblock-utility-dsp-0.2.0.so"
	ln -sfn $(LIB) "$(DESTDIR)$(LIBDIR)/librustyrig.so"
endif
	@set -eu; for h in include/librustyrig/*.h; do \
		install -Dm644 "$$h" "$(DESTDIR)$(PREFIX)/include/librustyrig/$${h##*/}"; \
	done
	@mkdir -p "$(DESTDIR)$(LIBDIR)/pkgconfig"
ifneq ($(DARWIN_HOST),)
	sed -e 's|^prefix=.*|prefix=$(PREFIX)|' -e 's|^libdir=.*|libdir=$(LIBDIR)|' librustyrig.pc > "$(DESTDIR)$(LIBDIR)/pkgconfig/librustyrig.pc"
else ifeq ($(MSYSTEM),UCRT64)
	sed -e 's|^prefix=.*|prefix=$(PREFIX)|' -e 's|^libdir=.*|libdir=$(LIBDIR)|' librustyrig.pc > "$(DESTDIR)$(LIBDIR)/pkgconfig/librustyrig.pc"
else
	sed -e 's|@MULTIARCH@|$(DEB_HOST_MULTIARCH)|g' librustyrig.pc > "$(DESTDIR)$(LIBDIR)/pkgconfig/librustyrig.pc"
endif
	@set -eu; for family in rrgpio rrbridge; do \
		for header in include/$$family/*.h; do \
			install -Dm644 "$$header" "$(DESTDIR)$(PREFIX)/include/$$family/$${header##*/}"; \
		done; \
	done
	install -Dm644 include/librustyrig/modem-worker.h "$(DESTDIR)$(PREFIX)/include/rustyrig/modem-worker.h"
	install -Dm644 packaging/rustyrig-worker.pc "$(DESTDIR)$(PREFIX)/share/pkgconfig/rustyrig-worker.pc"
	install -Dm755 packaging/admin-permissions.sh "$(DESTDIR)$(PREFIX)/lib/rustyrig/admin-permissions"
	install -Dm755 packaging/mapdata-fetch.sh "$(DESTDIR)$(PREFIX)/lib/rustyrig/mapdata-fetch"
	install -Dm755 tools/mapdata-import.py "$(DESTDIR)$(PREFIX)/lib/rustyrig/mapdata-import"

clean:
	$(MAKE) -C midi clean
	rm -rf build librustyrig.so librustyrig.so.1 librustyrig.dylib librustyrig.1.dylib libfwdspmgr.0.dylib libfwdspmgr.dylib libfwdspmgr.so libfwdspmgr.so.0 fwdsp-worker librustyrig.dll librustyrig.dll.a libfwdspmgr.dll libfwdspmgr.dll.a fwdsp.exe rrlv2dsp

world: all

deb:
	dpkg-buildpackage $(if $(filter 1,$(RRPK_INCREMENTAL_PACKAGE)),-nc,) -us -uc -b -j$(or $(DEB_BUILD_JOBS),4)

DSP_PKGS := glib-2.0 librustyaxe librrprotocol
DSP_SOURCES := $(wildcard libfwdspmgr/*.c)
ifeq ($(MSYSTEM),UCRT64)
DSP_SOURCES := $(filter-out libfwdspmgr/dsp-worker.c,$(DSP_SOURCES))
else
DSP_SOURCES := $(filter-out libfwdspmgr/dsp-worker.win32.c,$(DSP_SOURCES))
endif
DSP_OBJS := $(patsubst libfwdspmgr/%.c,build/dsp/%.o,$(DSP_SOURCES))
DSP_CFLAGS = $(shell $(PKG_CONFIG) --cflags $(DSP_PKGS) 2>/dev/null)
DSP_LIBS = $(shell $(PKG_CONFIG) --libs $(DSP_PKGS) 2>/dev/null)

build/dsp/%.o: libfwdspmgr/%.c $(wildcard libfwdspmgr/*.h) fwdsp/default-pipelines.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu2x -fPIC -I. $(DSP_CFLAGS) -DRR_LIBEXECDIR='"$(PREFIX)/libexec/rustyrig"' -c -o $@ $<

ifeq ($(MSYSTEM),UCRT64)
libfwdspmgr.dll: $(DSP_OBJS)
	$(CC) -shared -Wl,--out-implib,libfwdspmgr.dll.a $(LDFLAGS) -o $@ $^ $(DSP_LIBS) -lm
else ifeq ($(DARWIN_HOST),Darwin)
libfwdspmgr.0.dylib: $(DSP_OBJS)
	$(CC) -dynamiclib -Wl,-install_name,@rpath/libfwdspmgr.0.dylib $(LDFLAGS) -o $@ $^ $(DSP_LIBS) -lm
	ln -sfn libfwdspmgr.0.dylib libfwdspmgr.dylib
else
libfwdspmgr.so.0: $(DSP_OBJS)
	$(CC) -shared -Wl,-soname,libfwdspmgr.so.0 $(LDFLAGS) -o $@ $^ $(DSP_LIBS) -lm
endif

libfwdspmgr.so: libfwdspmgr.so.0
	ln -sfn libfwdspmgr.so.0 $@

# The FWDSP worker and libfwdspmgr are owned by this shared source package,
# not the server daemon. The executable retains its existing installation path.
# Native LV2 is a standalone subprocess: no GStreamer dependency.
# Explicit WITH_LV2DSP selection, never inferred from ambient Lilv SDKs.
.PHONY: lv2dsp
lv2dsp: rrlv2dsp
rrlv2dsp: lv2dsp/rrlv2dsp.c libfwdspmgr/fwdsp-child-protocol.h libfwdspmgr/lv2-worker-limits.h libfwdspmgr/lv2-midi-short.h libfwdspmgr/lv2-aux-frame.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -I. -Iinclude \
		$(shell $(PKG_CONFIG) --cflags lilv-0 glib-2.0 librustyscript) \
		-o $@ lv2dsp/rrlv2dsp.c \
		$(shell $(PKG_CONFIG) --libs lilv-0 glib-2.0 librustyaxe) -lm
FWDSP_PKGS := gstreamer-1.0 gstreamer-app-1.0 glib-2.0 librustyaxe librrprotocol
FWDSP_CFLAGS = $(shell $(PKG_CONFIG) --cflags $(FWDSP_PKGS))
FWDSP_LIBS = $(shell $(PKG_CONFIG) --libs $(FWDSP_PKGS))
FWDSP_VERSION := $(shell dpkg-parsechangelog -S Version 2>/dev/null || echo 1.1.2)
FWDSP_WORKER_OBJS := build/fwdsp/fwdsp.o build/fwdsp/defconfig.o

build/fwdsp/%.o: fwdsp/%.c fwdsp/fwdsp-shared.h fwdsp/quality.h fwdsp/default-pipelines.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu2x -I. -Iinclude $(FWDSP_CFLAGS) -DVERSION='"$(FWDSP_VERSION)"' -c -o $@ $<

ifeq ($(MSYSTEM),UCRT64)
# Use the Windows GUI subsystem so spawning this DSP helper never opens
# a visible console. Its inherited stdout/stderr and binary IPC descriptors
# continue to work through the existing worker transport.
fwdsp.exe: $(FWDSP_WORKER_OBJS) libfwdspmgr.dll
	$(CC) $(LDFLAGS) -mwindows -o $@ $(FWDSP_WORKER_OBJS) -L. -lfwdspmgr $(FWDSP_LIBS) -lm -pthread
else ifeq ($(DARWIN_HOST),Darwin)
fwdsp-worker: $(FWDSP_WORKER_OBJS) libfwdspmgr.0.dylib
	$(CC) $(LDFLAGS) -o $@ $(FWDSP_WORKER_OBJS) -L. -Wl,-rpath,@executable_path/../../lib -lfwdspmgr $(FWDSP_LIBS) -lm -pthread
else
fwdsp-worker: $(FWDSP_WORKER_OBJS) libfwdspmgr.so
	$(CC) $(LDFLAGS) -o $@ $(FWDSP_WORKER_OBJS) -L. -Wl,-rpath-link,. -lfwdspmgr $(FWDSP_LIBS) -lm -pthread
endif
