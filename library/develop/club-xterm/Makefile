PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share/club-xterm
CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra -Wpedantic -std=c11 -Isrc
LDFLAGS ?=

LIBS    := -lX11 -lEGL -lGLESv2 -lm
SRCS    := src/main.c src/x11_egl.c src/gpu.c src/bg.c src/hud.c src/atlas.c src/vt.c src/pty.c src/conf.c src/ipc.c
OBJS    := $(SRCS:.c=.o)
TARGET  := club-xterm

BAKER   := tools/club-atlas-bake
FT_CFLAGS    := $(shell pkg-config --cflags freetype2 2>/dev/null)
FT_LIBS      := $(shell pkg-config --libs freetype2 2>/dev/null)
CAIRO_CFLAGS := $(shell pkg-config --cflags cairo-ft 2>/dev/null)
CAIRO_LIBS   := $(shell pkg-config --libs cairo-ft 2>/dev/null)
ifneq ($(CAIRO_LIBS),)
  BAKER_CFLAGS := -DHAVE_CAIRO $(CAIRO_CFLAGS)
  BAKER_LIBS   := $(CAIRO_LIBS)
else
  BAKER_CFLAGS := $(FT_CFLAGS)
  BAKER_LIBS   := $(FT_LIBS)
endif

.PHONY: all atlas baker icon debug install clean

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS) $(LIBS)

src/%.o: src/%.c src/xterm.h src/config.h
	$(CC) $(CFLAGS) -c -o $@ $<

$(BAKER): tools/club-atlas-bake.c src/xterm.h
	$(CC) $(CFLAGS) $(BAKER_CFLAGS) -o $@ $< $(BAKER_LIBS) -lm

baker: $(BAKER)

icon: logo.png
	python3 tools/bake_icon.py logo.png src/logo_icon.h

atlas: $(BAKER)
	mkdir -p assets
	./$(BAKER) --size 12 -o assets/hack12.catlas
	./$(BAKER) --size 14 -o assets/hack14.catlas
	./$(BAKER) --size 15 -o assets/hack15.catlas
	./$(BAKER) --size 16 -o assets/hack16.catlas
	./$(BAKER) --size 18 -o assets/hack18.catlas

debug:
	$(MAKE) clean
	$(MAKE) CFLAGS="-O0 -g -Wall -Wextra -Wpedantic -std=c11 -Isrc"

install: $(TARGET)
	install -d "$(DESTDIR)$(BINDIR)" "$(DESTDIR)$(DATADIR)" "$(DESTDIR)$(PREFIX)/share/pixmaps"
	install -m 755 $(TARGET) "$(DESTDIR)$(BINDIR)/$(TARGET)"
	if [ -f logo.png ]; then install -m 644 logo.png "$(DESTDIR)$(PREFIX)/share/pixmaps/club-xterm.png"; fi
	for f in assets/*.catlas; do \
		if [ -f "$$f" ]; then install -m 644 "$$f" "$(DESTDIR)$(DATADIR)/"; fi; \
	done

clean:
	rm -f $(OBJS) $(TARGET) $(BAKER)
