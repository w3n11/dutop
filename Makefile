CC      ?= gcc
CFLAGS  ?= -std=c99 -O2 -Wall -Wextra -pedantic -D_FORTIFY_SOURCE=2 -fstack-protector-strong
STRICT   = -Werror -Wshadow -Wconversion -Wsign-conversion -Wformat=2 \
           -Wstrict-prototypes -Wnull-dereference -Wundef -Wcast-qual -fanalyzer

PREFIX  ?= /usr/local
BINDIR   = $(PREFIX)/bin

all: dutop

dutop: dutop.c
	$(CC) $(CFLAGS) -o $@ $<

strict: dutop.c
	$(CC) $(CFLAGS) $(STRICT) -o dutop $<

install: dutop
	install -Dm755 dutop $(DESTDIR)$(BINDIR)/dutop

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/dutop

clean:
	rm -f dutop

test: dutop
	./test.sh ./dutop

.PHONY: all strict install uninstall clean test