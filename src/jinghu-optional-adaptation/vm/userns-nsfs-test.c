// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/nsfs.h>
#include <linux/types.h>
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
#include "lifetime-wait.h"

/* Recorded from the device's AArch64 kheaders; checked by prepare script. */
#define DS_NR_OPEN_TREE_ATTR 467
#ifndef NS_GET_ID
#define NS_GET_ID _IOR(NSIO, 13, __u64)
#endif
#define CHECK(t) do { if (!(t)) { fprintf(stderr, "NSFS_FAIL line=%d %s errno=%d\n", __LINE__, #t, errno); _exit(1); } } while (0)

static int nsfd(const char *name)
{
    int fd = open(name, O_RDONLY | O_CLOEXEC);
    CHECK(fd >= 0);
    return fd;
}

static int same_ns(int a, int b)
{
    struct stat sa, sb;
    CHECK(!fstat(a, &sa) && !fstat(b, &sb));
    return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
}

static void enumerate(void)
{
    DIR *dir = opendir("/proc/self/ns");
    CHECK(dir);
    unsigned users = 0, mount = 0, uts = 0, net = 0;
    struct dirent *item;
    while ((item = readdir(dir))) {
        users += !strcmp(item->d_name, "user"); mount += !strcmp(item->d_name, "mnt");
        uts += !strcmp(item->d_name, "uts"); net += !strcmp(item->d_name, "net");
    }
    CHECK(!closedir(dir));
    CHECK(users == 1 && mount == 1 && uts == 1 && net == 1);
}

static void write_map(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    CHECK(fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text));
    CHECK(!close(fd));
}

static void enter_child_userns(void)
{
    CHECK(!setgroups(0, NULL) && !setgid(1000) && !setuid(1000));
    CHECK(!prctl(PR_SET_DUMPABLE, 1) && !unshare(CLONE_NEWUSER));
    write_map("/proc/self/uid_map", "0 1000 1\n");
    write_map("/proc/self/setgroups", "deny\n");
    write_map("/proc/self/gid_map", "0 1000 1\n");
    CHECK(!getuid() && !getgid());
}

static void verify_child_fd(int fd)
{
    enumerate();
    int current = nsfd("/proc/self/ns/user"), thread = nsfd("/proc/thread-self/ns/user");
    CHECK(same_ns(fd, current) && same_ns(fd, thread));
    CHECK(ioctl(fd, NS_GET_NSTYPE) == CLONE_NEWUSER);
    __u64 namespace_id;
    CHECK(ioctl(fd, NS_GET_ID, &namespace_id) < 0 && errno == EOPNOTSUPP);
    uid_t owner = -1;
    CHECK(!ioctl(fd, NS_GET_OWNER_UID, &owner) && owner == 0);
    CHECK(ioctl(fd, NS_GET_OWNER_UID, (void *)1) < 0 && errno == EFAULT);
    CHECK(ioctl(fd, NS_GET_PARENT) < 0 && errno == EPERM);
    CHECK(ioctl(fd, NS_GET_USERNS) < 0 && errno == EPERM);
    CHECK(ioctl(fd, _IO(0xb7, 0x77)) < 0 && errno == ENOTTY);
    int mnt = nsfd("/proc/self/ns/mnt");
    CHECK(ioctl(mnt, NS_GET_OWNER_UID, &owner) < 0 && errno == EINVAL);
    CHECK(ioctl(mnt, NS_GET_USERNS) < 0 && errno == EPERM);
    CHECK(!close(mnt));
    CHECK(setns(fd, CLONE_NEWUSER) < 0 && errno == EOPNOTSUPP);
    CHECK(setns(fd, 0) < 0 && errno == EOPNOTSUPP);
    CHECK(syscall(DS_NR_OPEN_TREE_ATTR, -1L, NULL, 0UL, NULL, 0UL) < 0 && errno == EOPNOTSUPP);
    CHECK(unshare(CLONE_NEWNS) < 0 && errno == EOPNOTSUPP);
    CHECK(open("/data/host-root-secret", O_RDONLY) < 0 && errno == EACCES);
    char link[96];
    ssize_t n = readlink("/proc/self/ns/user", link, sizeof(link) - 1);
    CHECK(n > 0); link[n] = 0;
    CHECK(!strncmp(link, "user:[", 6));
    CHECK(!close(current) && !close(thread));
}

static void *thread_probe(void *arg)
{
    verify_child_fd(*(int *)arg);
    return NULL;
}

static void await_count(unsigned expected)
{
    unsigned live = 0;
    unsigned long long start = ds_lifetime_now_ms();
    int quiesced = 0;
    do {
        char buffer[256] = {0};
        int fd = open("/proc/ds_userns_task", O_RDONLY | O_CLOEXEC);
        CHECK(fd >= 0 && read(fd, buffer, sizeof(buffer)-1) > 0 && !close(fd));
        unsigned initial, baseline;
        CHECK(sscanf(buffer, "userns=%u", &live) == 1);
        char *a = strstr(buffer, "initial-ref="), *b = strstr(buffer, "initial-ref-baseline=");
        CHECK(a && b && sscanf(a, "initial-ref=%u", &initial) == 1 &&
              sscanf(b, "initial-ref-baseline=%u", &baseline) == 1);
        CHECK(initial == baseline && initial > 0);
        if (live == expected) {
            printf("NSFS_LIFETIME_SETTLED expected=%u waited_ms=%llu\n", expected,
                   ds_lifetime_now_ms() - start);
            return;
        }
        if (!expected && !quiesced) { ds_lifetime_quiesce_cpus(); quiesced = 1; }
        usleep(10000);
    } while (!ds_lifetime_expired(start));
    fprintf(stderr, "NSFS_LIFETIME expected=%u actual=%u waited_ms=%llu\n",
            expected, live, ds_lifetime_now_ms() - start);
    ds_lifetime_dump_status();
    CHECK(live == expected);
}

