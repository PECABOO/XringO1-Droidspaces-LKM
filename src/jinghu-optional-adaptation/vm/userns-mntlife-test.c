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
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include "mntlife-uapi.h"
#include "mntlife-native-mount.h"
#include "lifetime-wait.h"

/* These numbers are checked against the prepared AArch64 syscall table. */
#define DS_NR_STATMOUNT 457
#define DS_NR_LISTMOUNT 458
#ifndef NS_GET_ID
#define NS_GET_ID _IOR(NSIO, 13, __u64)
#endif
#define CHECK(t) do { if (!(t)) { fprintf(stderr, "MNTLIFE_FAIL line=%d %s errno=%d\n", __LINE__, #t, errno); _exit(1); } } while (0)

static int handle(void)
{
    int fd = open("/proc/ds_userns_mntlife", O_RDWR | O_CLOEXEC);
    CHECK(fd >= 0);
    return fd;
}

static struct ds_mnl_info info(int fd)
{
    struct ds_mnl_info result = {0};
    CHECK(!ioctl(fd, DS_MNL_INFO, &result));
    CHECK(result.namespace_type == CLONE_NEWNS && !result.tree_published);
    return result;
}

static void read_state(const char *path, char *buffer, size_t length)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    CHECK(fd >= 0);
    memset(buffer, 0, length);
    CHECK(read(fd, buffer, length - 1) > 0 && !close(fd));
}

static void await_counts(unsigned users, unsigned mounts)
{
    unsigned u = -1U, m = -1U;
    unsigned long long start = ds_lifetime_now_ms();
    int quiesced = 0;
    do {
        char state[256]; unsigned initial, baseline;
        /* This status read drains RCU and the user namespace workqueue. */
        read_state("/proc/ds_userns_task", state, sizeof(state));
        CHECK(sscanf(state, "userns=%u", &u) == 1);
        char *a = strstr(state, "initial-ref="), *b = strstr(state, "initial-ref-baseline=");
        CHECK(a && b && sscanf(a, "initial-ref=%u", &initial) == 1 &&
              sscanf(b, "initial-ref-baseline=%u", &baseline) == 1 && initial == baseline);
        read_state("/proc/ds_userns_mntlife", state, sizeof(state));
        CHECK(sscanf(state, "mount_objects=%u", &m) == 1);
        if (u == users && m == mounts) {
            printf("MNTLIFE_SETTLED expected=%u/%u waited_ms=%llu\n", users, mounts,
                   ds_lifetime_now_ms() - start);
            return;
        }
        if (!users && !mounts && !quiesced) { ds_lifetime_quiesce_cpus(); quiesced = 1; }
        usleep(10000);
    } while (!ds_lifetime_expired(start));
    fprintf(stderr, "MNTLIFE_COUNTS expected=%u/%u actual=%u/%u waited_ms=%llu\n",
            users, mounts, u, m, ds_lifetime_now_ms() - start);
    ds_lifetime_dump_status();
    CHECK(u == users && m == mounts);
}

static void write_map(const char *path, const char *mapping)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    CHECK(fd >= 0 && write(fd, mapping, strlen(mapping)) == (ssize_t)strlen(mapping) && !close(fd));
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

