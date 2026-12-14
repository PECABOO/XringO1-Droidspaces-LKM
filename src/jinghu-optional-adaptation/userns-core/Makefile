obj-m := ds_userns_core_test.o
ds_userns_core_test-y := main.o user_namespace.o credentials.o utsname.o ucount.o
ccflags-y += -DCONFIG_USER_NS=1 -include $(src)/names.h
ccflags-y += -Wno-declaration-after-statement -Wno-missing-prototypes -Wno-unused-function
