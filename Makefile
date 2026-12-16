CC     ?= cc
CFLAGS ?= -O2
PREFIX ?= /usr/local
STD     = -std=c89 -pedantic -Wall -D_POSIX_C_SOURCE=200809L

r89: r89.c
	$(CC) $(STD) $(CFLAGS) -o $@ r89.c

install: r89
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 r89 $(DESTDIR)$(PREFIX)/bin/r89

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/r89

clean:
	rm -f r89

.PHONY: install uninstall clean
