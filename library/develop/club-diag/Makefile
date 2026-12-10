VERSION := 0.1.0
PREFIX  ?= /usr
BINDIR  ?= $(PREFIX)/bin
CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra -Wshadow -std=c11 -D_GNU_SOURCE
LDFLAGS ?=

ALL_CFLAGS := $(CFLAGS) -DCLUB_DIAG_VERSION=\"$(VERSION)\"
SRCS       := src/main.c src/collect.c src/format.c src/report.c
OBJS       := $(SRCS:.c=.o)
TARGET     := club-diag

.PHONY: all static install clean

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(ALL_CFLAGS) -o $@ $(OBJS) $(LDFLAGS)

src/%.o: src/%.c src/diag.h
	$(CC) $(ALL_CFLAGS) -c -o $@ $<

static:
	$(MAKE) clean
	$(MAKE) LDFLAGS="$(LDFLAGS) -static"

install: $(TARGET)
	install -d "$(DESTDIR)$(BINDIR)"
	install -m 755 $(TARGET) "$(DESTDIR)$(BINDIR)/$(TARGET)"

clean:
	rm -f $(OBJS) $(TARGET)
