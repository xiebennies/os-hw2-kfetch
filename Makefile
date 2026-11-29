obj-m := kfetch_mod_315605021.o

ARCH := riscv
CROSS_COMPILE := riscv64-linux-gnu-
KDIR ?= $(abspath $(CURDIR)/../linux-v6.8-devkit)

.PHONY: all clean

all:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) modules

clean:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) clean