static void transfer_fd(int socket, int *fd, int send)
{
    char byte = 'N'; struct iovec iov = {&byte, 1};
    union { struct cmsghdr align; char bytes[CMSG_SPACE(sizeof(int))]; } control = {0};
    struct msghdr message = {.msg_iov = &iov, .msg_iovlen = 1,
        .msg_control = control.bytes, .msg_controllen = sizeof(control.bytes)};
    struct cmsghdr *header = CMSG_FIRSTHDR(&message);
    if (send) {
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

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "--exec-fd")) {
        verify_child_fd(atoi(argv[2]));
        puts("USERNS_NSFS_EXEC_FD_PASS owner=namespace-relative parent=DENIED");
        return 0;
    }
    await_count(0); enumerate();
    int initial = nsfd("/proc/self/ns/user"), mnt = nsfd("/proc/self/ns/mnt");
    int ownerfd = ioctl(mnt, NS_GET_USERNS);
    CHECK(ownerfd >= 0 && same_ns(ownerfd, initial) && !close(ownerfd));
    __u64 mount_id;
    CHECK(!ioctl(mnt, NS_GET_ID, &mount_id) && mount_id != 0);
    CHECK(ioctl(initial, NS_GET_ID, &mount_id) < 0 && errno == EOPNOTSUPP);
    CHECK(!setns(mnt, CLONE_NEWNS) && !setns(mnt, 0));
    int network = nsfd("/proc/self/ns/net");
    CHECK(!setns(network, CLONE_NEWNET) && !setns(network, 0) && !close(network));
    const char *native_names[] = {"mnt", "uts", "net", "cgroup", "time", "time_for_children"};
    for (unsigned i = 0; i < sizeof(native_names)/sizeof(native_names[0]); ++i) {
        char path[96]; snprintf(path, sizeof(path), "/proc/self/ns/%s", native_names[i]);
        int native = nsfd(path), owning = ioctl(native, NS_GET_USERNS);
        CHECK(owning >= 0 && same_ns(owning, initial));
        CHECK(!close(owning) && !close(native));
    }
    puts("INITIAL_NS_NATIVE_NAMESPACES_PASS mnt/net-setns=OK native-owner-queries=OK");
    uid_t owner;
    CHECK(!ioctl(initial, NS_GET_OWNER_UID, &owner) && owner == 0);
    CHECK(ioctl(initial, NS_GET_PARENT) < 0 && errno == EPERM);
    CHECK(ioctl(initial, NS_GET_USERNS) < 0 && errno == EPERM);
    for (int round = 0; round < 8; ++round) {
        int sockets[2], status;
        CHECK(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets));
        pid_t child = fork();
        CHECK(child >= 0);
        if (!child) {
            close(sockets[0]); enter_child_userns();
            CHECK(!ioctl(initial, NS_GET_OWNER_UID, &owner) && owner == 65534);
            int held = nsfd("/proc/self/ns/user");
            verify_child_fd(held);
            pthread_t thread; void *result = (void *)1;
            CHECK(!pthread_create(&thread, NULL, thread_probe, &held));
            CHECK(!pthread_join(thread, &result) && result == NULL);
            pid_t executed = fork();
            CHECK(executed >= 0);
            if (!executed) {
                char number[32]; snprintf(number, sizeof(number), "%d", held);
                char *const args[] = {"/userns-nsfs-test", "--exec-fd", number, NULL};
                CHECK(!fcntl(held, F_SETFD, 0));
                execve(args[0], args, NULL);
                CHECK(0 && "namespace FD exec failed");
            }
            CHECK(waitpid(executed, &status, 0) == executed && WIFEXITED(status) && !WEXITSTATUS(status));
            transfer_fd(sockets[1], &held, 1);
            close(held); close(sockets[1]); _exit(0);
        }
        close(sockets[1]);
        int held = -1; transfer_fd(sockets[0], &held, 0);
        CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
        await_count(1);
        CHECK(!same_ns(held, initial));
        CHECK(!ioctl(held, NS_GET_OWNER_UID, &owner) && owner == 1000);
        for (int repeat = 0; repeat < 16; ++repeat) {
            int parent = ioctl(held, NS_GET_PARENT), owning = ioctl(held, NS_GET_USERNS);
            CHECK(parent >= 0 && owning >= 0 && same_ns(parent, initial) && same_ns(owning, initial));
            CHECK(!close(parent) && !close(owning));
        }
        /* Initial-namespace setns must not accidentally become available. */
        CHECK(setns(held, CLONE_NEWUSER) < 0 && errno == EOPNOTSUPP);
        CHECK(setns(held, 0) < 0 && errno == EOPNOTSUPP);
        int unchanged = nsfd("/proc/self/ns/user");
        CHECK(same_ns(unchanged, initial) && !close(unchanged) && !getuid());
        int copied = dup(held);
        CHECK(copied >= 0 && !close(held)); await_count(1);
        CHECK(!close(copied) && !close(sockets[0])); await_count(0);
        printf("NSFS_ROUND_PASS=%d held-after-exit=1 closed=0 initial-ref=UNCHANGED\n", round + 1);
    }
    CHECK(!close(initial) && !close(mnt)); await_count(0);
    puts("USERNS_NSFS_TEST_PASS");
    return 0;
}
