obj-m += ds_xt_addrtype.o
ds_xt_addrtype-y := xt_addrtype-upstream.o kallrecon-glue.o \
	deps/KallRecon/lib/core.o deps/KallRecon/lib/access.o \
	deps/KallRecon/lib/discover.o deps/KallRecon/lib/symbol.o \
	deps/KallRecon/lib/slide.o deps/KallRecon/lib/fastboot.o \
	deps/KallRecon/lib/hint.o deps/KallRecon/lib/variant.o \
	deps/KallRecon/lib/anchor.o

ccflags-y += -Ideps/KallRecon/lib
ccflags-y += -std=gnu11
ccflags-y += -Wno-declaration-after-statement -Wno-unused-variable
ccflags-y += -Wno-unused-function -Wno-strict-prototypes
