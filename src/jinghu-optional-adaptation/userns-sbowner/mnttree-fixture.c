// SPDX-License-Identifier: GPL-2.0-only
/* Real native copied mount trees, never installed into a task. */
#include <linux/cred.h>
#include <linux/completion.h>
#include <linux/fs_struct.h>
#include <linux/file.h>
#include <linux/fdtable.h>
#include <linux/namei.h>
#include <linux/rwsem.h>
#include <linux/mnt_namespace.h>
#include <linux/mutex.h>
#include <linux/nstree.h>
#include <linux/nsfs.h>
#include <linux/proc_fs.h>
#include <linux/proc_ns.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/user_namespace.h>
#include "fs/pnode.h"
#include "fs/internal.h"
#include "core.h"
#include "mnttree.h"
#include "mnttree-uapi.h"

extern struct rw_semaphore namespace_sem;

struct mtt_handle {
    struct mutex lock;
    struct mnt_namespace *ns;
    struct fs_struct *fs;
    unsigned active, passive;
    unsigned anon_target;
};

static DEFINE_MUTEX(copy_lock);
static struct task_struct *fail_task;
static DEFINE_MUTEX(query_lock);
static DECLARE_COMPLETION(query_started);
static DECLARE_COMPLETION(query_resume);
static struct mnt_namespace *query_ns;
static unsigned query_kind;
static atomic_t query_state = ATOMIC_INIT(0);

/* Test-only pause after the syscall acquires its OWN passive reference. No
 * extra reference hides a missing final put. The VM suite serializes arms. */
void ds_mtt_query_pause(struct mnt_namespace *ns, unsigned kind)
{
    if (atomic_read_acquire(&query_state) != 1 ||
        READ_ONCE(query_ns) != ns || READ_ONCE(query_kind) != kind ||
        atomic_cmpxchg(&query_state, 1, 2) != 1) return;
    complete(&query_started);
    if (!wait_for_completion_timeout(&query_resume, 5 * HZ))
        pr_err("MNTTREE_QUERY_PAUSE_TIMEOUT\n");
    WRITE_ONCE(query_ns, NULL);
    atomic_set(&query_state, 0);
}

bool ds_mtt_fail_after_copy(void) { return READ_ONCE(fail_task) == current; }

bool ds_mtt_symbols_ready(void)
{
    static const char *const names[] = {
        "namespace_sem", "unmounted", "ex_mountpoints", "emptied_ns", "notify_list",
        "notify_mnt_list", "mount_lock", "copy_tree", "umount_tree",
        "__arm64_sys_statmount", "__arm64_sys_listmount", "__do_loopback", "dissolve_on_fput",
    };
    unsigned i;
    for (i = 0; i < ARRAY_SIZE(names); ++i)
        if (!kallrecon_klp(names[i])) { pr_err("mnttree missing host symbol: %s\n", names[i]); return false; }
    return true;
}

static void mtt_ns_put(struct ns_common *ns) { ds_mtt_put_mnt_ns(to_mnt_ns(ns)); }
static int mtt_ns_install(struct nsset *set, struct ns_common *ns) { return -EOPNOTSUPP; }
static struct user_namespace *mtt_ns_owner(struct ns_common *ns) { return to_mnt_ns(ns)->user_ns; }
const struct proc_ns_operations ds_mtt_operations = {
    .name = "mnt", .put = mtt_ns_put, .install = mtt_ns_install, .owner = mtt_ns_owner,
};

static void active_put(struct mtt_handle *h)
{
    struct mnt_namespace *ns = h->ns;
    if (!--h->active && h->fs) { free_fs_struct(h->fs); h->fs = NULL; }
    if (!h->active && !h->passive) h->ns = NULL;
    ds_mtt_put_mnt_ns(ns);
}

static int mtt_open(struct inode *inode, struct file *file)
{
    struct mtt_handle *h = kzalloc(sizeof(*h), GFP_KERNEL);
    if (!h) return -ENOMEM;
    mutex_init(&h->lock); file->private_data = h;
    return 0;
}

static int mtt_release(struct inode *inode, struct file *file)
{
    struct mtt_handle *h = file->private_data;
    while (h->active) active_put(h);
    while (h->passive) { --h->passive; ds_mtt_passive_put(h->ns); }
    kfree(h);
    return 0;
}

