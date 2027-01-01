CC ?= gcc
CFLAGS ?= -O2 -g
WARNINGS = -std=c11 -Wall -Wextra -Wpedantic -Wshadow
SANITIZE = -g -fsanitize=address,undefined -fno-sanitize-recover=all
PREFIX ?= /usr/local

SRC = src/main.c src/parser.c src/jobs.c src/builtins.c
HDR = src/parser.h src/jobs.h src/builtins.h
# not ./tinyshell: that is the directory of phase 1
BIN = build/tinyshell

all: $(BIN)

$(BIN): $(SRC) $(HDR)
	mkdir -p build
	$(CC) $(WARNINGS) $(CPPFLAGS) $(CFLAGS) $(SRC) -o $@ $(LDFLAGS)

$(BIN)-asan: $(SRC) $(HDR)
	mkdir -p build
	$(CC) $(WARNINGS) $(CPPFLAGS) $(SANITIZE) $(SRC) -o $@

test: $(BIN)
	python3 tests/test_shell.py

# the same tests against a build with AddressSanitizer and UBSan
test-asan: $(BIN)-asan
	TINYSHELL=$(BIN)-asan python3 tests/test_shell.py

install: $(BIN)
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 $(BIN) $(DESTDIR)$(PREFIX)/bin/tinyshell

clean:
	rm -rf build

.PHONY: all test test-asan install clean
