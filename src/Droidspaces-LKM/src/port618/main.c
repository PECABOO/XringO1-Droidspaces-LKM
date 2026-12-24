// SPDX-License-Identifier: GPL-2.0-only
#define pr_fmt(fmt) "droidspaces_ns: " fmt
#include <linux/module.h>
#include <linux/capability.h>
#include <linux/kstrtox.h>
#include <linux/mutex.h>
#include <linux/utsname.h>
#include <linux/of.h>
#include "core.h"
#include "hint.h"
#include "port.h"
#include "ipc-backend.h"
#include "../gki-target.h"
#ifdef DS_USERNS_LIVE
#include "../userns/live.h"
#endif

#ifdef DS_USERNS_LIVE
static bool hardware_preflight_only;
extern int ds_userns_reboot_kprobe_preflight(void);
extern int ds_userns_fuse_ref_preflight(void);
#endif

/*
 * L0 -> L1 in-place promotion.
 *
 * insmod activate=0 userns_device_test=1 (L0 standby) resolves and validates
 * every hook entry, runs the user-namespace, FUSE and kprobe preflights and
 * then stays resident without patching a single byte.  The 15 s KallRecon
 * discovery and the whole entry preflight are already done at that point.
 * Writing 1 to /sys/module/droidspaces_ns/parameters/activate (0600, root
 * only) then runs the remaining L1 steps against the in-memory symbol
 * table: re-validate every entry against the live kernel text, initialise
 * the PID/IPC backends, run the core selftests and install the hooks in one
 * stop_machine transaction.  No second scan, no rmmod/insmod cycle.
 *
 * Failure handling is fail-closed: the backends are torn down again, the
 * state latches to "failed" and the module stays unloadable, so the
 * operator path falls back to the traditional insmod activate=1.  The
 * module refcount is held for the whole callback so rmmod cannot race it.
 */
enum ds_activation_state {
	DS_ACT_STANDBY,		/* L0: preflight passed, nothing patched */
	DS_ACT_ACTIVE,		/* L1: hooks installed, pinned until reboot */
	DS_ACT_FAILED,		/* promotion rolled back; still unloadable */
};
static enum ds_activation_state ds_activation;
static DEFINE_MUTEX(ds_activation_lock);
static bool ds_module_ready;
static bool ds_l1_backends_ready;
static bool activate;

static int ds_promote_locked(void)
{
	int ret;

	switch (ds_activation) {
	case DS_ACT_ACTIVE:
		return -EALREADY;
	case DS_ACT_FAILED:
		return -EPERM;
	default:
		break;
	}
	/* Another module may have claimed a prologue since the L0 preflight:
	 * resolve and validate every entry again against the live text.  This
	 * is an in-memory table walk, not a second KallRecon scan. */
	ret = ds_hooks_prepare();
	if (ret) {
		pr_err("promotion: entry revalidation failed: %d\n", ret);
		goto fail;
	}
	if (!ds_l1_backends_ready) {
		ret = ds_pid_init();
		if (ret) {
			pr_err("promotion: PID namespace subsystem initialization failed: %d\n", ret);
			goto fail;
		}
		ret = ds_ipc_backend_init();
		if (ret) {
			pr_err("promotion: IPC namespace subsystem initialization failed: %d\n", ret);
			ds_pid_exit();
			goto fail;
		}
		ret = ds_port_selftest();
		if (ret) {
			pr_err("promotion: PID/IPC subsystem selftest failed: %d\n", ret);
			ds_ipc_backend_exit();
			ds_ipc_flush();
			ds_pid_exit();
			goto fail;
		}
		ds_l1_backends_ready = true;
	}
	/* Pins the module itself on success and undoes that on failure. */
	ret = ds_hooks_install();
	if (ret) {
		pr_err("promotion: namespace hook activation failed: %d\n", ret);
		ds_ipc_backend_exit();
		ds_ipc_flush();
		ds_pid_exit();
		ds_l1_backends_ready = false;
		goto fail;
	}
	ds_activation = DS_ACT_ACTIVE;
#ifdef DS_USERNS_LIVE
	hardware_preflight_only = false;
#endif
	pr_info("L0 standby promoted to L1 in place; experimental namespace hooks active; module stays pinned until reboot\n");
	return 0;

fail:
	ds_activation = DS_ACT_FAILED;
	return ret;
}

