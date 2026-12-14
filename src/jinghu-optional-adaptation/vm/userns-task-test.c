// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/capability.h>
#include <linux/sched.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/fsuid.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef DS_USERNS_FORK
#include <pthread.h>

static void *thread_boundary(void *unused)
{
    (void)unused;
    /* All credential checks also execute through the real kernel paths. */
    if (getuid() || geteuid() || open("/data/host-root-secret", O_RDONLY) >= 0)
        return (void *)1;
    return NULL;
}
#endif

#define CHECK(test) do { if (!(test)) { fprintf(stderr, "FAIL line=%d %s errno=%d\n", __LINE__, #test, errno); _exit(1); } } while (0)

static int write_map(const char *path, const char *data)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t result = write(fd, data, strlen(data));
    int error = errno;
    close(fd);
    errno = error;
    return result == (ssize_t)strlen(data) ? 0 : -1;
}

static void child(int socket)
{
    CHECK(!setgroups(0, NULL));
    CHECK(!setgid(1000));
    CHECK(!setuid(1000));
    /* setuid clears dumpability, which changes /proc/self file ownership. */
    CHECK(!prctl(PR_SET_DUMPABLE, 1));
    CHECK(getuid() == 1000);
    CHECK(!unshare(CLONE_NEWUSER));
    CHECK(getuid() == 65534 && geteuid() == 65534);
    CHECK(getgid() == 65534 && getegid() == 65534);
    CHECK(write_map("/proc/self/uid_map", "0 0 1\n") < 0 && errno == EPERM);
    CHECK(!write_map("/proc/self/uid_map", "0 1000 1\n"));
    CHECK(write_map("/proc/self/gid_map", "0 1000 1\n") < 0 && errno == EPERM);
    CHECK(!write_map("/proc/self/setgroups", "deny\n"));
    CHECK(!write_map("/proc/self/gid_map", "0 1000 1\n"));
    CHECK(!getuid() && !geteuid() && !getgid() && !getegid());
    CHECK(!setuid(0));
    CHECK(!setgid(0));
    CHECK(!setreuid(0, 0) && !setregid(0, 0));
    CHECK(!setresuid(0, 0, 0) && !setresgid(0, 0, 0));
    uid_t ruid, euid, suid;
    gid_t rgid, egid, sgid;
    CHECK(!getresuid(&ruid, &euid, &suid) && !ruid && !euid && !suid);
    CHECK(!getresgid(&rgid, &egid, &sgid) && !rgid && !egid && !sgid);
    CHECK(setfsuid(0) == 0 && setfsuid(-1) == 0);
    CHECK(setfsgid(0) == 0 && setfsgid(-1) == 0);
    CHECK(setuid(1) < 0 && errno == EINVAL);
    CHECK(setgid(1) < 0 && errno == EINVAL);
    CHECK(setgroups(0, NULL) < 0 && errno == EPERM);
    CHECK(getgroups(0, NULL) == 0);
    CHECK(write_map("/proc/self/setgroups", "allow\n") < 0 && errno == EPERM);
    int file = open("/data/host-root-secret", O_RDONLY);
    CHECK(file < 0 && errno == EACCES);
    file = open("/data/ordinary-user-file", O_WRONLY);
    CHECK(file >= 0 && write(file, "private task\n", 13) == 13);
    close(file);
    CHECK(unshare(CLONE_NEWNS) < 0 && errno == EOPNOTSUPP);
#ifdef DS_USERNS_FORK
    const unsigned long denied_ns[] = {CLONE_NEWNS, CLONE_NEWTIME};
    for (unsigned i = 0; i < sizeof(denied_ns)/sizeof(denied_ns[0]); i++) {
        struct clone_args request = {.flags = denied_ns[i], .exit_signal = SIGCHLD};
        long result = syscall(SYS_clone3, &request, sizeof(request));
        if (!result) _exit(99);
        if (result > 0) { int status; waitpid(result, &status, 0); }
        CHECK(result < 0 && (errno == EOPNOTSUPP || errno == EINVAL));
    }
    for (int round = 0; round < 6; round++) {
        int status;
        pid_t forked = fork();
        CHECK(forked >= 0);
        if (!forked) {
            CHECK(!getuid() && !geteuid() && !getgid() && !getegid());
            CHECK(open("/data/host-root-secret", O_RDONLY) < 0 && errno == EACCES);
            int own = open("/data/ordinary-user-file", O_RDONLY);
            CHECK(own >= 0); close(own);
            char *const command[] = {"/userns-task-test", "--exec-child", NULL};
#ifdef DS_USERNS_EXEC
            execve(command[0], command, NULL);
            CHECK(0 && "execve should not return");
#else
            CHECK(execve(command[0], command, NULL) < 0 && errno == EOPNOTSUPP);
#endif
            _exit(0);
        }
        CHECK(waitpid(forked, &status, 0) == forked && WIFEXITED(status) && !WEXITSTATUS(status));
    }
    pthread_t thread;
    void *thread_result = (void *)1;
    CHECK(!pthread_create(&thread, NULL, thread_boundary, NULL));
    CHECK(!pthread_join(thread, &thread_result) && thread_result == NULL);
    puts("USERNS_FORK_THREAD_BOUNDARY_PASS");
#else
    CHECK(fork() < 0 && errno == EOPNOTSUPP);
#endif
    char *const args[] = {"/bin/true", NULL};
#ifdef DS_USERNS_EXEC
    int blocked_status;
    pid_t blocked = fork();
    CHECK(blocked >= 0);
    if (!blocked) {
        char *const privileged[] = {"/bin/suid-busybox", "true", NULL};
        CHECK(execve(privileged[0], privileged, NULL) < 0 && errno == EPERM);
        _exit(0);
    }
    CHECK(waitpid(blocked, &blocked_status, 0) == blocked && WIFEXITED(blocked_status) && !WEXITSTATUS(blocked_status));
    puts("USERNS_EXEC_SETID_DENIED_PASS");
    (void)args;
#else
    CHECK(syscall(SYS_execve, args[0], args, NULL) < 0 && errno == EOPNOTSUPP);
#endif
    int map = open("/proc/self/uid_map", O_RDONLY | O_CLOEXEC);
    CHECK(map >= 0);
    char byte = 'F';
    struct iovec iov = {.iov_base = &byte, .iov_len = 1};
    union { struct cmsghdr align; char data[CMSG_SPACE(sizeof(int))]; } control = {0};
    struct msghdr message = {.msg_iov = &iov, .msg_iovlen = 1,
        .msg_control = control.data, .msg_controllen = sizeof(control.data)};
    struct cmsghdr *header = CMSG_FIRSTHDR(&message);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(header), &map, sizeof(map));
    CHECK(sendmsg(socket, &message, 0) == 1);
    close(map);
    close(socket);
    _exit(0);
}

