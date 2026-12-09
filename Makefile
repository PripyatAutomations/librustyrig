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

clean:
	rm -rf build librustyrig.so librustyrig.so.1

world: all

deb:
	dpkg-buildpackage -us -uc -b -j$(or $(DEB_BUILD_JOBS),4)
