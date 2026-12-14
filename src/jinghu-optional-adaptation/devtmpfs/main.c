// SPDX-License-Identifier: GPL-2.0-only
#define pr_fmt(fmt) "droidspaces_devtmpfs: " fmt
#include <linux/module.h>
#include <linux/utsname.h>
#include <linux/slab.h>
#include <linux/kobject.h>
#include "core.h"
#include "hint.h"
#include "port.h"
#include "symbols.h"

struct kset *devices_kset;
static bool watch_devices = true;
module_param(watch_devices, bool, 0400);
MODULE_PARM_DESC(watch_devices, "0 snapshots initial nodes only; both modes remain pinned until reboot");
static bool device_test;
module_param(device_test, bool, 0400);
MODULE_PARM_DESC(device_test, "Legacy no-op parameter; compatibility uses the exact kernel release only");
static DEFINE_MUTEX(nodes_lock);
static LIST_HEAD(changing_devices);
struct changing_device {
	struct list_head link;
	struct device *dev;
};
static bool ready;
static unsigned int errors;
module_param(ready, bool, 0400);
module_param(errors, uint, 0400);
MODULE_PARM_DESC(ready, "Existing devices populated and device lifecycle hooks active");
MODULE_PARM_DESC(errors, "Device node update errors, excluding existing or removed nodes");

static bool ds_supported_kernel(void)
{
	const char *release = utsname()->release;

	return !strcmp(release,
		"6.18.21-android17-5-g284297031c53-abogki553682993-4k") ||
	       !strcmp(release,
		"6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k");
}

static void update_node(struct device *dev, bool create)
{
	int ret;
	struct changing_device *changing;
	if (create)
		list_for_each_entry(changing, &changing_devices, link)
			if (changing->dev == dev)
				return;
	if (!MAJOR(dev->devt))
		return;
	ret = create ? ds_devtmpfs_create_node(dev) : ds_devtmpfs_delete_node(dev);
	if (ret && ret != -EEXIST && ret != -ENOENT) {
		errors++;
		pr_err("%s %s: %d\n", create ? "create" : "remove", dev_name(dev), ret);
	}
}

int __nocfi noinline __attribute__((target("branch-protection=bti")))
ds_device_add(struct device *dev)
{
	struct changing_device changing = { .dev = dev };
	int ret;
	/* Snapshot enumeration must not publish a partially registered device. */
	mutex_lock(&nodes_lock);
	list_add(&changing.link, &changing_devices);
	mutex_unlock(&nodes_lock);
	ret = ds_device_add_original(dev);
	mutex_lock(&nodes_lock);
	list_del(&changing.link);
	if (!ret && device_is_registered(dev))
		update_node(dev, true);
	mutex_unlock(&nodes_lock);
	return ret;
}

void __nocfi noinline __attribute__((target("branch-protection=bti")))
ds_device_del(struct device *dev)
{
	struct changing_device changing = { .dev = dev };
	mutex_lock(&nodes_lock);
	list_add(&changing.link, &changing_devices);
	update_node(dev, false);
	mutex_unlock(&nodes_lock);
	/* Driver teardown can recursively unregister children; do not hold our lock. */
	ds_device_del_original(dev);
	mutex_lock(&nodes_lock);
	list_del(&changing.link);
	mutex_unlock(&nodes_lock);
}

struct existing_device {
	struct list_head link;
	struct device *dev;
};

static int populate_existing(void)
{
	LIST_HEAD(snapshot);
	struct existing_device *item, *next;
	struct kobject *obj;
	int ret = 0;

	spin_lock(&devices_kset->list_lock);
	list_for_each_entry(obj, &devices_kset->list, entry) {
		struct device *dev = container_of(obj, struct device, kobj);
		if (!MAJOR(dev->devt))
			continue;
		item = kmalloc(sizeof(*item), GFP_ATOMIC);
		if (!item) { ret = -ENOMEM; break; }
		item->dev = get_device(dev);
		list_add_tail(&item->link, &snapshot);
	}
	spin_unlock(&devices_kset->list_lock);
	list_for_each_entry_safe(item, next, &snapshot, link) {
		mutex_lock(&nodes_lock);
		if (device_is_registered(item->dev))
			update_node(item->dev, true);
		mutex_unlock(&nodes_lock);
		put_device(item->dev);
		list_del(&item->link);
		kfree(item);
	}
	return ret;
}

static int __init ds_init(void)
{
	struct file_system_type *existing;
	int ret;

	if (!ds_supported_kernel())
		return -EOPNOTSUPP;
	ret = ds_hooks_prepare();
	if (ret) return ret;
	ret = ds_resolve_vfs_symbols();
	if (ret) { ds_hooks_exit(); return ret; }
	existing = get_fs_type("devtmpfs");
	if (existing) { put_filesystem(existing); ds_hooks_exit(); return -EEXIST; }
	ret = ds_devtmpfs_start();
	if (ret) { ds_hooks_exit(); return ret; }
	/* Every published mount shares a module-owned filesystem type.  Keep the
	 * module alive for that complete lifetime, including snapshot-only mode.
	 * There is intentionally no module_exit: ordinary rmmod must be refused. */
	__module_get(THIS_MODULE);
	if (watch_devices) {
		ret = ds_hooks_install();
		if (ret) {
			/* A failed rollback can leave a reachable wrapper. Keep its
			 * code, worker and filesystem alive even on partial install. */
			errors++;
			pr_err("lifecycle hooks incomplete: %d; retained until reboot\n", ret);
		}
	}
	/* Hooks are permanent; initialization failures after this point stay visible. */
	ret = populate_existing();
	if (ret) { errors++; pr_err("initial device enumeration failed: %d\n", ret); }
	ready = !ret && !errors;
	pr_info("ready=%u errors=%u watch_devices=%u\n", ready, errors, watch_devices);
	return 0;
}

module_init(ds_init);
MODULE_LICENSE("GPL");
MODULE_IMPORT_NS("ANDROID_GKI_VFS_internal_I_am_really_a_filesystem_and_am_NOT_a_driver");
MODULE_AUTHOR("Shikochin");
MODULE_VERSION("1.0.2");
MODULE_DESCRIPTION("Late devtmpfs for two exact Android 17 6.18.21 releases; no model gate, permanent until reboot");