static unsigned effective_caps(void)
{
    struct __user_cap_header_struct header = {_LINUX_CAPABILITY_VERSION_3, 0};
    struct __user_cap_data_struct data[2] = {0};
    CHECK(!syscall(SYS_capget, &header, data));
    return data[0].effective;
}

static void multi_identity_test(void)
{
    int sockets[2], status;
    CHECK(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets));
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (!pid) {
        char byte = 'R';
        close(sockets[0]);
        CHECK(!setgroups(0, NULL) && !setgid(1000) && !setuid(1000));
        CHECK(!prctl(PR_SET_DUMPABLE, 1));
        CHECK(!unshare(CLONE_NEWUSER));
        CHECK(write(sockets[1], &byte, 1) == 1 && read(sockets[1], &byte, 1) == 1);
        CHECK(!getuid() && !geteuid());
        CHECK(effective_caps() & (1U << CAP_SETUID));
        CHECK(!setresuid(-1, 1, -1) && geteuid() == 1);
        CHECK(!effective_caps());
        CHECK(!setresuid(-1, 0, -1) && !geteuid());
        CHECK(effective_caps() & (1U << CAP_SETUID));
        CHECK(setfsuid(1) == 0 && setfsuid(-1) == 1);
        CHECK(!(effective_caps() & (1U << CAP_DAC_OVERRIDE)));
        CHECK(setfsuid(0) == 1 && setfsuid(-1) == 0);
        CHECK(effective_caps() & (1U << CAP_DAC_OVERRIDE));
        CHECK(!setuid(1) && getuid() == 1 && geteuid() == 1);
        CHECK(!effective_caps());
        CHECK(setuid(0) < 0 && errno == EPERM);
        CHECK(open("/data/host-root-secret", O_RDONLY) < 0 && errno == EACCES);
#ifdef DS_USERNS_FORK
        pid_t dropped = fork();
        CHECK(dropped >= 0);
        if (!dropped) {
            CHECK(getuid() == 1 && geteuid() == 1 && !effective_caps());
            CHECK(setuid(0) < 0 && errno == EPERM);
            CHECK(open("/data/host-root-secret", O_RDONLY) < 0 && errno == EACCES);
            _exit(0);
        }
        CHECK(waitpid(dropped, &status, 0) == dropped && WIFEXITED(status) && !WEXITSTATUS(status));
        puts("USERNS_FORK_DROPPED_CREDENTIALS_PASS");
#endif
        close(sockets[1]);
        _exit(0);
    }
    close(sockets[1]);
    char byte, path[128];
    CHECK(read(sockets[0], &byte, 1) == 1);
    snprintf(path, sizeof(path), "/proc/%d/uid_map", pid);
    CHECK(!write_map(path, "0 1000 2\n"));
    snprintf(path, sizeof(path), "/proc/%d/setgroups", pid);
    CHECK(!write_map(path, "deny\n"));
    snprintf(path, sizeof(path), "/proc/%d/gid_map", pid);
    CHECK(!write_map(path, "0 1000 2\n"));
    CHECK(write(sockets[0], &byte, 1) == 1);
    CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
    close(sockets[0]);
    puts("MULTI_ID_CAPABILITY_DROP_PASS");
}

