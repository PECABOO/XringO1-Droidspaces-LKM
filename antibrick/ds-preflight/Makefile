# ds-preflight - static arm64 anti-brick preflight
# SPDX-License-Identifier: GPL-2.0-only
#
#   make            build the arm64 static device binary
#   make host       build the x86_64 binary used by the unit tests
#   make test       run the host unit test suite
#   make clean

CROSS      ?= aarch64-linux-gnu-
CC_DEVICE  ?= $(CROSS)gcc
CC_HOST    ?= cc
CFLAGS     ?= -O2 -std=gnu11 -Wall -Wextra -Wno-unused-parameter
LDFLAGS    ?=

SRC        := src/ds-preflight.c
HDR        := src/import-symbols.h
SYMS       := src/import-symbols.txt
DEVICE_BIN := bin/ds-preflight
HOST_BIN   := build/ds-preflight-host

.PHONY: all device host test clean

all: device

device: $(DEVICE_BIN)

$(HDR): $(SYMS) tools/gen-symbols.py
	python3 tools/gen-symbols.py $(SYMS) $(HDR)

$(DEVICE_BIN): $(SRC) $(HDR)
	@mkdir -p bin
	$(CC_DEVICE) $(CFLAGS) -static -o $@ $(SRC) $(LDFLAGS)
	@file $@

host: $(HOST_BIN)

$(HOST_BIN): $(SRC) $(HDR)
	@mkdir -p build
	$(CC_HOST) $(CFLAGS) -o $@ $(SRC) $(LDFLAGS)

test: $(HOST_BIN)
	./tests/test-preflight.sh

clean:
	rm -rf bin build
