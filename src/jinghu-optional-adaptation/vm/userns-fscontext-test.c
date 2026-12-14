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
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include "fscontext-uapi.h"
#include "lifetime-wait.h"

#define CHECK(t) do { if (!(t)) { fprintf(stderr, "FSC_FAIL line=%d %s errno=%d\n", __LINE__, #t, errno); _exit(1); } } while (0)
static int parent_context_fd = -1;

static void mount_api_smoke(int context)
{
    CHECK(!syscall(SYS_fsconfig, context, FSCONFIG_SET_STRING, "size", "1m", 0));
    CHECK(!syscall(SYS_fsconfig, context, FSCONFIG_CMD_CREATE, NULL, NULL, 0));
    int mounted = syscall(SYS_fsmount, context, FSMOUNT_CLOEXEC, 0);
    CHECK(mounted >= 0);
    CHECK(!syscall(SYS_move_mount, mounted, "", AT_FDCWD, "/tmp", MOVE_MOUNT_F_EMPTY_PATH));
    int file = open("/tmp/native-api-smoke", O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
    CHECK(file >= 0 && write(file, "native", 6) == 6 && !close(file));
    int picked = syscall(SYS_fspick, AT_FDCWD, "/tmp", FSPICK_CLOEXEC);
    CHECK(picked >= 0);
    CHECK(!syscall(SYS_fsconfig, picked, FSCONFIG_SET_STRING, "size", "2m", 0));
    CHECK(!syscall(SYS_fsconfig, picked, FSCONFIG_CMD_RECONFIGURE, NULL, NULL, 0));
    CHECK(!close(picked) && !close(mounted));
    CHECK(!syscall(SYS_umount2, "/tmp", 0));
    puts("INITIAL_NS_NEW_MOUNT_API_PASS fsopen/fsconfig/fsmount/move_mount/fspick/reconfigure");
}

static void write_map(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    CHECK(fd >= 0);
    CHECK(write(fd, text, strlen(text)) == (ssize_t)strlen(text));
    CHECK(!close(fd));
}

static int fixture(void)
{
    int fd = open("/proc/ds_userns_fscontext", O_RDWR | O_CLOEXEC);
    CHECK(fd >= 0);
    return fd;
}

static struct ds_fsc_info info(int fd)
{
    struct ds_fsc_info result;
    CHECK(!ioctl(fd, DS_FSC_INFO, &result));
    return result;
}

static void initial_user(void)
{
    CHECK(!setgroups(0, NULL) && !setgid(1000) && !setuid(1000));
    CHECK(!prctl(PR_SET_DUMPABLE, 1));
    CHECK(!unshare(CLONE_NEWUSER));
    write_map("/proc/self/uid_map", "0 1000 1\n");
    write_map("/proc/self/setgroups", "deny\n");
    write_map("/proc/self/gid_map", "0 1000 1\n");
    CHECK(!getuid() && !getgid());
}

static void boundary(void)
{
    CHECK(!getuid() && !geteuid());
    CHECK(open("/data/host-root-secret", O_RDONLY) < 0 && errno == EACCES);
    CHECK(unshare(CLONE_NEWNS) < 0 && errno == EOPNOTSUPP);
}

static void context_cases(void)
{
#ifdef DS_SBOWNER_STAGE
    /* fsopen/fsconfig/fsmount have a bounded tmpfs-only implementation in
     * the superblock-owner stage. Their invalid-argument behavior is tested
     * by the dedicated policy cases, not as blanket unsupported syscalls. */
    const int blocked[] = {SYS_mount, SYS_umount2, SYS_fspick, SYS_open_tree,
        SYS_move_mount, SYS_mount_setattr, SYS_pivot_root, SYS_chroot};
#else
    const int blocked[] = {SYS_mount, SYS_umount2, SYS_fsopen, SYS_fsconfig,
        SYS_fsmount, SYS_fspick, SYS_open_tree, SYS_move_mount, SYS_mount_setattr,
        SYS_pivot_root, SYS_chroot};
#endif
    for (unsigned i = 0; i < sizeof(blocked) / sizeof(blocked[0]); ++i)
        CHECK(syscall(blocked[i], -1L, NULL, NULL, 0UL, 0UL, 0UL) < 0 && errno == EOPNOTSUPP);
    CHECK(syscall(SYS_fsconfig, parent_context_fd, FSCONFIG_SET_STRING, "uid", "0", 0) < 0 && errno == EOPNOTSUPP);
    CHECK(syscall(SYS_fsconfig, parent_context_fd, FSCONFIG_CMD_CREATE, NULL, NULL, 0) < 0 && errno == EOPNOTSUPP);
    puts("USERNS_FSCONTEXT_REAL_FS_BOUNDARY_PASS syscalls=11 inherited-root-context=DENIED");
    int fd = fixture();
    CHECK(ioctl(fd, DS_FSC_DUP) < 0 && errno == ENODATA);
    CHECK(ioctl(fd, DS_FSC_CREATE, 1UL << 25) < 0 && errno == EINVAL);
	CHECK(ioctl(fd, DS_FSC_CREATE, DS_FSC_FAIL_INIT) < 0 && errno == EIO);
#ifdef DS_SBOWNER_STAGE
	/* This stage permits tmpfs fs_context ownership; the dedicated sbowner
	 * test verifies that its detached fsmount superblock is safely released. */
	CHECK(!ioctl(fd, DS_FSC_REAL));
#else
	CHECK(ioctl(fd, DS_FSC_REAL) < 0 && errno == EOPNOTSUPP);
#endif
	CHECK(!close(fd));
    const unsigned variants[] = {0, DS_FSC_LOG, DS_FSC_FAIL_DUP | DS_FSC_LOG,
        DS_FSC_NO_DUP, DS_FSC_SUBMOUNT, DS_FSC_SUBMOUNT | DS_FSC_LOG,
        DS_FSC_RECONFIGURE, DS_FSC_RECONFIGURE | DS_FSC_FAIL_INIT,
        DS_FSC_LEGACY | DS_FSC_LOG};
    for (unsigned i = 0; i < sizeof(variants) / sizeof(variants[0]); ++i) {
        unsigned flags = variants[i], purpose = flags & 3;
        fd = fixture();
        int result = ioctl(fd, DS_FSC_CREATE, flags);
        if (flags & DS_FSC_FAIL_INIT) {
            CHECK(result < 0 && errno == EIO);
            CHECK(!close(fd));
            continue;
        }
        CHECK(!result);
        struct ds_fsc_info state = info(fd);
        CHECK(state.owner_is_current == !purpose);
        CHECK(state.owner_is_initial == !!purpose);
        CHECK(state.cred_is_current && state.private_valid);
        CHECK(state.purpose == purpose);
        CHECK(state.log_refs == !!(flags & DS_FSC_LOG));
        CHECK(ioctl(fd, DS_FSC_CREATE, flags) < 0 && errno == EBUSY);
        /* Native vfs_dup_fs_context is a pre-get-tree operation. A
         * reconfigure context already holds a root and is not duplicated. */
        if (purpose != DS_FSC_RECONFIGURE) {
            for (int round = 0; round < 6; ++round) {
                result = ioctl(fd, DS_FSC_DUP);
                if (flags & DS_FSC_FAIL_DUP) CHECK(result < 0 && errno == ENOMEM);
                else if (flags & DS_FSC_NO_DUP) CHECK(result < 0 && errno == EOPNOTSUPP);
                else CHECK(!result);
                state = info(fd);
                CHECK(state.owner_is_current == !purpose && state.cred_is_current);
                CHECK(state.log_refs == !!(flags & DS_FSC_LOG) && state.private_valid);
            }
        }
        CHECK(ioctl(fd, DS_FSC_GET_TREE) < 0 && errno == EOPNOTSUPP);
        CHECK(!close(fd));
    }
    boundary();
    puts("USERNS_FSCONTEXT_CASES_PASS ownership=mount/submount/reconfigure dup=success/failure/unsupported legacy=PASS");
}

static unsigned live_namespaces(void)
{
    char text[128] = {0};
    unsigned live;
    int fd = open("/proc/ds_userns_task", O_RDONLY | O_CLOEXEC);
    CHECK(fd >= 0 && read(fd, text, sizeof(text) - 1) > 0);
    CHECK(!close(fd) && sscanf(text, "userns=%u", &live) == 1);
    return live;
}

static void await_namespaces(unsigned expected, const char *boundary_name)
{
    unsigned live = 0;
    unsigned long long start = ds_lifetime_now_ms();
    int quiesced = 0;
    /* Task teardown can queue a credential RCU callback from another RCU
     * callback. One status read drains only callbacks already queued. */
    do {
        live = live_namespaces();
        if (live == expected) {
            printf("FSC_LIFETIME_SETTLED boundary=%s expected=%u waited_ms=%llu\n",
                   boundary_name, expected, ds_lifetime_now_ms() - start);
            return;
        }
        if (!expected && !quiesced) { ds_lifetime_quiesce_cpus(); quiesced = 1; }
        usleep(10000);
    } while (!ds_lifetime_expired(start));
    fprintf(stderr, "FSC_NAMESPACE_LEAK boundary=%s expected=%u actual=%u waited_ms=%llu\n",
            boundary_name, expected, live, ds_lifetime_now_ms() - start);
    ds_lifetime_dump_status();
    CHECK(live == expected);
}

static void send_fd(int socket, int fd)
{
    char byte = 'C';
    struct iovec iov = {&byte, 1};
    union { struct cmsghdr align; char bytes[CMSG_SPACE(sizeof(int))]; } control = {0};
    struct msghdr message = {.msg_iov = &iov, .msg_iovlen = 1,
        .msg_control = control.bytes, .msg_controllen = sizeof(control.bytes)};
    struct cmsghdr *header = CMSG_FIRSTHDR(&message);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(header), &fd, sizeof(fd));
    CHECK(sendmsg(socket, &message, 0) == 1);
}