static int ds_promote(void)
{
	int ret;

	mutex_lock(&ds_activation_lock);
	/* Held across the whole callback: delete_module() sees a non-zero
	 * refcount and refuses with -EBUSY, and a module that is already going
	 * away is not promoted. */
	if (!try_module_get(THIS_MODULE)) {
		mutex_unlock(&ds_activation_lock);
		return -ENODEV;
	}
	ret = ds_promote_locked();
	module_put(THIS_MODULE);
	mutex_unlock(&ds_activation_lock);
	return ret;
}

static int activate_set(const char *value, const struct kernel_param *param)
{
	bool want = true;
	int ret;

	(void)param;
	if (value) {
		ret = kstrtobool(value, &want);
		if (ret)
			return ret;
	}
	/* Command line at insmod time: keep the traditional init path. */
	if (!READ_ONCE(ds_module_ready)) {
		activate = want;
		return 0;
	}
	if (!capable(CAP_SYS_MODULE))
		return -EPERM;
	if (!want)
		return -EPERM;		/* an active module is pinned until reboot */
	return ds_promote();
}

static int activate_get(char *buffer, const struct kernel_param *param)
{
	const char *state = "standby";

	(void)param;
	switch (READ_ONCE(ds_activation)) {
	case DS_ACT_ACTIVE:
		state = "active";
		break;
	case DS_ACT_FAILED:
		state = "failed";
		break;
	default:
		break;
	}
	return scnprintf(buffer, PAGE_SIZE, "%s\n", state);
}

static const struct kernel_param_ops activate_ops = {
	.flags = KERNEL_PARAM_OPS_FL_NOARG,
	.set = activate_set,
	.get = activate_get,
};
module_param_cb(activate, &activate_ops, NULL, 0600);
MODULE_PARM_DESC(activate,
	"L0->L1 in-place promotion: 'standby' (nothing patched, rmmod-safe), 'active' (hooks installed, pinned), 'failed' (promotion rolled back); write 1 to install hooks without a second KallRecon scan");

static int live_count_get(char *buffer, const struct kernel_param *param)
{
	return scnprintf(buffer, PAGE_SIZE, "%d\n",
			 atomic_read((const atomic_t *)param->arg));
}

static const struct kernel_param_ops live_count_ops = {
	.get = live_count_get,
};
module_param_cb(pid_live, &live_count_ops, &ds_pid_live, 0400);
module_param_cb(ipc_live, &live_count_ops, &ds_ipc_live, 0400);
module_param_cb(ipc_tasks, &live_count_ops, &ds_ipc_task_live, 0400);
bool ds_pid_ref_trace;
module_param_named(pid_ref_trace, ds_pid_ref_trace, bool, 0400);
MODULE_PARM_DESC(pid_ref_trace,
	"Log PID namespace reference transitions for supervised diagnostics");
#ifdef DS_USERNS_LIVE
static bool userns_device_test;
module_param(userns_device_test, bool, 0400);
MODULE_PARM_DESC(userns_device_test, "Explicit opt-in for the tested 6.18.21 Android 17 user namespace build");
bool ds_userns_trace;
module_param_named(userns_trace, ds_userns_trace, bool, 0400);
MODULE_PARM_DESC(userns_trace, "Log mount namespace lifecycle for supervised device diagnostics");
extern int ds_userns_trace_pid_set(const char *, const struct kernel_param *);
extern int ds_userns_trace_pid_get(char *, const struct kernel_param *);
static const struct kernel_param_ops ds_userns_trace_pid_ops = {
	.set = ds_userns_trace_pid_set,
	.get = ds_userns_trace_pid_get,
};
module_param_cb(userns_trace_pid, &ds_userns_trace_pid_ops, NULL, 0600);
MODULE_PARM_DESC(userns_trace_pid, "Host PID whose mount namespace lifecycle should be traced (0 disables)");
static int userns_live_get(char *buffer, const struct kernel_param *param)
{
	return scnprintf(buffer, PAGE_SIZE, "%d\n", ds_userns_core_live());
}
static const struct kernel_param_ops userns_live_ops = { .get = userns_live_get };
module_param_cb(userns_live, &userns_live_ops, NULL, 0400);
#endif

