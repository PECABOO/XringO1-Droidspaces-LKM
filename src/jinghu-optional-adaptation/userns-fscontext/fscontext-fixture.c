// SPDX-License-Identifier: GPL-2.0-only
/* VM-only lifetime fixture. It registers no filesystem and cannot mount. */
#include <linux/module.h>
#include <linux/cred.h>
#include <linux/fs_struct.h>
#include <linux/fs_context.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/user_namespace.h>
#include "fscontext.h"
#include "fscontext-uapi.h"

struct fixture_private { unsigned long flags; };
struct fixture_handle { struct mutex lock; struct fs_context *fc; };
static atomic_t private_live = ATOMIC_INIT(0);

static void fixture_free(struct fs_context *fc)
{
    if (fc->fs_private) {
        atomic_dec(&private_live);
        kfree(fc->fs_private);
        fc->fs_private = NULL;
    }
}

static int fixture_dup(struct fs_context *fc, struct fs_context *source)
{
    struct fixture_private *p = source->fs_private;
    fc->fs_private = kmemdup(p, sizeof(*p), GFP_KERNEL);
    if (!fc->fs_private) return -ENOMEM;
    atomic_inc(&private_live);
    /* Exercise native err_fc with an initialized private allocation. */
    return p->flags & DS_FSC_FAIL_DUP ? -ENOMEM : 0;
}

static int fixture_get_tree(struct fs_context *fc)
{
    return -EOPNOTSUPP;
}

static const struct fs_context_operations fixture_ops = {
    .free = fixture_free, .dup = fixture_dup, .get_tree = fixture_get_tree,
};
static const struct fs_context_operations nodup_ops = {
    .free = fixture_free, .get_tree = fixture_get_tree,
};

static int fixture_init_context(struct fs_context *fc)
{
    struct fixture_private *p;
    unsigned long flags = fc->sb_flags;
    if (flags & DS_FSC_FAIL_INIT) return -EIO;
    p = kzalloc(sizeof(*p), GFP_KERNEL);
    if (!p) return -ENOMEM;
    p->flags = flags;
    fc->fs_private = p;
    atomic_inc(&private_live);
    fc->ops = flags & DS_FSC_NO_DUP ? &nodup_ops : &fixture_ops;
    return 0;
}

static struct dentry *fixture_legacy_mount(struct file_system_type *type,
        int flags, const char *name, void *data)
{
    return ERR_PTR(-EOPNOTSUPP);
}

static struct file_system_type fixture_type = {
    .owner = THIS_MODULE, .name = "ds-vm-fscontext",
    .init_fs_context = fixture_init_context,
};
static struct file_system_type legacy_type = {
    .owner = THIS_MODULE, .name = "ds-vm-legacy-context", .mount = fixture_legacy_mount,
};

bool ds_fsc_fixture_type(const struct file_system_type *type)
{
    return type == &fixture_type || type == &legacy_type;
}

static int fixture_open(struct inode *inode, struct file *file)
{
    struct fixture_handle *h = kzalloc(sizeof(*h), GFP_KERNEL);
    if (!h) return -ENOMEM;
    mutex_init(&h->lock);
    file->private_data = h;
    return 0;
}

static int fixture_release(struct inode *inode, struct file *file)
{
    struct fixture_handle *h = file->private_data;
    if (h->fc) ds_fsc_put_fs_context(h->fc);
    kfree(h);
    return 0;
}

