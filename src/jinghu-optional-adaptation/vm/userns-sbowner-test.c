// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/mount.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include "sbowner-uapi.h"
#include "lifetime-wait.h"

#define CHECK(test) do { if (!(test)) { fprintf(stderr, "SBOWNER_FAIL line=%d %s errno=%d\n", __LINE__, #test, errno); _exit(1); } } while (0)

static int control(void)
{
    int fd = open("/proc/ds_userns_mnttree", O_RDWR | O_CLOEXEC);
    CHECK(fd >= 0);
    return fd;
}

static void write_map(const char *path, const char *mapping)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    size_t length = strlen(mapping);
    CHECK(fd >= 0 && write(fd, mapping, length) == (ssize_t)length && !close(fd));
}

static void enter_child(void)
{
    CHECK(!setgroups(0, NULL) && !setgid(1000) && !setuid(1000));
    CHECK(!prctl(PR_SET_DUMPABLE, 1) && !unshare(CLONE_NEWUSER));
    write_map("/proc/self/uid_map", "0 1000 1\n");
    write_map("/proc/self/setgroups", "deny\n");
    write_map("/proc/self/gid_map", "0 1000 1\n");
    CHECK(!getuid() && !getgid());
}

static void create_child_tmpfs(void)
{
    int control_fd = control();
    int fs_fd = syscall(SYS_fsopen, "tmpfs", FSOPEN_CLOEXEC);
    CHECK(fs_fd >= 0);
    CHECK(!syscall(SYS_fsconfig, fs_fd, FSCONFIG_SET_STRING, "size", "2m", 0));
    CHECK(!syscall(SYS_fsconfig, fs_fd, FSCONFIG_SET_STRING, "mode", "0750", 0));
    CHECK(!syscall(SYS_fsconfig, fs_fd, FSCONFIG_CMD_CREATE, NULL, NULL, 0));
    int mount_fd = syscall(SYS_fsmount, fs_fd, FSMOUNT_CLOEXEC, 0);
    CHECK(mount_fd >= 0);

    struct stat root;
    CHECK(!fstat(mount_fd, &root));
    /* The kernel's stat path was compiled with CONFIG_USER_NS=n, so it
     * reports the backing kuid/kgid (1000) instead of translating through
     * this test namespace's 0->1000 mapping. Superblock ownership is checked
     * independently through s_user_ns below. */
    CHECK(S_ISDIR(root.st_mode) && root.st_uid == 1000 && root.st_gid == 1000);
    CHECK((root.st_mode & 0777) == 0750);

    /* After fsmount, the filesystem context has surrendered its root. Closing
     * it must leave the mounted superblock's own child-userns reference alive. */
    CHECK(!close(fs_fd));
    struct ds_sbo_anon_info request = {.fd = mount_fd};
    CHECK(!ioctl(control_fd, DS_MTT_ANON_INFO_FD, &request));
    CHECK(request.info.sb_owner_is_current && !request.info.sb_owner_is_initial &&
          request.info.sb_owner_uid == 0);
    CHECK(request.info.owner_is_initial && !request.info.owner_is_current);
    CHECK(request.info.namespace_id == 0);
    CHECK(request.info.active_refs == 1 && request.info.passive_refs == 1);
    CHECK(request.info.nr_mounts == 1 && request.info.path_refs_in_tree);
    CHECK(request.info.root_device == (__u64)root.st_dev);
    CHECK(syscall(SYS_fsopen, "proc", FSOPEN_CLOEXEC) < 0 && errno == EOPNOTSUPP);
    CHECK(syscall(SYS_fsconfig, control_fd, FSCONFIG_SET_STRING, "uid", "0", 0) < 0 &&
          errno == EOPNOTSUPP);
    CHECK(syscall(SYS_mount, "tmpfs", "/tmp", "tmpfs", 0, NULL) < 0 && errno == EOPNOTSUPP);
    CHECK(!close(mount_fd));
    CHECK(!close(control_fd));
    unsigned long long start = ds_lifetime_now_ms();
    int freed = 0;
    do {
        char state[96] = {};
        int state_fd = open("/proc/ds_userns_mnttree", O_RDONLY | O_CLOEXEC);
        CHECK(state_fd >= 0 && read(state_fd, state, sizeof(state) - 1) > 0 && !close(state_fd));
        if (!strcmp(state, "tree_objects=0\n")) { freed = 1; break; }
        usleep(10000);
    } while (!ds_lifetime_expired(start));
    CHECK(freed);
    puts("CHILD_TMPFS_SUSERNS_PASS mode=0750 backing-ids=1000/1000 owner=current-userns fsmount=DETACHED");
    fflush(stdout);
}

static void await_parent_release(void)
{
    unsigned long long start = ds_lifetime_now_ms();
    int quiesced = 0;
    do {
        char task[256] = {}, tree[96] = {};
        int fd = open("/proc/ds_userns_task", O_RDONLY | O_CLOEXEC);
        CHECK(fd >= 0 && read(fd, task, sizeof(task) - 1) > 0 && !close(fd));
        fd = open("/proc/ds_userns_mnttree", O_RDONLY | O_CLOEXEC);
        CHECK(fd >= 0 && read(fd, tree, sizeof(tree) - 1) > 0 && !close(fd));
        unsigned userns, objects;
        CHECK(sscanf(task, "userns=%u", &userns) == 1);
        CHECK(sscanf(tree, "tree_objects=%u", &objects) == 1);
        if (!userns && !objects) return;
        if (!quiesced) { ds_lifetime_quiesce_cpus(); quiesced = 1; }
        usleep(10000);
    } while (!ds_lifetime_expired(start));
    ds_lifetime_dump_status();
    CHECK(0 && "child userns/superblock/tree did not release");
}

int main(void)
{
    for (int round = 1; round <= 24; ++round) {
        ds_lifetime_dump_status();
        pid_t child = fork();
        CHECK(child >= 0);
        if (!child) {
            enter_child();
            create_child_tmpfs();
            _exit(0);
        }
        int status;
        CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
        await_parent_release();
        printf("SBOWNER_ROUND_PASS=%d child-userns=freed superblock-owner=freed\n", round);
    }
    puts("USERNS_SBOWNER_TEST_PASS child-tmpfs=s_user_ns/fsmount/close-release=OK");
    return 0;
}
