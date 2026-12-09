.DEFAULT_GOAL := all
PREFIX ?= /usr
CC ?= cc
PKG_CONFIG ?= pkg-config
DEB_HOST_MULTIARCH ?= $(shell dpkg-architecture -qDEB_HOST_MULTIARCH 2>/dev/null)
LIBDIR ?= $(PREFIX)/lib/$(DEB_HOST_MULTIARCH)
CFLAGS ?= -O2 -g -Wall -Wextra -std=gnu11
CPPFLAGS ?=
LDFLAGS ?=
LIB := librustyrig.so.1

.PHONY: all clean check test install world deb
all: $(LIB)

build/iq.o: src/iq.c include/librustyrig/iq.h
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude -fPIC -c -o $@ $<

$(LIB): build/iq.o
	$(CC) -shared -Wl,-soname,$(LIB) $(LDFLAGS) -o $@ $^

librustyrig.so: $(LIB)
	ln -sfn $(LIB) $@

check test: $(LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Iinclude -o build/test-iq tests/iq.c -L. -Wl,-rpath,$(CURDIR) -l:$(LIB)
	./build/test-iq

install: all librustyrig.so
	install -Dm755 $(LIB) "$(DESTDIR)$(LIBDIR)/$(LIB)"
	ln -sfn $(LIB) "$(DESTDIR)$(LIBDIR)/librustyrig.so"
	@set -eu; for h in include/librustyrig/*.h; do \
		install -Dm644 "$$h" "$(DESTDIR)$(PREFIX)/include/librustyrig/$${h##*/}"; \
	done
	@mkdir -p "$(DESTDIR)$(LIBDIR)/pkgconfig"
	sed -e 's|@MULTIARCH@|$(DEB_HOST_MULTIARCH)|g' librustyrig.pc > "$(DESTDIR)$(LIBDIR)/pkgconfig/librustyrig.pc"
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
	rm -rf build librustyrig.so librustyrig.so.1

world: all

deb:
	dpkg-buildpackage -us -uc -b -j$(or $(DEB_BUILD_JOBS),4)