static long fixture_ioctl_locked(struct fixture_handle *h, unsigned int cmd, unsigned long arg)
{
    struct fs_context *fc;
    struct path root;
    struct ds_fsc_info info;
    unsigned int purpose = arg & 3;
    if (!ns_capable(current_user_ns(), CAP_SYS_ADMIN)) return -EPERM;
    switch (cmd) {
    case DS_FSC_CREATE:
        if (h->fc) return -EBUSY;
        if (arg & ~(3UL | DS_FSC_FAIL_INIT | DS_FSC_FAIL_DUP | DS_FSC_NO_DUP |
                    DS_FSC_LOG | DS_FSC_LEGACY) || purpose > DS_FSC_RECONFIGURE)
            return -EINVAL;
        get_fs_root(current->fs, &root);
        if (!purpose)
            fc = ds_fsc_fs_context_for_mount(arg & DS_FSC_LEGACY ? &legacy_type : &fixture_type, arg);
        else
            fc = ds_fsc_alloc_fs_context(&fixture_type, root.dentry, arg, 0,
                purpose == DS_FSC_SUBMOUNT ? FS_CONTEXT_FOR_SUBMOUNT : FS_CONTEXT_FOR_RECONFIGURE);
        path_put(&root);
        if (IS_ERR(fc)) return PTR_ERR(fc);
        if (arg & DS_FSC_LOG) {
            fc->log.log = kzalloc(sizeof(*fc->log.log), GFP_KERNEL);
            if (!fc->log.log) { ds_fsc_put_fs_context(fc); return -ENOMEM; }
            refcount_set(&fc->log.log->usage, 1);
            fc->log.log->buffer[0] = kstrdup("VM ownership lifetime fixture", GFP_KERNEL);
            if (!fc->log.log->buffer[0]) { ds_fsc_put_fs_context(fc); return -ENOMEM; }
            fc->log.log->need_free = 1;
        }
        h->fc = fc;
        return 0;
    case DS_FSC_DUP:
        if (!h->fc) return -ENODATA;
        /* CALLER-guarded hooks bypass module-originated calls. Fixture
         * objects must use the USER_NS implementation explicitly. */
        fc = ds_fsc_vfs_dup_fs_context(h->fc);
        if (IS_ERR(fc)) return PTR_ERR(fc);
        ds_fsc_put_fs_context(h->fc);
        h->fc = fc;
        return 0;
    case DS_FSC_GET_TREE:
        if (!h->fc) return -ENODATA;
        return h->fc->ops->get_tree(h->fc);
    case DS_FSC_INFO:
        if (!h->fc) return -ENODATA;
        fc = h->fc;
        info = (struct ds_fsc_info){
            .owner_is_current = fc->user_ns == current_user_ns(),
            .owner_is_initial = fc->user_ns == &init_user_ns,
            .cred_is_current = fc->cred == current_cred(), .purpose = fc->purpose,
            .log_refs = fc->log.log ? refcount_read(&fc->log.log->usage) : 0,
            .private_valid = fc->fs_private != NULL,
        };
        return copy_to_user((void __user *)arg, &info, sizeof(info)) ? -EFAULT : 0;
    case DS_FSC_REAL: {
        struct file_system_type *type = get_fs_type("tmpfs");
        if (!type) return -ENODEV;
        fc = fs_context_for_mount(type, 0);
        put_filesystem(type);
        if (IS_ERR(fc)) return PTR_ERR(fc);
        ds_fsc_put_fs_context(fc);
        return 0;
    }
    default:
        return -ENOTTY;
    }
}

static long fixture_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    struct fixture_handle *h = file->private_data;
    long ret;
    mutex_lock(&h->lock);
    ret = fixture_ioctl_locked(h, cmd, arg);
    mutex_unlock(&h->lock);
    return ret;
}

static ssize_t fixture_read(struct file *file, char __user *buffer, size_t len, loff_t *off)
{
    char state[64];
    int size = scnprintf(state, sizeof(state), "private=%d\n", atomic_read(&private_live));
    return simple_read_from_buffer(buffer, len, off, state, size);
}

static const struct proc_ops fixture_proc_ops = {
    .proc_open = fixture_open, .proc_release = fixture_release,
    .proc_ioctl = fixture_ioctl, .proc_read = fixture_read,
};

int ds_fsc_fixture_init(void)
{
    return proc_create("ds_userns_fscontext", 0666, NULL, &fixture_proc_ops) ? 0 : -ENOMEM;
}
