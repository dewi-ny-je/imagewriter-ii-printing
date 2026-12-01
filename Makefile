CC      ?= cc
CFLAGS  ?= -O2 -Wall -Wextra -std=c99
CUPS_CFLAGS := $(shell cups-config --cflags 2>/dev/null)
CUPS_LIBS   := $(shell cups-config --libs 2>/dev/null || echo -lcups)

PREFIX      ?= /usr
CUPS_FILTER ?= $(shell cups-config --serverbin 2>/dev/null || echo /usr/lib/cups)/filter
CUPS_MODEL  ?= $(PREFIX)/share/ppd/imagewriter2

all: build/rastertoiw2 build/ppmtoiw2

build:
	mkdir -p build

build/rastertoiw2: filter/rastertoiw2.c filter/iw2.c filter/iw2.h | build
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -Wno-deprecated-declarations $(CUPS_CFLAGS) \
	    -o $@ filter/rastertoiw2.c filter/iw2.c $(CUPS_LIBS) -lcupsimage -lm

build/ppmtoiw2: filter/ppmtoiw2.c filter/iw2.c filter/iw2.h | build
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -o $@ filter/ppmtoiw2.c filter/iw2.c -lm

test: build/ppmtoiw2
	python3 tests/test_ordering.py

install: all
	install -D -m 0755 build/rastertoiw2 $(DESTDIR)$(CUPS_FILTER)/rastertoiw2
	install -D -m 0644 ppd/imagewriter2.ppd $(DESTDIR)$(CUPS_MODEL)/imagewriter2.ppd
	install -D -m 0755 build/ppmtoiw2 $(DESTDIR)$(PREFIX)/bin/ppmtoiw2

clean:
	rm -rf build

.PHONY: all test install clean
