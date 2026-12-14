obj-m := ds_userns_sbowner_test.o
ds_userns_sbowner_test-y := capabilities.o
ds_userns_sbowner_test-y += main.o fork-credentials.o exec-capabilities.o fscontext.o fscontext-fixture.o proc-namespaces.o nsfs.o mntlife.o mntlife-fixture.o mntlife-debug.o mnttree.o mnttree-fixture.o superowner.o mntfsmount.o user_namespace.o credentials.o ucount.o proc.o identity.o setids.o groups.o $(addprefix deps/HooKern/lib/,hk.o hk_ksym.o hk_patch.o hk_flush.o hk_ptr.o hk_inline.o hk_inline_stub.o hk_kprobe.o hk_redir.o hk_kretprobe.o hk_sighook.o hk_cfi.o hk_xref.o) $(addprefix deps/KallRecon/lib/,core.o access.o discover.o symbol.o slide.o fastboot.o hint.o variant.o anchor.o)
ccflags-y += -DCONFIG_USER_NS=1 -DDS_USERNS_LIVE=1 -include $(src)/live-names.h
LINUXINCLUDE := -I$(src)/compat $(LINUXINCLUDE)
ccflags-y += -I$(src)/deps/HooKern/lib -I$(src)/deps/KallRecon/lib -I$(srctree) -I$(srctree)/fs/proc
ccflags-y += -Wno-unused-function -Wno-missing-prototypes -Wno-declaration-after-statement