static int recv_fd(int socket)
{
    char byte;
    struct iovec iov = {&byte, 1};
    union { struct cmsghdr align; char bytes[CMSG_SPACE(sizeof(int))]; } control = {0};
    struct msghdr message = {.msg_iov = &iov, .msg_iovlen = 1,
        .msg_control = control.bytes, .msg_controllen = sizeof(control.bytes)};
    CHECK(recvmsg(socket, &message, MSG_CMSG_CLOEXEC) == 1 && !(message.msg_flags & MSG_CTRUNC));
    struct cmsghdr *header = CMSG_FIRSTHDR(&message);
    CHECK(header && header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS &&
          header->cmsg_len == CMSG_LEN(sizeof(int)));
    int fd;
    memcpy(&fd, CMSG_DATA(header), sizeof(fd));
    return fd;
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "--exec-fd")) {
        struct ds_fsc_info state = info(atoi(argv[2]));
        CHECK(state.owner_is_current && !state.owner_is_initial && !state.cred_is_current);
        CHECK(state.log_refs == 1 && state.private_valid);
        boundary();
        puts("USERNS_FSCONTEXT_EXEC_FD_PASS owner=preserved cred=opener root-file=DENIED");
        return 0;
    }
    await_namespaces(0, "initial");
    parent_context_fd = syscall(SYS_fsopen, "tmpfs", FSOPEN_CLOEXEC);
    CHECK(parent_context_fd >= 0);
    int probe = fixture();
    CHECK(!ioctl(probe, DS_FSC_REAL));
    CHECK(!close(probe));
    for (int round = 0; round < 8; ++round) {
        int sockets[2], status;
        CHECK(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets));
        pid_t pid = fork();
        CHECK(pid >= 0);
        if (!pid) {
            close(sockets[0]);
            initial_user();
            context_cases();
            int held = fixture();
            CHECK(!ioctl(held, DS_FSC_CREATE, DS_FSC_LOG));
            pid_t executed = fork();
            CHECK(executed >= 0);
            if (!executed) {
                char number[32];
                snprintf(number, sizeof(number), "%d", held);
                char *const args[] = {"/userns-fscontext-test", "--exec-fd", number, NULL};
                CHECK(!fcntl(held, F_SETFD, 0));
                execve(args[0], args, NULL);
                CHECK(0 && "context FD exec failed");
            }
            CHECK(waitpid(executed, &status, 0) == executed && WIFEXITED(status) && !WEXITSTATUS(status));
            send_fd(sockets[1], held);
            close(held); close(sockets[1]);
            _exit(0);
        }
        close(sockets[1]);
        int held = recv_fd(sockets[0]);
        CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
        await_namespaces(1, "held-after-exit");
        struct ds_fsc_info state = info(held);
        CHECK(!state.owner_is_current && !state.owner_is_initial && !state.cred_is_current);
        CHECK(state.log_refs == 1 && state.private_valid);
        CHECK(!ioctl(held, DS_FSC_DUP));
        await_namespaces(1, "duplicated-by-parent");
        CHECK(ioctl(held, DS_FSC_GET_TREE) < 0 && errno == EOPNOTSUPP);
        CHECK(!close(held) && !close(sockets[0]));
        await_namespaces(0, "closed");
        printf("FSCONTEXT_ROUND_PASS=%d held-after-exit=1 closed=0\n", round + 1);
    }
    /* All eight children inherited this real initial-user-ns context. None
     * may parse UID=0 or change its phase; the parent must still mount it. */
    mount_api_smoke(parent_context_fd);
    CHECK(!close(parent_context_fd));
    puts("USERNS_FSCONTEXT_TEST_PASS");
    return 0;
}
