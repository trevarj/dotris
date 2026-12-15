.POSIX:
.SUFFIXES:

CC       = cc
CPPFLAGS = -D_XOPEN_SOURCE=700
CFLAGS   = -std=c99 -Wall -Wextra -Wpedantic -O2

PREFIX := /usr/local

INSTALL_DIR := $(DESTDIR)$(PREFIX)/bin/
MAN_DIR := $(DESTDIR)$(PREFIX)/man/man6/

OBJECTS = main.o ui.o kitty.o shower.o records.o grid.o tetriminos.o
TEST_OBJECTS = grid_test.o grid.o tetriminos.o

all: dotris

.PHONY: all test clean install install-man

dotris: $(OBJECTS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJECTS) `pkg-config --libs ncursesw zlib` $(LDLIBS)

$(OBJECTS) $(TEST_OBJECTS): dotris.h
main.o ui.o: ui.h
main.o records.o: records.h
ui.o kitty.o: kitty.h
ui.o shower.o: shower.h

ui.o: ui.c
	$(CC) $(CPPFLAGS) $(CFLAGS) `pkg-config --cflags-only-I ncursesw` -c ui.c

main.o: main.c
	$(CC) $(CPPFLAGS) $(CFLAGS) `pkg-config --cflags-only-I ncursesw` -c main.c

kitty.o: kitty.c
	$(CC) $(CPPFLAGS) $(CFLAGS) `pkg-config --cflags-only-I ncursesw zlib` -c kitty.c

grid_test.o: grid_test.c
	$(CC) $(CPPFLAGS) $(CFLAGS) `pkg-config --cflags check` -c grid_test.c

.SUFFIXES: .c .o
.c.o:
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $<

grid_test: $(TEST_OBJECTS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(TEST_OBJECTS) `pkg-config --libs check` $(LDLIBS)

test: grid_test
	./grid_test

clean:
	rm -f dotris dotris.6.gz grid_test *.o

install-man:
	gzip -fk dotris.6
	mkdir -p $(MAN_DIR)
	install dotris.6.gz $(MAN_DIR)

install: dotris install-man
	mkdir -p $(INSTALL_DIR)
	install dotris $(INSTALL_DIR)