int main(int argc, char **argv)
{
#ifdef DS_USERNS_EXEC
    if (argc == 2 && !strcmp(argv[1], "--exec-child")) {
        CHECK(!getuid() && !geteuid() && !getgid() && !getegid());
        CHECK(effective_caps() & (1U << CAP_SETUID));
        CHECK(open("/data/host-root-secret", O_RDONLY) < 0 && errno == EACCES);
        int own = open("/data/ordinary-user-file", O_RDONLY);
        CHECK(own >= 0); close(own);
        CHECK(unshare(CLONE_NEWNS) < 0 && errno == EOPNOTSUPP);
        puts("USERNS_ORDINARY_EXEC_BOUNDARY_PASS");
        return 0;
    }
#else
    (void)argc; (void)argv;
#endif
    for (int round = 0; round < 8; ++round) {
        int sockets[2], status;
        CHECK(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets));
        pid_t pid = fork();
        CHECK(pid >= 0);
        if (!pid) { close(sockets[0]); child(sockets[1]); }
        close(sockets[1]);
        char byte;
        struct iovec iov = {.iov_base = &byte, .iov_len = 1};
        union { struct cmsghdr align; char data[CMSG_SPACE(sizeof(int))]; } control;
        struct msghdr message = {.msg_iov = &iov, .msg_iovlen = 1,
            .msg_control = control.data, .msg_controllen = sizeof(control.data)};
        CHECK(recvmsg(sockets[0], &message, MSG_CMSG_CLOEXEC) == 1);
        struct cmsghdr *header = CMSG_FIRSTHDR(&message);
        CHECK(header && header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS);
        int map;
        memcpy(&map, CMSG_DATA(header), sizeof(map));
        CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
        char data[256] = {0};
        CHECK(read(map, data, sizeof(data) - 1) > 0);
        CHECK(strstr(data, "1000"));
        close(map);
        close(sockets[0]);
        printf("TASK_ROUND_PASS=%d map-after-exit=OK root-file=DENIED\n", round + 1);
    }
    multi_identity_test();
    puts("USERNS_TASK_TEST_PASS");
    return 0;
}
