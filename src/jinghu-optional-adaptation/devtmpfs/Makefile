obj-m := ds_devtmpfs.o
ds_devtmpfs-y := main.o devtmpfs.o hooks.o symbols.o $(addprefix deps/HooKern/lib/,hk.o hk_ksym.o hk_patch.o hk_flush.o hk_ptr.o hk_inline.o hk_inline_stub.o hk_kprobe.o hk_redir.o hk_kretprobe.o hk_sighook.o hk_cfi.o hk_xref.o) $(addprefix deps/KallRecon/lib/,core.o access.o discover.o symbol.o slide.o fastboot.o hint.o variant.o anchor.o)
ccflags-y += -I$(src)/deps/HooKern/lib -I$(src)/deps/KallRecon/lib -I$(srctree)
ccflags-y += -Wno-unused-function -Wno-missing-prototypes
