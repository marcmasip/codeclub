PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin
CC      ?= gcc
STATIC  ?= 1
NO_SDL  ?= $(STATIC)
CFLAGS  ?= -O2 -Wall -Wextra -Wpedantic -std=c11 -Isrc
LDFLAGS ?=

SRCS = src/main.c src/gfx.c src/fx.c src/vt.c src/pty.c src/diag_feed.c src/hud.c src/panel.c src/backend_fb.c

ALL_CFLAGS  := $(CFLAGS)
ALL_LDFLAGS := $(LDFLAGS)

# Default: 100% static /dev/fb0 stripped binary (portable across desktop & bare-metal servers).
# Use `make sdl` or `make debug` (or `make STATIC=0`) for windowed SDL2 builds in develop/.
ifeq ($(STATIC),1)
  ALL_LDFLAGS += -static -s
endif

ifneq ($(NO_SDL),1)
  SDL_CFLAGS := $(shell pkg-config --cflags sdl2 2>/dev/null)
  SDL_LIBS   := $(shell pkg-config --libs sdl2 2>/dev/null)
  ifneq ($(SDL_LIBS),)
    ALL_CFLAGS  += -DHAVE_SDL2 $(SDL_CFLAGS)
    ALL_LDFLAGS += $(SDL_LIBS)
    SRCS        += src/backend_sdl.c
  endif
endif

OBJS   = $(SRCS:.c=.o)
TARGET = club-term

.PHONY: all clean static fb-only sdl debug install demo

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(ALL_CFLAGS) -o $@ $(OBJS) $(ALL_LDFLAGS)

src/%.o: src/%.c
	$(CC) $(ALL_CFLAGS) -c -o $@ $<

static:
	$(MAKE) clean
	$(MAKE) STATIC=1 NO_SDL=1

fb-only: static

sdl:
	$(MAKE) clean
	$(MAKE) STATIC=0 NO_SDL=0

debug:
	$(MAKE) clean
	$(MAKE) STATIC=0 NO_SDL=0 CFLAGS="-O0 -g -Wall -Wextra -Wpedantic -std=c11 -Isrc"

install: $(TARGET)
	install -d "$(DESTDIR)$(BINDIR)"
	install -m 755 $(TARGET) "$(DESTDIR)$(BINDIR)/$(TARGET)"

demo: $(TARGET)
	./$(TARGET) --diag-bin ../club-diag/club-diag --demo-ppm demo_top.ppm --hud top
	./$(TARGET) --diag-bin ../club-diag/club-diag --demo-ppm demo_float.ppm --hud float
	./$(TARGET) --diag-bin ../club-diag/club-diag --demo-ppm demo_panel.ppm --hud top --demo-panel 1
	./$(TARGET) --diag-bin ../club-diag/club-diag --demo-ppm demo_panel2.ppm --hud top --demo-panel 2

clean:
	rm -f $(OBJS) src/backend_sdl.o $(TARGET) demo_top.ppm demo_float.ppm demo_panel.ppm demo_panel2.ppm
