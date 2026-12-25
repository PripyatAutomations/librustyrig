# Optional, shared host-neutral MIDI provider (not part of core ABI).
# The exact same rr_midi_backend_v1 contract serves rrclient and rrserver.
PREFIX ?= /usr
CC ?= cc
PKG_CONFIG ?= pkg-config
DEB_HOST_MULTIARCH ?= $(shell dpkg-architecture -qDEB_HOST_MULTIARCH 2>/dev/null)
LIBDIR ?= $(PREFIX)/lib/$(DEB_HOST_MULTIARCH)
MSYS := $(filter UCRT64,$(MSYSTEM))
DARWIN := $(filter Darwin,$(shell uname -s))

ifeq ($(MSYS),UCRT64)
OUTPUT := rrmidi-winmm.dll
CFLAGS_PLATFORM :=
LIBS_PLATFORM := -L.. -lrustyrig -lwinmm
SHARED_FLAGS := -shared
MODULE_DIR := $(PREFIX)/bin
LIBS_CORE := -L.. -lrustyrig
else ifneq ($(DARWIN),)
OUTPUT := rrmidi-coremidi.dylib
CFLAGS_PLATFORM :=
LIBS_PLATFORM := -L.. -lrustyrig -framework CoreMIDI -framework CoreFoundation
SHARED_FLAGS := -dynamiclib
MODULE_DIR := $(LIBDIR)/rustyrig/modules/midi
LIBS_CORE := -L.. -lrustyrig
else
OUTPUT := rrmidi-alsa.so
CFLAGS_PLATFORM := $(shell $(PKG_CONFIG) --cflags alsa gthread-2.0)
LIBS_PLATFORM := -L.. -l:librustyrig.so.1 $(shell $(PKG_CONFIG) --libs alsa gthread-2.0)
SHARED_FLAGS := -shared -Wl,-z,defs
MODULE_DIR := $(LIBDIR)/rustyrig/modules/midi
LIBS_CORE := -L.. -l:librustyrig.so.1
endif

MONITOR := rrmidi-monitor$(if $(MSYS),.exe,)
.PHONY: all install clean
all: $(OUTPUT) $(MONITOR)
$(OUTPUT): backend.c ../include/librustyrig/midi.h
ifeq ($(MSYS)$(DARWIN),)
	@$(PKG_CONFIG) --exists alsa gthread-2.0 || { \
		echo 'Optional MIDI backend requires libasound2-dev and libglib2.0-dev (pkg-config alsa gthread-2.0)' >&2; exit 1; }
endif
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -fPIC -I../include \
		$(CFLAGS_PLATFORM) $(SHARED_FLAGS) -o $@ backend.c $(LIBS_PLATFORM)

$(MONITOR): monitor.c ../include/librustyrig/midi.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra \
		-I../include $(shell $(PKG_CONFIG) --cflags glib-2.0 gmodule-2.0) \
		-DRR_MIDI_DEFAULT_MODULE='"$(MODULE_DIR)/$(OUTPUT)"' \
		-o $@ monitor.c $(LIBS_CORE) \
		$(shell $(PKG_CONFIG) --libs glib-2.0 gmodule-2.0)

install: all
	install -Dm755 $(OUTPUT) "$(DESTDIR)$(MODULE_DIR)/$(OUTPUT)"
	install -Dm755 $(MONITOR) "$(DESTDIR)$(PREFIX)/bin/$(MONITOR)"

clean:
	rm -f rrmidi-alsa.so rrmidi-coremidi.dylib rrmidi-winmm.dll \
		rrmidi-monitor rrmidi-monitor.exe