static long mtt_copy(struct mtt_handle *h, unsigned command, unsigned long arg)
{
    struct user_namespace *owner = current_user_ns();
    struct mnt_namespace *ns;
    unsigned long quota = 0;
    if (h->ns) return -EBUSY;
    if (arg & ~DS_MTT_SAME_OWNER) return -EINVAL;
    if (arg & DS_MTT_SAME_OWNER) owner = current->nsproxy->mnt_ns->user_ns;
    if (command == DS_MTT_QUOTA_PROBE && owner == &init_user_ns) return -EOPNOTSUPP;
    h->fs = copy_fs_struct(current->fs);
    if (!h->fs) return -ENOMEM;
    mutex_lock(&copy_lock);
    if (command == DS_MTT_QUOTA_PROBE) {
        quota = READ_ONCE(owner->ucount_max[UCOUNT_MNT_NAMESPACES]);
        WRITE_ONCE(owner->ucount_max[UCOUNT_MNT_NAMESPACES], 0);
    }
    if (command == DS_MTT_FAIL_COPY) WRITE_ONCE(fail_task, current);
    ns = ds_mtt_copy_mnt_ns(CLONE_NEWNS, current->nsproxy->mnt_ns, owner, h->fs);
    WRITE_ONCE(fail_task, NULL);
    if (command == DS_MTT_QUOTA_PROBE) WRITE_ONCE(owner->ucount_max[UCOUNT_MNT_NAMESPACES], quota);
    mutex_unlock(&copy_lock);
    if (IS_ERR(ns)) { free_fs_struct(h->fs); h->fs = NULL; return PTR_ERR(ns); }
    h->ns = ns; h->active = 1;
    return 0;
}


static long mtt_anon_copy(struct mtt_handle *h, const char __user *filename)
{
    struct path path __free(path_put) = {};
    struct file *file;
    struct mnt_namespace *ns;
    int ret;

    if (h->ns) return -EBUSY;
    ret = user_path_at(AT_FDCWD, filename, LOOKUP_FOLLOW | LOOKUP_AUTOMOUNT, &path);
    if (ret) return ret;
    file = ds_mtt_open_detached_copy(&path, true);
    if (IS_ERR(file)) return PTR_ERR(file);
    ret = get_unused_fd_flags(O_CLOEXEC);
    if (ret < 0) { fput(file); return ret; }
    ns = real_mount(file->f_path.mnt)->mnt_ns;
    if (!ns || ns->ns.ops != &ds_mtt_operations) {
        put_unused_fd(ret); fput(file); return -EINVAL;
    }
    refcount_inc(&ns->passive);
    h->ns = ns;
    h->passive = 1;
    h->anon_target = ds_mtt_anon_dissolutions() + 1;
    fd_install(ret, file);
    return ret;
}

static long mtt_anon_info_fd(struct ds_mtt_anon_info __user *request)
{
    struct ds_mtt_anon_info info_request;
    struct file *file;
    struct mnt_namespace *ns;
    struct ds_mtt_info info = {};
    struct rb_node *node;

    if (copy_from_user(&info_request, request, sizeof(info_request))) return -EFAULT;
    /* Detached mount descriptors are O_PATH, and fget() explicitly filters
     * FMODE_PATH. fget_raw() pins the descriptor for this read-only inspection. */
    file = fget_raw(info_request.fd);
    if (!file) return -EBADF;
    if (!(file->f_mode & FMODE_NEED_UNMOUNT)) { fput(file); return -EINVAL; }
    ns = real_mount(file->f_path.mnt)->mnt_ns;
    if (!ns || ns->ns.ops != &ds_mtt_operations || !is_anon_ns(ns)) {
        fput(file); return -EINVAL;
    }
    down_read(&namespace_sem);
    info.active_refs = ns_ref_read(ns);
    info.passive_refs = refcount_read(&ns->passive);
    info.owner_is_current = ns->user_ns == current_user_ns();
    info.owner_is_initial = ns->user_ns == &init_user_ns;
    info.owner_uid = from_kuid_munged(current_user_ns(), ns->user_ns->owner);
    info.root_mount_id = ns->root->mnt_id_unique;
    info.nr_mounts = ns->nr_mounts;
    info.tree_published = ns_tree_active(ns);
    info.root_device = ns->root->mnt.mnt_sb->s_dev;
    info.sb_owner_is_current = ns->root->mnt.mnt_sb->s_user_ns == current_user_ns();
    info.sb_owner_is_initial = ns->root->mnt.mnt_sb->s_user_ns == &init_user_ns;
    info.sb_owner_uid = from_kuid_munged(current_user_ns(), ns->root->mnt.mnt_sb->s_user_ns->owner);
    info.path_refs_in_tree = real_mount(file->f_path.mnt)->mnt_ns == ns;
    for (node = rb_first(&ns->mounts); node; node = rb_next(node)) {
        struct mount *mnt = rb_entry(node, struct mount, mnt_node);
        if (mnt->mnt.mnt_flags & MNT_LOCKED) ++info.locked_mounts;
        if (mnt->mnt.mnt_flags & MNT_LOCK_ATIME) ++info.atime_locked_mounts;
        if (IS_MNT_SHARED(mnt)) ++info.shared_mounts;
        if (IS_MNT_SLAVE(mnt)) ++info.slave_mounts;
    }
    up_read(&namespace_sem);
    fput(file);
    info_request.info = info;
    return copy_to_user(request, &info_request, sizeof(info_request)) ? -EFAULT : 0;
}

