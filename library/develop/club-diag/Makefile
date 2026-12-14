VERSION := 0.2.0
PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin
CC      ?= gcc
STATIC  ?= 1
CFLAGS  ?= -O2 -Wall -Wextra -Wshadow -std=c11 -D_GNU_SOURCE
LDFLAGS ?=

ALL_CFLAGS  := $(CFLAGS) -DCLUB_DIAG_VERSION=\"$(VERSION)\"
ALL_LDFLAGS := $(LDFLAGS)

# Default: 100% static stripped binary (portable across desktop & bare-metal servers).
# Use `make debug` or `make STATIC=0` for dynamic/debug builds in develop/.
ifeq ($(STATIC),1)
  ALL_LDFLAGS += -static -s
endif

SRCS       := src/main.c src/collect.c src/format.c src/report.c
OBJS       := $(SRCS:.c=.o)
TARGET     := club-diag

.PHONY: all static dynamic debug install clean

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(ALL_CFLAGS) -o $@ $(OBJS) $(ALL_LDFLAGS)

src/%.o: src/%.c src/diag.h
	$(CC) $(ALL_CFLAGS) -c -o $@ $<

static:
	$(MAKE) clean
	$(MAKE) STATIC=1

dynamic:
	$(MAKE) clean
	$(MAKE) STATIC=0

debug:
	$(MAKE) clean
	$(MAKE) STATIC=0 CFLAGS="-O0 -g -Wall -Wextra -Wshadow -std=c11 -D_GNU_SOURCE"

install: $(TARGET)
	install -d "$(DESTDIR)$(BINDIR)"
	install -m 755 $(TARGET) "$(DESTDIR)$(BINDIR)/$(TARGET)"

clean:
	rm -f $(OBJS) $(TARGET)
