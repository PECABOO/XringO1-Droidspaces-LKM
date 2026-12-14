obj-m := ds_macvlan.o
ds_macvlan-y := macvlan.o symbols.o $(addprefix deps/KallRecon/lib/,core.o access.o discover.o symbol.o slide.o fastboot.o hint.o variant.o anchor.o)
ccflags-y += -DCONFIG_MACVLAN_MODULE=1
ccflags-y += -I$(src)/deps/KallRecon/lib -Wno-unused-function -Wno-missing-prototypes