static long mtt_locked_ioctl(struct mtt_handle *h, unsigned command, unsigned long arg)
{
    struct mnt_namespace *ns = h->ns;
    struct ds_mtt_info info = {};
    switch (command) {
    case DS_MTT_ANON_COPY:
        return mtt_anon_copy(h, (const char __user *)arg);
    case DS_MTT_ANON_INFO_FD:
        return mtt_anon_info_fd((struct ds_mtt_anon_info __user *)arg);
    case DS_MTT_ANON_WAIT:
        return ds_mtt_anon_wait(h->anon_target);
    case DS_MTT_COPY: case DS_MTT_FAIL_COPY: case DS_MTT_QUOTA_PROBE:
        return mtt_copy(h, command, arg);
    case DS_MTT_INFO: {
        struct rb_node *node;
        if (!ns) return -ENODATA;
        info.active_refs = ns_ref_read(ns); info.passive_refs = refcount_read(&ns->passive);
        info.owner_is_current = ns->user_ns == current_user_ns();
        info.owner_is_initial = ns->user_ns == &init_user_ns;
        info.owner_uid = from_kuid_munged(current_user_ns(), ns->user_ns->owner);
        /* ID/tree storage is reused by the RCU callback after active death. */
        if (info.active_refs) {
            info.namespace_id = ns->ns.ns_id;
            info.tree_published = ns_tree_active(ns);
        }
        /* topology is immutable while this fixture owns an active reference;
         * use the same host semaphore as native query/unmount code. */
        extern struct rw_semaphore namespace_sem;
        down_read(&namespace_sem);
        info.nr_mounts = ns->nr_mounts;
        if (info.active_refs && h->active) {
            info.root_mount_id = ns->root->mnt_id_unique;
            info.root_device = h->fs->root.mnt->mnt_sb->s_dev;
            info.pwd_device = h->fs->pwd.mnt->mnt_sb->s_dev;
            info.path_refs_in_tree = real_mount(h->fs->root.mnt)->mnt_ns == ns &&
                                     real_mount(h->fs->pwd.mnt)->mnt_ns == ns;
        }
        for (node = rb_first(&ns->mounts); node; node = rb_next(node)) {
            struct mount *mnt = rb_entry(node, struct mount, mnt_node);
            if (mnt->mnt.mnt_flags & MNT_LOCKED) ++info.locked_mounts;
            if (mnt->mnt.mnt_flags & MNT_LOCK_ATIME) ++info.atime_locked_mounts;
            if (IS_MNT_SHARED(mnt)) ++info.shared_mounts;
            if (IS_MNT_SLAVE(mnt)) ++info.slave_mounts;
        }
        up_read(&namespace_sem);
        return copy_to_user((void __user *)arg, &info, sizeof(info)) ? -EFAULT : 0;
    }
    case DS_MTT_PASSIVE_GET:
        if (!ns) return -ENODATA;
        refcount_inc(&ns->passive); ++h->passive; return 0;
    case DS_MTT_PASSIVE_PUT:
        if (!h->passive) return -EINVAL;
        --h->passive;
        if (!h->active && !h->passive) h->ns = NULL;
        ds_mtt_passive_put(ns); return 0;
    case DS_MTT_ACTIVE_GET:
        if (!ns) return -ENODATA;
        if (!ns_ref_get(ns)) return -ESHUTDOWN;
        ++h->active; return 0;
    case DS_MTT_ACTIVE_PUT:
        if (!h->active) return -EINVAL;
        active_put(h); return 0;
    case DS_MTT_OPEN_NS:
        if (!ns) return -ENODATA;
        if (!ns_ref_get(ns)) return -ESHUTDOWN;
        return open_namespace(&ns->ns);
    case DS_MTT_QUERY_ARM:
        if (!ns || !h->active) return -ENODATA;
        if (arg != 1 && arg != 2) return -EINVAL;
        mutex_lock(&query_lock);
        if (atomic_read(&query_state)) { mutex_unlock(&query_lock); return -EBUSY; }
        reinit_completion(&query_started); reinit_completion(&query_resume);
        WRITE_ONCE(query_ns, ns); WRITE_ONCE(query_kind, arg); atomic_set_release(&query_state, 1);
        mutex_unlock(&query_lock); return 0;
    case DS_MTT_QUERY_WAIT:
        return wait_for_completion_timeout(&query_started, 3 * HZ) ? 0 : -ETIMEDOUT;
    case DS_MTT_QUERY_RESUME:
        if (atomic_read(&query_state) != 2) return -EINVAL;
        complete(&query_resume); return 0;
    default:
        return -ENOTTY;
    }
}

static long mtt_ioctl(struct file *file, unsigned command, unsigned long arg)
{
    struct mtt_handle *h = file->private_data;
    long ret;
    mutex_lock(&h->lock); ret = mtt_locked_ioctl(h, command, arg); mutex_unlock(&h->lock);
    return ret;
}

static ssize_t mtt_read(struct file *file, char __user *buffer, size_t length, loff_t *off)
{
    char state[64];
    int size = scnprintf(state, sizeof(state), "tree_objects=%d\n", ds_mtt_live());
    return simple_read_from_buffer(buffer, length, off, state, size);
}
static const struct proc_ops mtt_ops = {
    .proc_open = mtt_open, .proc_release = mtt_release,
    .proc_ioctl = mtt_ioctl, .proc_read = mtt_read,
};
int ds_mtt_fixture_init(void)
{
    return proc_create("ds_userns_mnttree", 0666, NULL, &mtt_ops) ? 0 : -ENOMEM;
}
