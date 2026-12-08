CC      ?= cc
OPT     ?= -O2 -g
STD     = -std=c11 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE
WARN    = -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Wformat=2
override CFLAGS += $(OPT) $(STD) $(WARN) -Iinclude
SRC     = src/common.c src/trie.c src/vocab.c src/codec.c src/tokenizer.c src/book.c src/library.c src/reader.c
OBJ     = $(SRC:src/%.c=build/%.o)
HDR     = $(wildcard include/*.h)

all: biblios

build:
	mkdir -p build

build/%.o: src/%.c $(HDR) | build
	$(CC) $(CFLAGS) -c $< -o $@

biblios: $(OBJ) build/main.o
	$(CC) $(CFLAGS) -o $@ $^

build/test_main: tests/test_main.c $(OBJ)
	$(CC) $(CFLAGS) -Isrc -o $@ $^

test: biblios build/test_main
	./build/test_main
	sh tests/smoke.sh ./biblios

# Sanitizer build of everything (ASan + UBSan), then the same tests.
asan:
	mkdir -p build
	$(CC) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer $(STD) $(WARN) -Iinclude -o build/biblios_asan $(SRC) src/main.c
	$(CC) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer $(STD) $(WARN) -Iinclude -o build/test_asan tests/test_main.c $(SRC)
	./build/test_asan
	sh tests/smoke.sh ./build/biblios_asan

# Warnings are errors.
strict:
	$(MAKE) clean
	$(MAKE) CFLAGS="-Werror" all build/test_main

clean:
	rm -rf build biblios
.PHONY: all test asan strict clean
