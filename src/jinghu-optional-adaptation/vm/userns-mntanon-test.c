// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/nsfs.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "mnttree-uapi.h"
#include "lifetime-wait.h"

#define CHECK(test) do { if (!(test)) { fprintf(stderr, "MNTANON_FAIL line=%d %s errno=%d\n", __LINE__, #test, errno); _exit(1); } } while (0)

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
    CHECK(!getuid() && !getgid() && !chdir("/data/tree/a"));
}

static void read_tree_count(char *buffer, size_t length)
{
    int fd = open("/proc/ds_userns_mnttree", O_RDONLY | O_CLOEXEC);
    CHECK(fd >= 0);
    memset(buffer, 0, length);
    CHECK(read(fd, buffer, length - 1) > 0 && !close(fd));
}

static void await_no_tree(void)
{
    unsigned long long start = ds_lifetime_now_ms();
    char state[96];
    do {
        read_tree_count(state, sizeof(state));
        if (!strcmp(state, "tree_objects=0\n")) return;
        usleep(10000);
    } while (!ds_lifetime_expired(start));
    fprintf(stderr, "MNTANON_TREE_NOT_RELEASED state=%s", state);
    ds_lifetime_dump_status();
    _exit(1);
}

static void one_detached_tree(int round)
{
    int ctl = control();
    char source[] = "/data/tree/a";
    int tree_fd = ioctl(ctl, DS_MTT_ANON_COPY, source);
    CHECK(tree_fd >= 0);

    struct ds_mtt_anon_info request = {.fd = tree_fd};
    CHECK(fcntl(tree_fd, F_GETFD) >= 0 && tree_fd != ctl);
    CHECK(!ioctl(ctl, DS_MTT_ANON_INFO_FD, &request));
    struct ds_mtt_info *info = &request.info;
    struct stat source_stat;
    CHECK(!stat(source, &source_stat));
    CHECK(info->namespace_id == 0 && !info->tree_published);
    CHECK(info->owner_is_initial &&
          !info->owner_is_current && info->active_refs == 1 && info->passive_refs == 2);
    CHECK(info->owner_uid == 65534 && info->nr_mounts == 2 && info->path_refs_in_tree);
    CHECK(info->root_device == (__u64)source_stat.st_dev && info->root_mount_id != 0);
    CHECK(!close(tree_fd));
    CHECK(!ioctl(ctl, DS_MTT_ANON_WAIT));
    char state[96];
    read_tree_count(state, sizeof(state));
    CHECK(!strcmp(state, "tree_objects=1\n"));
    CHECK(!ioctl(ctl, DS_MTT_PASSIVE_PUT));
    CHECK(!close(ctl));
    await_no_tree();
    printf("MNTANON_ROUND_PASS=%d detached-recursive-mounts=2 owner=initial FD-dissolve=OK passive-final=0\n",
           round);
    fflush(stdout);
}

static void await_parent(unsigned expected_userns, unsigned expected_trees)
{
    unsigned long long start = ds_lifetime_now_ms();
    int quiesced = 0;
    do {
        char state[256], tree_state[96];
        int fd = open("/proc/ds_userns_task", O_RDONLY | O_CLOEXEC);
        CHECK(fd >= 0);
        memset(state, 0, sizeof(state));
        CHECK(read(fd, state, sizeof(state) - 1) > 0 && !close(fd));
        unsigned users;
        CHECK(sscanf(state, "userns=%u", &users) == 1);
        read_tree_count(tree_state, sizeof(tree_state));
        unsigned trees;
        CHECK(sscanf(tree_state, "tree_objects=%u", &trees) == 1);
        if (users == expected_userns && trees == expected_trees) return;
        if (!expected_userns && !expected_trees && !quiesced) {
            ds_lifetime_quiesce_cpus();
            quiesced = 1;
        }
        usleep(10000);
    } while (!ds_lifetime_expired(start));
    ds_lifetime_dump_status();
    CHECK(0 && "anonymous namespace owner or object did not drain");
}

int main(void)
{
    await_parent(0, 0);
    for (int round = 1; round <= 8; ++round) {
        pid_t child = fork();
        CHECK(child >= 0);
        if (!child) {
            enter_child();
            one_detached_tree(round);
            _exit(0);
        }
        int status;
        CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
        await_parent(0, 0);
    }
    puts("USERNS_MNTANON_TEST_PASS anonymous-owner=initial FD-close=dissolves shared-host-cleanup=OK");
    return 0;
}
