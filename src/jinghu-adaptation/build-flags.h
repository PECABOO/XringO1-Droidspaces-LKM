/* Keep __nocfi effective when using KCFI with the prepared non-CFI tree. */
#include <linux/compiler_types.h>
#undef __nocfi
#define __nocfi __attribute__((__no_sanitize__("kcfi")))

/*
 * v1.2.3-exp 修复 #1：精准 kCFI opt-out。
 *
 * 真机 g284 实测 CONFIG_CFI=y + CONFIG_CFI_PERMISSIVE 未启用，因此
 * 不能全局去掉 -fsanitize=kcfi：模块对外回调（ops/kprobe/file_operations）
 * 必须保留函数入口前 4 字节的 kCFI typeid preamble，否则内核侧间接调用
 * 的校验会读到垃圾 hash 并在内核里 panic。
 *
 * 本宏只关闭「本函数体内间接调用点」的校验，不改变函数自身的 preamble。
 * 仅用于 4 个含跨树 hash 不匹配的 brk #0x8229 的热路径函数。
 * 需要 -Wno-unknown-sanitizers（"cfi" 在 -fsanitize=kcfi 下不是已知组名）。
 */
#define DS_KCFI_OPT_OUT __attribute__((__no_sanitize__("cfi", "kcfi")))
/* The running kernel includes the two SCS pointers in thread_info. */
#ifndef CONFIG_SHADOW_CALL_STACK
#define CONFIG_SHADOW_CALL_STACK 1
#endif
