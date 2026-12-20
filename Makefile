CC ?= gcc
CFLAGS ?= -O2 -g
CPPFLAGS += -D_FILE_OFFSET_BITS=64
CFLAGS += -std=c11 -Wall -Wextra

.PHONY: all test clean

all: mirrorfs

mirrorfs: mirrorfs.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(shell pkg-config fuse3 --cflags) $< -o $@ $(shell pkg-config fuse3 --libs)

test: mirrorfs
	bash test.sh

clean:
	rm -f mirrorfs
