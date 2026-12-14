// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/nsfs.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include "mnttree-uapi.h"
#include "mntlife-native-mount.h"
#include "lifetime-wait.h"

#define NR_STATMOUNT 457
#define NR_LISTMOUNT 458
#ifndef NS_GET_ID
#define NS_GET_ID _IOR(NSIO, 13, __u64)
#endif
#define CHECK(t) do { if (!(t)) { fprintf(stderr, "MNTTREE_FAIL line=%d %s errno=%d\n", __LINE__, #t, errno); ds_lifetime_dump_status(); _exit(1); } } while (0)

static int handle(void)
{
    int fd = open("/proc/ds_userns_mnttree", O_RDWR | O_CLOEXEC);
    CHECK(fd >= 0); return fd;
}
static struct ds_mtt_info info(int fd)
{
    struct ds_mtt_info s = {};
    CHECK(!ioctl(fd, DS_MTT_INFO, &s)); return s;
}
static void read_state(const char *path, char *buffer, size_t length)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    CHECK(fd >= 0); memset(buffer, 0, length);
    CHECK(read(fd, buffer, length - 1) > 0 && !close(fd));
}
static void await_counts(unsigned expected_users, unsigned expected_trees)
{
    unsigned u = -1U, t = -1U, initial, baseline;
    unsigned long long start = ds_lifetime_now_ms(); int quiesced = 0;
    do {
        char buffer[256];
        read_state("/proc/ds_userns_task", buffer, sizeof(buffer));
        CHECK(sscanf(buffer, "userns=%u", &u) == 1);
        char *a = strstr(buffer, "initial-ref="), *b = strstr(buffer, "initial-ref-baseline=");
        CHECK(a && b && sscanf(a, "initial-ref=%u", &initial) == 1 &&
              sscanf(b, "initial-ref-baseline=%u", &baseline) == 1 && initial == baseline);
        read_state("/proc/ds_userns_mnttree", buffer, sizeof(buffer));
        CHECK(sscanf(buffer, "tree_objects=%u", &t) == 1);
        if (u == expected_users && t == expected_trees) {
            printf("MNTTREE_SETTLED expected=%u/%u waited_ms=%llu\n", u, t, ds_lifetime_now_ms() - start);
            return;
        }
        if (!expected_users && !expected_trees && !quiesced) { ds_lifetime_quiesce_cpus(); quiesced = 1; }
        usleep(10000);
    } while (!ds_lifetime_expired(start));
    fprintf(stderr, "MNTTREE_COUNTS expected=%u/%u actual=%u/%u\n", expected_users, expected_trees, u, t);
    CHECK(u == expected_users && t == expected_trees);
}
static void await_rollback(unsigned expected_trees)
{
    unsigned trees = -1U; unsigned long long start = ds_lifetime_now_ms();
    do {
        char buffer[64];
        /* Global task/ref diagnostics remain root-only. This child reads only
         * the fixture's public count; the parent checks ALL user owners after
         * creator exit and final close, so a leaked owner still fails. */
        read_state("/proc/ds_userns_mnttree", buffer, sizeof(buffer));
        CHECK(sscanf(buffer, "tree_objects=%u", &trees) == 1);
        if (trees == expected_trees) return;
        usleep(10000);
    } while (!ds_lifetime_expired(start));
    CHECK(trees == expected_trees);
}
static void write_map(const char *path, const char *mapping)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC); size_t length = strlen(mapping);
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
static void transfer(int socket, int *fd, int sending)
{
    char byte = 'T'; struct iovec iov = {&byte, 1};
    union { struct cmsghdr align; char bytes[CMSG_SPACE(sizeof(int))]; } control = {};
    struct msghdr message = {.msg_iov = &iov, .msg_iovlen = 1,
        .msg_control = control.bytes, .msg_controllen = sizeof(control.bytes)};
    struct cmsghdr *header = CMSG_FIRSTHDR(&message);
    if (sending) {
        header->cmsg_level = SOL_SOCKET; header->cmsg_type = SCM_RIGHTS;
        header->cmsg_len = CMSG_LEN(sizeof(int)); memcpy(CMSG_DATA(header), fd, sizeof(*fd));
        CHECK(sendmsg(socket, &message, 0) == 1);
    } else {
        CHECK(recvmsg(socket, &message, MSG_CMSG_CLOEXEC) == 1 && !(message.msg_flags & MSG_CTRUNC));
        header = CMSG_FIRSTHDR(&message);
        CHECK(header && header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS &&
              header->cmsg_len == CMSG_LEN(sizeof(int)));
        memcpy(fd, CMSG_DATA(header), sizeof(*fd));
    }
}
static void verify_tree(int fd, int child_owner)
{
    struct ds_mtt_info s = info(fd); struct stat root, pwd;
    CHECK(!stat("/", &root) && !stat(".", &pwd));
    CHECK(s.namespace_id && s.tree_published && s.nr_mounts >= 6 && s.path_refs_in_tree);
    CHECK(s.root_device == (__u64)root.st_dev && s.pwd_device == (__u64)pwd.st_dev);
    CHECK(s.root_device != s.pwd_device);
    CHECK(s.owner_is_current && s.owner_is_initial == !child_owner);
    if (child_owner) {
        CHECK(s.owner_uid == 0 && !s.shared_mounts && s.slave_mounts >= 2);
        CHECK(s.atime_locked_mounts == s.nr_mounts && s.locked_mounts == s.nr_mounts - 1);
        CHECK(open("/data/host-root-secret", O_RDONLY) < 0 && errno == EACCES);
        CHECK(unshare(CLONE_NEWNS) < 0 && errno == EOPNOTSUPP);
    } else CHECK(s.shared_mounts >= 2);
}
static void *thread_verify(void *arg) { verify_tree(*(int *)arg, 1); return NULL; }