static void transfer(int socket, int *fd, int sending)
{
    char byte = 'M'; struct iovec iov = {&byte, 1};
    union { struct cmsghdr align; char bytes[CMSG_SPACE(sizeof(int))]; } control = {0};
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

static void verify_creator(int fd)
{
    struct ds_mnl_info s = info(fd);
    CHECK(s.active_refs == 2 && s.passive_refs == 2 && s.owner_is_current &&
          !s.owner_is_initial && s.owner_uid == 0);
    CHECK(s.anon ? !s.namespace_id : s.namespace_id != 0);
    CHECK(open("/data/host-root-secret", O_RDONLY) < 0 && errno == EACCES);
    CHECK(unshare(CLONE_NEWNS) < 0 && errno == EOPNOTSUPP);
}

static void *thread_probe(void *arg)
{
    verify_creator(*(int *)arg);
    return NULL;
}

static void native_query(const struct mnt_id_req *request, __u64 expected_namespace)
{
    __u64 ids[32];
    long count = syscall(DS_NR_LISTMOUNT, request, ids, 32UL, 0U);
    CHECK(count > 0 && count <= 32);
    struct mnt_id_req query = *request;
    query.mnt_id = ids[0]; query.param = STATMOUNT_MNT_BASIC | STATMOUNT_MNT_NS_ID;
    struct statmount result = {0};
    CHECK(!syscall(DS_NR_STATMOUNT, &query, &result, sizeof(result), 0U));
    CHECK((result.mask & query.param) == query.param && result.mnt_id == ids[0] &&
          result.mnt_ns_id == expected_namespace);
}

static void native_queries(void)
{
    int fd = open("/proc/self/ns/mnt", O_RDONLY | O_CLOEXEC);
    __u64 nsid;
    CHECK(fd > 0 && !ioctl(fd, NS_GET_ID, &nsid) && nsid);
    struct mnt_id_req request = {.size = MNT_ID_REQ_SIZE_VER1, .mnt_id = LSMT_ROOT};
    native_query(&request, nsid);
    request.mnt_ns_id = nsid; native_query(&request, nsid);
    request.mnt_ns_id = 0; request.mnt_ns_fd = fd; native_query(&request, nsid);
    request.mnt_ns_id = nsid;
    __u64 ids[2];
    CHECK(syscall(DS_NR_LISTMOUNT, &request, ids, 2UL, 0U) < 0 && errno == EINVAL);
    struct statmount result;
    CHECK(syscall(DS_NR_STATMOUNT, &request, &result, sizeof(result), 0U) < 0 && errno == EINVAL);
    request.mnt_ns_id = 0; request.mnt_ns_fd = -1U;
    CHECK(syscall(DS_NR_LISTMOUNT, &request, ids, 2UL, 0U) < 0 && errno == EBADF);
    CHECK(syscall(DS_NR_STATMOUNT, &request, &result, sizeof(result), 0U) < 0 && errno == EBADF);
    CHECK(!close(fd));
    puts("INITIAL_NS_MOUNT_QUERY_PASS current/id/fd=OK invalid-selector/fd=DENIED");
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "--exec-fd")) {
        verify_creator(atoi(argv[2]));
        puts("USERNS_MNTLIFE_EXEC_FD_PASS"); return 0;
    }
    await_counts(0, 0); native_queries();
    for (unsigned anon = 0; anon < 2; ++anon) {
        int fd = handle();
        CHECK(!ioctl(fd, DS_MNL_CREATE, anon));
        struct ds_mnl_info s = info(fd);
        CHECK(s.owner_is_initial && s.owner_is_current && s.active_refs == 1 && s.passive_refs == 1);
        CHECK(s.anon == anon && (anon ? !s.namespace_id : s.namespace_id != 0));
        CHECK(!close(fd)); await_counts(0, 0);
    }
    puts("INITIAL_NS_EMPTY_MOUNT_LIFETIME_PASS named/anonymous=OK initial-ref=UNCHANGED");
    for (int round = 0; round < 8; ++round) {
        int sockets[2], status;
        CHECK(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets));
        pid_t child = fork(); CHECK(child >= 0);
        if (!child) {
            close(sockets[0]); enter_child();
            int held = handle(); struct ds_mnl_info unused;
            CHECK(ioctl(held, DS_MNL_INFO, &unused) < 0 && errno == ENODATA);
            CHECK(ioctl(held, DS_MNL_CREATE, 2UL) < 0 && errno == EINVAL);
            CHECK(ioctl(held, DS_MNL_QUOTA_PROBE) < 0 && errno == ENOSPC);
            CHECK(!ioctl(held, DS_MNL_CREATE, (unsigned long)(round & 1)));
            CHECK(ioctl(held, DS_MNL_CREATE, 0UL) < 0 && errno == EBUSY);
            CHECK(ioctl(held, DS_MNL_INFO, (void *)1) < 0 && errno == EFAULT);
            CHECK(ioctl(held, _IO('M', 99)) < 0 && errno == ENOTTY);
            CHECK(ioctl(held, DS_MNL_PASSIVE_PUT) < 0 && errno == EINVAL);
            CHECK(!ioctl(held, DS_MNL_ACTIVE_GET) && !ioctl(held, DS_MNL_PASSIVE_GET));
            verify_creator(held);
            pthread_t thread; void *value = (void *)1;
            CHECK(!pthread_create(&thread, NULL, thread_probe, &held));
            CHECK(!pthread_join(thread, &value) && value == NULL);
            pid_t executed = fork(); CHECK(executed >= 0);
            if (!executed) {
                char number[32]; snprintf(number, sizeof(number), "%d", held);
                CHECK(!fcntl(held, F_SETFD, 0));
                char *const args[] = {"/userns-mntlife-test", "--exec-fd", number, NULL};
                execve(args[0], args, NULL); CHECK(0 && "exec failed");
            }
            CHECK(waitpid(executed, &status, 0) == executed && WIFEXITED(status) && !WEXITSTATUS(status));
            transfer(sockets[1], &held, 1);
            close(held); close(sockets[1]); _exit(0);
        }
        close(sockets[1]); int held = -1; transfer(sockets[0], &held, 0);
        CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
        await_counts(1, 1);
        struct ds_mnl_info s = info(held);
        CHECK(!s.owner_is_initial && !s.owner_is_current && s.owner_uid == 1000 &&
              s.active_refs == 2 && s.passive_refs == 2);
        CHECK(!ioctl(held, DS_MNL_ACTIVE_PUT));
        CHECK(info(held).active_refs == 1); await_counts(1, 1);
        CHECK(!ioctl(held, DS_MNL_ACTIVE_PUT)); await_counts(1, 1);
        s = info(held); CHECK(s.active_refs == 0 && s.passive_refs == 1 && !s.namespace_id);
        CHECK(ioctl(held, DS_MNL_ACTIVE_GET) < 0 && errno == ESHUTDOWN);
        CHECK(ioctl(held, DS_MNL_ACTIVE_PUT) < 0 && errno == EINVAL);
        CHECK(!ioctl(held, DS_MNL_PASSIVE_GET) && info(held).passive_refs == 2);
        int copied = dup(held); CHECK(copied >= 0 && !close(held)); await_counts(1, 1);
        CHECK(!ioctl(copied, DS_MNL_PASSIVE_PUT) && info(copied).passive_refs == 1);
        CHECK(!close(copied) && !close(sockets[0])); await_counts(0, 0);
        printf("MNTLIFE_ROUND_PASS=%d anon=%d active-exit=HELD passive-only=HELD final=0 quota=DENIED revival=DENIED\n", round+1, round & 1);
    }
    native_queries(); await_counts(0, 0);
    puts("USERNS_MNTLIFE_TEST_PASS topology=UNTESTED task-install=BLOCKED");
    return 0;
}
