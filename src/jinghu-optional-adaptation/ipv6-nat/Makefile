obj-m := ds_ip6table_nat.o
ds_ip6table_nat-y := nat.o $(addprefix deps/KallRecon/lib/,core.o access.o discover.o symbol.o slide.o fastboot.o hint.o variant.o anchor.o)
ccflags-y += -I$(src)/deps/KallRecon/lib
ccflags-y += -Wno-unused-function -Wno-missing-prototypes