static __u64 query(__u64 id, int fd)
{
    __u64 ids[64]; struct mnt_id_req request = {.size = MNT_ID_REQ_SIZE_VER1,
        .mnt_id = LSMT_ROOT, .mnt_ns_id = id, .mnt_ns_fd = fd};
    long count = syscall(NR_LISTMOUNT, &request, ids, 64UL, 0U);
    CHECK(count > 0 && count < 64);
    request.mnt_id = ids[0]; request.param = STATMOUNT_MNT_BASIC | STATMOUNT_MNT_NS_ID;
    struct statmount s = {};
    CHECK(!syscall(NR_STATMOUNT, &request, &s, sizeof(s), 0U));
    CHECK(s.mnt_id == ids[0] && (s.mask & request.param) == request.param);
    if (id) CHECK(s.mnt_ns_id == id);
    return ids[0];
}
static void queries(int held, int foreignfd)
{
    struct ds_mtt_info s = info(held);
    __u64 mount_id = query(s.namespace_id, 0);
    int nsfd = ioctl(held, DS_MTT_OPEN_NS); CHECK(nsfd >= 0);
    __u64 id = 0; CHECK(!ioctl(nsfd, NS_GET_ID, &id) && id == s.namespace_id);
    CHECK(ioctl(nsfd, NS_GET_NSTYPE) == CLONE_NEWNS);
    int ownerfd = ioctl(nsfd, NS_GET_USERNS);
    int selffd = open("/proc/self/ns/user", O_RDONLY | O_CLOEXEC);
    struct stat owner_stat, self_stat;
    CHECK(ownerfd >= 0 && selffd >= 0 && ioctl(ownerfd, NS_GET_NSTYPE) == CLONE_NEWUSER);
    CHECK(!fstat(ownerfd, &owner_stat) && !fstat(selffd, &self_stat) &&
          owner_stat.st_dev == self_stat.st_dev && owner_stat.st_ino == self_stat.st_ino);
    CHECK(!close(ownerfd) && !close(selffd));
    CHECK(query(0, nsfd) == mount_id);
    CHECK(setns(nsfd, CLONE_NEWNS) < 0 && errno == EOPNOTSUPP);
    CHECK(setns(nsfd, 0) < 0 && errno == EOPNOTSUPP);
    struct mnt_id_req request = {.size = MNT_ID_REQ_SIZE_VER1,
        .mnt_id = mount_id, .mnt_ns_id = id, .param = STATMOUNT_MNT_BASIC};
    CHECK(syscall(NR_STATMOUNT, &request, (void *)-1UL, sizeof(struct statmount), 0U) < 0 && errno == EFAULT);
    request.mnt_id = LSMT_ROOT; request.param = 0;
    CHECK(syscall(NR_LISTMOUNT, &request, (void *)1, 64UL, 0U) < 0 && errno == EFAULT);
    request.mnt_ns_fd = nsfd;
    CHECK(syscall(NR_LISTMOUNT, &request, &id, 1UL, 0U) < 0 && errno == EINVAL);
    CHECK(!close(nsfd));
    if (foreignfd >= 0) {
        int hostfd = open("/proc/self/ns/mnt", O_RDONLY | O_CLOEXEC);
        __u64 foreignid = 0, ids[4]; struct statmount ignored;
        CHECK(hostfd >= 0 && !ioctl(foreignfd, NS_GET_ID, &foreignid) && foreignid != s.namespace_id);
        /* The child STILL lives in the inherited host mount namespace: native
         * code allows querying that current namespace. A separate root-owned
         * copy is genuinely foreign and must fail its capability check. */
        request.mnt_ns_fd = 0; request.mnt_ns_id = foreignid; request.mnt_id = LSMT_ROOT;
        request.param = STATMOUNT_MNT_BASIC;
        CHECK(syscall(NR_STATMOUNT, &request, &ignored, sizeof(ignored), 0U) < 0 && errno == EPERM);
        request.param = 0;
        CHECK(syscall(NR_LISTMOUNT, &request, ids, 4UL, 0U) < 0 && errno == ENOENT);
        CHECK(ioctl(hostfd, NS_GET_USERNS) < 0 && errno == EPERM);
        CHECK(ioctl(foreignfd, NS_GET_USERNS) < 0 && errno == EPERM);
        CHECK(!close(hostfd));
    }
}

