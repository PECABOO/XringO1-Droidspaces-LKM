/* Keep __nocfi effective when using KCFI with the prepared non-CFI tree. */
#include <linux/compiler_types.h>
#undef __nocfi
#define __nocfi __attribute__((__no_sanitize__("kcfi")))

/*
 * T52: DS_KCFI_OPT_OUT removed — all 4 previously opted-out TUs (proc_ns.c,
 * nsproxy.c, live-unix.c, live-mount-618.c) now compile under strict kCFI
 * with verified g284 BTF function prototypes.
 */
/* The running kernel includes the two SCS pointers in thread_info. */
#ifndef CONFIG_SHADOW_CALL_STACK
#define CONFIG_SHADOW_CALL_STACK 1
#endif
