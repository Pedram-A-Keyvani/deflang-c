CC ?= gcc
CFLAGS ?= -std=gnu17 -O2 -Wall -Wextra -Werror
SOURCES = src/main.c src/memory.c src/source.c src/words.c src/views.c src/show.c src/hooks.c src/comptime.c src/read.c src/kinds.c src/emit.c

deflang: $(SOURCES) src/deflang.h
	$(CC) $(CFLAGS) -rdynamic $(SOURCES) -ldl -o $@

check: deflang
	sh tests/run.sh

clean:
	rm -f deflang
