# SPDX-License-Identifier: MIT
# make            build/kmux
# make tests      build/tests/*, unit test programs. Run them in a VM, not here.
# make SANITIZE=1 the same with address and undefined behaviour checks, in build-asan/
VERSION := 0.1.0
# The version of tmux whose behaviour this follows.
TMUX_VERSION := 3.8a
CC ?= cc
CFLAGS ?= -O2 -g
OUT := build
ifdef SANITIZE
OUT := build-asan
CFLAGS := -O1 -g
SAN := -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined -static-libasan -static-libubsan
endif
ALL_CFLAGS := -std=c11 $(CFLAGS) $(SAN) -Wall -Wextra -Werror -Wshadow -Wstrict-prototypes \
	-Isrc -DKMUX_VERSION='"$(VERSION)"' -DKMUX_TMUX_VERSION='"$(TMUX_VERSION)"' -MMD -MP
LIBS := -lutil -lm

SOURCES := $(sort $(wildcard src/*.c))
OBJECTS := $(SOURCES:src/%.c=$(OUT)/obj/%.o)
# Everything but main() is a library, so a test links only what it uses.
LIBRARY := $(OUT)/libkmux.a
TESTS := $(patsubst tests/unit/%.c,$(OUT)/tests/%,$(sort $(wildcard tests/unit/*_test.c)))

all: $(OUT)/kmux
tests: $(TESTS)
$(OUT)/kmux: $(OUT)/obj/main.o $(LIBRARY)
	$(CC) $(SAN) $(LDFLAGS) -o $@ $^ $(LIBS)
$(LIBRARY): $(filter-out $(OUT)/obj/main.o,$(OBJECTS))
	@rm -f $@
	$(AR) rcs $@ $^
$(OUT)/obj/%.o: src/%.c Makefile
	@mkdir -p $(@D)
	$(CC) $(ALL_CFLAGS) -c -o $@ $<
$(OUT)/tests/%: tests/unit/%.c tests/unit/test.h $(LIBRARY)
	@mkdir -p $(@D)
	$(CC) $(ALL_CFLAGS) -Itests/unit -MF $@.d -o $@ $< $(LIBRARY) $(LIBS)

PREFIX ?= /usr/local
# Installs the one program and its manual. Never add a "tmux" here: replacing tmux is the user's choice.
install: $(OUT)/kmux
	install -D -m 755 $(OUT)/kmux $(DESTDIR)$(PREFIX)/bin/kmux
	install -D -m 644 docs/kmux.1 $(DESTDIR)$(PREFIX)/share/man/man1/kmux.1
clean:
	rm -rf build build-asan
.PHONY: all tests install clean
-include $(OBJECTS:.o=.d) $(TESTS:=.d)
