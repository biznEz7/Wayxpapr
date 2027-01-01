# make            build the window for every GTK version (3, 4) that is installed
# make install    into ~/.local (or PREFIX=/usr/local)
#
# When wayxpapr starts it uses GTK 3 if it can, otherwise GTK 4.

PREFIX ?= $(HOME)/.local
PKG_CONFIG ?= pkg-config
CFLAGS ?= -O2 -g

GTK3_PACKAGE = gtk+-3.0
GTK4_PACKAGE = gtk4
GTK_VERSIONS ?= $(foreach v,3 4,$(shell $(PKG_CONFIG) --exists $(GTK$(v)_PACKAGE) && echo $(v)))

PACKAGES = gdk-pixbuf-2.0 gio-2.0 wayland-client x11 xrandr
OBJECTS = $(patsubst %,build/%.o,main config draw toolkit x11 wayland background layer-shell)
WINDOWS = $(patsubst %,build/window-gtk%.so,$(GTK_VERSIONS))
COMPILE = $(CC) -std=gnu11 -Wall -Wextra $(CPPFLAGS) $(CFLAGS)
LIBDIR = $(DESTDIR)$(PREFIX)/lib/wayxpapr

all: build/wayxpapr $(WINDOWS)
ifeq ($(strip $(GTK_VERSIONS)),)
	$(error Neither GTK 3 nor GTK 4 was found; install gtk3 or gtk4)
endif

# -rdynamic lets the window plug-ins call back into the program.
build/wayxpapr: $(OBJECTS)
	$(CC) $(CFLAGS) $(LDFLAGS) -rdynamic -o $@ $^ $(shell $(PKG_CONFIG) --libs $(PACKAGES)) -lm -ldl

build/%.o: src/%.c src/wayxpapr.h src/layer-shell.h
	@$(PKG_CONFIG) --print-errors --exists $(PACKAGES)
	@mkdir -p build
	$(COMPILE) $(shell $(PKG_CONFIG) --cflags $(PACKAGES)) -c -o $@ $<

build/window-gtk%.so: src/window.c src/wayxpapr.h
	@$(PKG_CONFIG) --print-errors --exists $(GTK$*_PACKAGE)
	@mkdir -p build
	$(COMPILE) $(LDFLAGS) -fPIC -shared $(shell $(PKG_CONFIG) --cflags $(GTK$*_PACKAGE) gmodule-2.0) \
		-o $@ $< $(shell $(PKG_CONFIG) --libs $(GTK$*_PACKAGE))

install: all
	install -Dm755 build/wayxpapr "$(DESTDIR)$(PREFIX)/bin/wayxpapr"
	rm -f "$(LIBDIR)"/window-gtk*.so
	install -d "$(LIBDIR)"
	install -m755 $(WINDOWS) "$(LIBDIR)"
	install -d "$(DESTDIR)$(PREFIX)/share/applications"
# The full path, because app launchers often don't have ~/.local/bin on their PATH.
	sed 's|^Exec=.*|Exec="$(PREFIX)/bin/wayxpapr"|' io.github.wayxpapr.desktop \
		> "$(DESTDIR)$(PREFIX)/share/applications/io.github.wayxpapr.desktop"
	chmod 644 "$(DESTDIR)$(PREFIX)/share/applications/io.github.wayxpapr.desktop"

uninstall:
	rm -f "$(DESTDIR)$(PREFIX)/bin/wayxpapr"
	rm -rf "$(LIBDIR)"
	rm -f "$(DESTDIR)$(PREFIX)/share/applications/io.github.wayxpapr.desktop"

clean:
	rm -rf build

.PHONY: all install uninstall clean
