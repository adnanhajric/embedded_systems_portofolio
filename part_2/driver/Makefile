# Out-of-tree kbuild Makefile for simdevice.ko
#
# Usage:
#   make                 # build simdevice.ko against the running kernel
#   make KDIR=/path/to/kernel/build   # build against a different kernel tree
#   make clean

obj-m += simdevice.o

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD  := $(shell pwd)

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean

install: all
	$(MAKE) -C $(KDIR) M=$(PWD) modules_install
	depmod -a

.PHONY: all clean install
