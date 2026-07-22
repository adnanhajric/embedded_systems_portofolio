CC      ?= gcc
CFLAGS  ?= -Wall -Wextra -O2

all: test_device

test_device: test_device.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f test_device

.PHONY: all clean