#ifndef DS_GKI_ANDROID
static bool ds_is_supported_o1_release(const char *release)
{
	return !strcmp(release,
		"6.18.21-android17-5-g284297031c53-abogki553682993-4k") ||
	       !strcmp(release,
		"6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k");
}
#endif

/* Symbols exported by the released droid_lkm PID/IPC provider.  Either one
 * being resolvable through kallsyms means that module is resident: both
 * builds install the same PID/IPC namespace entry points and syscall slots,
 * so a second backend must never be loaded on top of it.
 */
static const char *const ds_droid_lkm_symbols[] = {
	"droid_lkm_ns_kind_register",
	"droid_lkm_ns_kind_unregister",
	"droid_lkm",
};

static bool ds_droid_lkm_resident(void)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(ds_droid_lkm_symbols); i++) {
		if (kallsyms_name_to_addr(ds_droid_lkm_symbols[i])) {
			pr_info("competing backend symbol present: %s\n",
				ds_droid_lkm_symbols[i]);
			return true;
		}
	}
	return false;
}

static int __init ds_port_init(void)
{
	/* TCG discovery can exceed five seconds under host CPU contention. */
	struct kallrecon_hint hint = { .timeout_ms = 15000 };
#ifndef DS_GKI_ANDROID
	bool vm = of_machine_is_compatible("linux,dummy-virt");
	bool o1_kernel = ds_is_supported_o1_release(utsname()->release);
	bool canoe_kernel = !strcmp(utsname()->release,
		"6.12.69-android16-6-g242e1a07f878-ab15865446-4k");
	bool device_kernel = canoe_kernel || o1_kernel;
	bool device = (canoe_kernel && of_machine_is_compatible("qcom,canoe")) || o1_kernel;
#endif
	int ret;

#ifdef DS_USERNS_LIVE
	/* Live credential and VFS hooks are opt-in and restricted to the two
	 * exact Android 17 release strings audited for the O1 devices. */
	if (!vm && (!device || !userns_device_test))
		return -EOPNOTSUPP;
#endif

#ifdef DS_GKI_ANDROID
	if (!ds_gki_target_supported()) {
		pr_err("requires matching " DS_GKI_ANDROID "-" DS_GKI_VERSION " with gki=1 or the build VM\n");
		return -EOPNOTSUPP;
	}
#else
	if (strncmp(utsname()->release, "6.12.", 5) &&
	    !ds_is_supported_o1_release(utsname()->release))
		return -EOPNOTSUPP;
	if ((!device_kernel && (!vm || strcmp(utsname()->release,
		"6.12.76-4k-gae4e2f4f997e-dirty"))) || (!vm && !device)) {
		pr_err("this build supports only the recorded canoe device and QEMU kernels\n");
		return -EOPNOTSUPP;
	}
#endif
	ret = kallrecon_supply(&hint);
	if (ret)
		return ret;
	find_kallsyms_base();
	if (kallrecon_fail_reason() != KALLRECON_OK || !klnum_val)
		return -ENODATA;
	if (ds_droid_lkm_resident()) {
		pr_err("droid_lkm is resident; refusing to install a second namespace backend\n");
		return -EBUSY;
	}
	if (kallsyms_name_to_addr("pidns_operations") ||
	    kallsyms_name_to_addr("ipcns_operations")) {
		pr_err("this prototype requires native PID/IPC namespaces to be absent\n");
		return -EOPNOTSUPP;
	}
	ret = ds_hooks_prepare();
	if (ret)
		return ret;
#ifdef DS_USERNS_LIVE
	ret = ds_userns_core_init();
	if (ret)
		return ret;
	ret = ds_userns_uts_init();
	if (ret) {
		pr_err("userns UTS initialization: %d\n", ret);
		goto fail_userns_core;
	}
	ret = ds_userns_proc_prepare();
	if (ret) {
		pr_err("userns proc preparation: %d\n", ret);
		goto fail_userns_core;
	}
	/* On hardware, activate=0 is a collision-free hook and ABI preflight.
	 * The currently installed PID/IPC provider may already own mqueuefs and
	 * its sysctl roots, so do not initialize a second live backend here. */
	if (userns_device_test && !activate) {
		ret = ds_userns_fuse_ref_preflight();
		if (ret)
			goto fail_userns_proc;
		ret = ds_userns_reboot_kprobe_preflight();
		if (ret)
			goto fail_userns_proc;
		hardware_preflight_only = true;
		ds_module_ready = true;
		pr_info("hardware preflight passed; no kernel entries or namespaces activated; L0 standby: write 1 to /sys/module/droidspaces_ns/parameters/activate to promote in place\n");
		return 0;
	}
#endif
	ret = ds_pid_init();
	if (ret) {
		pr_err("PID namespace subsystem initialization failed: %d\n", ret);
#ifdef DS_USERNS_LIVE
		goto fail_userns_proc;
#else
		return ret;
#endif
	}
	ret = ds_ipc_backend_init();
	if (ret) {
		pr_err("IPC namespace subsystem initialization failed: %d\n", ret);
		ds_pid_exit();
#ifdef DS_USERNS_LIVE
		goto fail_userns_proc;
#else
		return ret;
#endif
	}
	ret = ds_port_selftest();
	if (ret) {
		pr_err("PID/IPC subsystem selftest failed: %d\n", ret);
		ds_ipc_backend_exit();
		ds_ipc_flush();
		ds_pid_exit();
#ifdef DS_USERNS_LIVE
		goto fail_userns_proc;
#else
		return ret;
#endif
	}
	ds_l1_backends_ready = true;
	if (activate) {
		pr_info("activation requested after PID/IPC selftests\n");
		ret = ds_hooks_install();
		if (ret) {
			pr_err("namespace hook activation failed: %d\n", ret);
			ds_ipc_backend_exit();
			ds_ipc_flush();
			ds_pid_exit();
#ifdef DS_USERNS_LIVE
			goto fail_userns_proc;
#else
			return ret;
#endif
		}
		ds_activation = DS_ACT_ACTIVE;
		ds_module_ready = true;
		pr_info("experimental namespace hooks active; module stays pinned until reboot\n");
	} else {
		ds_module_ready = true;
		pr_info("namespace core selftests passed; syscall hooks are not installed\n");
	}
	return 0;
#ifdef DS_USERNS_LIVE
fail_userns_proc:
	ds_userns_proc_cleanup();
fail_userns_core:
	ds_userns_core_drain();
	ds_userns_core_exit();
	return ret;
#endif
}

static void __exit ds_port_exit(void)
{
#ifdef DS_USERNS_LIVE
	if (hardware_preflight_only) {
		ds_userns_proc_cleanup();
		ds_userns_core_drain();
		ds_userns_core_exit();
		pr_info("hardware preflight module unloaded cleanly\n");
		return;
	}
#endif
	/* A promotion that rolled back already tore the backends down. */
	if (ds_l1_backends_ready) {
		ds_ipc_backend_exit();
		ds_ipc_flush();
		ds_pid_exit();
	}
#ifdef DS_USERNS_LIVE
	ds_userns_proc_cleanup();
	ds_userns_core_drain();
	ds_userns_core_exit();
#endif
	pr_info("unloaded\n");
}

module_init(ds_port_init);
module_exit(ds_port_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Experimental PID/IPC namespace port with target-specific hooks");
