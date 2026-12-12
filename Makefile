CC ?= gcc
CFLAGS ?= -std=gnu17 -O2 -Wall -Wextra -Werror
SOURCES = src/main.c src/memory.c src/source.c src/words.c src/find.c src/views.c src/show.c src/check.c src/get.c src/hooks.c src/comptime.c src/read.c src/kinds.c src/emit.c

deflang: $(SOURCES) src/deflang.h
	$(CC) $(CFLAGS) -rdynamic $(SOURCES) -ldl -o $@

# `deflang` as a command: a link to this folder's, so that it finds runtime/
BIN ?= $(HOME)/.local/bin
install: deflang
	mkdir -p $(BIN)
	ln -sfn $(CURDIR)/deflang $(BIN)/deflang

uninstall:
	rm -f $(BIN)/deflang

check: deflang
	sh tests/run.sh
	sh tests/libs.sh
	python3 tests/examples.py

.PHONY: install uninstall check clean

clean:
	rm -f deflang
