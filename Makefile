# fanctl — fan control for Apple Silicon Macs (Asahi Linux)
#
# Bare `make` builds the kernel module from this directory.
# kbuild also includes this file when invoked with M=$(pwd).

ifneq ($(KERNELRELEASE),)
# --- kbuild pass -----------------------------------------------------------
obj-m += fanctl.o

else
# --- normal pass -----------------------------------------------------------
KDIR ?= /usr/lib/modules/$(shell uname -r)/build
PWD  := $(CURDIR)

.PHONY: all modules install load unload reload speed clean help

all: modules

modules:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

# Build, install the module + CLI, and load it.
install: modules
	sudo install -Dm644 fanctl.ko /lib/modules/$(shell uname -r)/extra/fanctl.ko
	sudo install -Dm755 fanctl /usr/local/bin/fanctl
	sudo depmod -a
	$(MAKE) load

load:
	sudo modprobe fanctl

unload:
	sudo modprobe -r fanctl || sudo rmmod fanctl

reload: unload load

# Show current setting and live RPMs.
speed:
	./fanctl status

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean

help:
	@echo "fanctl Makefile targets:"
	@echo "  make          - build fanctl.ko"
	@echo "  make install  - build + install module and CLI, then load"
	@echo "  make load     - load the module"
	@echo "  make unload   - unload the module (returns fans to SMC)"
	@echo "  make reload   - unload + load"
	@echo "  make speed    - show current speed and live RPMs"
	@echo "  make clean    - remove build artifacts"
endif
