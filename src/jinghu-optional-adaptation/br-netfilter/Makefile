# SPDX-License-Identifier: GPL-2.0-only
obj-m := ds_br_netfilter.o
ds_br_netfilter-y := \
	br_netfilter_hooks.o \
	br_netfilter_ipv6.o \
	symbols.o \
	$(addprefix deps/KallRecon/lib/,core.o access.o discover.o symbol.o slide.o fastboot.o hint.o variant.o anchor.o)

ccflags-y += -I$(src) -I$(src)/deps/KallRecon/lib
ccflags-y += -Wno-unused-function -Wno-missing-prototypes