struct query_job { __u64 id, mount; unsigned kind, bad_buffer; long result; int error; };
static void *paused_query(void *arg)
{
    struct query_job *job = arg; __u64 ids[64]; struct statmount s;
    struct mnt_id_req request = {.size = MNT_ID_REQ_SIZE_VER1, .mnt_ns_id = job->id,
        .mnt_id = job->kind == 1 ? job->mount : LSMT_ROOT,
        .param = job->kind == 1 ? STATMOUNT_MNT_BASIC : 0};
    errno = 0;
    if (job->kind == 1)
        job->result = syscall(NR_STATMOUNT, &request, job->bad_buffer ? (void *)-1UL : &s, sizeof(s), 0U);
    else job->result = syscall(NR_LISTMOUNT, &request, ids, 64UL, 0U);
    job->error = errno; return NULL;
}
static void final_query_reference(unsigned kind, unsigned bad_buffer)
{
    int status, held = handle();
    /* Open in the initial namespace: a child-opened fixture file retains the
     * opener's f_cred itself, so that would NOT isolate the mount owner's last
     * userns reference even after creator mm/RCU teardown. */
    pid_t creator = fork(); CHECK(creator >= 0);
    if (!creator) {
        enter_child(); CHECK(!ioctl(held, DS_MTT_COPY, 0UL));
        close(held); _exit(0);
    }
    CHECK(waitpid(creator, &status, 0) == creator && WIFEXITED(status) && !WEXITSTATUS(status));
    ds_lifetime_quiesce_cpus(); await_counts(1, 1);
    struct ds_mtt_info s = info(held);
    struct query_job job = {.id = s.namespace_id, .mount = query(s.namespace_id, 0),
        .kind = kind, .bad_buffer = bad_buffer};
    CHECK(!ioctl(held, DS_MTT_QUERY_ARM, (unsigned long)kind));
    pthread_t thread; CHECK(!pthread_create(&thread, NULL, paused_query, &job));
    CHECK(!ioctl(held, DS_MTT_QUERY_WAIT));
    CHECK(!ioctl(held, DS_MTT_ACTIVE_PUT));
    /* No fixture passive ref exists. The in-flight syscall must be the last
     * surviving owner after the active-tree/RCU base reference is released. */
    await_counts(1, 1);
    char owners[8192]; read_state("/proc/ds_userns_task", owners, sizeof(owners));
    CHECK(strstr(owners, "refs=1 level=1") && !strstr(owners, "observed-cred") && !strstr(owners, "observed-mm"));
    CHECK(!ioctl(held, DS_MTT_QUERY_RESUME));
    CHECK(!pthread_join(thread, NULL));
    if (kind == 1) CHECK(job.result == -1 && job.error == (bad_buffer ? EFAULT : ENOENT));
    else CHECK(job.result == -1 && job.error == ENOENT);
    CHECK(!close(held)); await_counts(0, 0);
    printf("MNTTREE_QUERY_FINAL_PASS kind=%u bad_buffer=%u last-passive=SYSCALL owner-refs=1 creator-mm=NONE final=0\n", kind, bad_buffer);
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "--exec-fd")) {
        verify_tree(atoi(argv[2]), 1); puts("USERNS_MNTTREE_EXEC_FD_PASS"); return 0;
    }
    CHECK(!chdir("/data/tree/a")); await_counts(0, 0);
    int root = handle(); CHECK(!ioctl(root, DS_MTT_COPY, 0UL));
    verify_tree(root, 0); queries(root, -1); CHECK(!close(root)); await_counts(0, 0);
    root = handle(); CHECK(ioctl(root, DS_MTT_FAIL_COPY, 0UL) < 0 && errno == ENOMEM);
    CHECK(!close(root)); await_counts(0, 0);
    puts("INITIAL_NS_REAL_TOPOLOGY_PASS same-owner/shared/root-pwd/rollback=OK");
    for (int round = 0; round < 8; ++round) {
        int sockets[2], status;
        int foreign = handle(); CHECK(!ioctl(foreign, DS_MTT_COPY, 0UL));
        CHECK(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets));
        pid_t child = fork(); CHECK(child >= 0);
        if (!child) {
            close(sockets[0]); enter_child();
            int foreignfd = ioctl(foreign, DS_MTT_OPEN_NS); CHECK(foreignfd >= 0 && !close(foreign));
            int held = handle(); struct ds_mtt_info unused;
            CHECK(ioctl(held, DS_MTT_INFO, &unused) < 0 && errno == ENODATA);
            CHECK(ioctl(held, DS_MTT_COPY, 2UL) < 0 && errno == EINVAL);
            CHECK(ioctl(held, DS_MTT_QUOTA_PROBE, 0UL) < 0 && errno == ENOSPC);
            CHECK(ioctl(held, DS_MTT_FAIL_COPY, 0UL) < 0 && errno == ENOMEM);
            await_rollback(1);
            CHECK(!ioctl(held, DS_MTT_COPY, 0UL));
            CHECK(ioctl(held, DS_MTT_COPY, 0UL) < 0 && errno == EBUSY);
            CHECK(ioctl(held, DS_MTT_INFO, (void *)1) < 0 && errno == EFAULT);
            CHECK(ioctl(held, DS_MTT_PASSIVE_PUT) < 0 && errno == EINVAL);
            CHECK(!ioctl(held, DS_MTT_ACTIVE_GET) && !ioctl(held, DS_MTT_PASSIVE_GET));
            verify_tree(held, 1); queries(held, foreignfd); CHECK(!close(foreignfd));
            pthread_t thread; CHECK(!pthread_create(&thread, NULL, thread_verify, &held));
            CHECK(!pthread_join(thread, NULL));
            pid_t executed = fork(); CHECK(executed >= 0);
            if (!executed) {
                char number[32]; snprintf(number, sizeof(number), "%d", held);
                CHECK(!fcntl(held, F_SETFD, 0));
                char *const args[] = {"/userns-mnttree-test", "--exec-fd", number, NULL};
                execve(args[0], args, NULL); CHECK(0 && "exec failed");
            }
            CHECK(waitpid(executed, &status, 0) == executed && WIFEXITED(status) && !WEXITSTATUS(status));
            transfer(sockets[1], &held, 1); close(held); close(sockets[1]); _exit(0);
        }
        close(sockets[1]); int held = -1; transfer(sockets[0], &held, 0);
        CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
        CHECK(!close(foreign));
        await_counts(1, 1);
        struct ds_mtt_info s = info(held);
        CHECK(!s.owner_is_current && !s.owner_is_initial && s.owner_uid == 1000);
        CHECK(s.active_refs == 2 && s.passive_refs == 2); query(s.namespace_id, 0);
        CHECK(!ioctl(held, DS_MTT_ACTIVE_PUT) && info(held).active_refs == 1);
        CHECK(!ioctl(held, DS_MTT_ACTIVE_PUT)); await_counts(1, 1);
        s = info(held); CHECK(s.active_refs == 0 && s.passive_refs == 1 && !s.nr_mounts && !s.namespace_id);
        CHECK(ioctl(held, DS_MTT_ACTIVE_GET) < 0 && errno == ESHUTDOWN);
        CHECK(ioctl(held, DS_MTT_OPEN_NS) < 0 && errno == ESHUTDOWN);
        int copied = dup(held); CHECK(copied >= 0 && !close(held)); await_counts(1, 1);
        CHECK(!close(copied) && !close(sockets[0])); await_counts(0, 0);
        printf("MNTTREE_ROUND_PASS=%d topology/root-pwd/CL_SLAVE/locked=OK creator-exit=HELD passive-only=HELD final=0\n", round + 1);
    }
    final_query_reference(1, 0); final_query_reference(1, 1); final_query_reference(2, 0);
    await_counts(0, 0);
    puts("USERNS_MNTTREE_TEST_PASS real-topology=OK task-install=BLOCKED child-mounts=BLOCKED");
    return 0;
}
