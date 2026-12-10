PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin
CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra -Wpedantic -std=c11 -Isrc
LDFLAGS ?=

SRCS = src/main.c src/gfx.c src/fx.c src/vt.c src/pty.c src/diag_feed.c src/hud.c src/panel.c src/backend_fb.c

# Set NO_SDL=1 for pure zero-dependency /dev/fb0 build (e.g. codeclub rootfs)
ifndef NO_SDL
  SDL_CFLAGS := $(shell pkg-config --cflags sdl2 2>/dev/null)
  SDL_LIBS   := $(shell pkg-config --libs sdl2 2>/dev/null)
  ifneq ($(SDL_LIBS),)
    CFLAGS  += -DHAVE_SDL2 $(SDL_CFLAGS)
    LDFLAGS += $(SDL_LIBS)
    SRCS    += src/backend_sdl.c
  endif
endif

OBJS = $(SRCS:.c=.o)
TARGET = club-term

.PHONY: all clean fb-only install demo

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS)

fb-only:
	$(MAKE) clean
	$(MAKE) NO_SDL=1

install: $(TARGET)
	install -d "$(DESTDIR)$(BINDIR)"
	install -m 755 $(TARGET) "$(DESTDIR)$(BINDIR)/$(TARGET)"

demo: $(TARGET)
	./$(TARGET) --demo-ppm demo_top.ppm --hud top
	./$(TARGET) --demo-ppm demo_float.ppm --hud float
	./$(TARGET) --demo-ppm demo_panel.ppm --hud top --demo-panel 1

clean:
	rm -f $(OBJS) $(TARGET) demo_top.ppm demo_float.ppm demo_panel.ppm
