// SPDX-License-Identifier: GPL-2.0-only
/* Only disposable namespaces/veths; never changes Android routes or WLAN. */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#define PORT 47521
#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "MACVLAN_FAIL line=%d %s errno=%d (%s)\n", __LINE__, #expr, errno, strerror(errno)); \
    exit(1); \
} } while (0)

static void wait_ok(pid_t child)
{
    int status;
    CHECK(waitpid(child, &status, 0) == child);
    if (!WIFEXITED(status) || WEXITSTATUS(status)) {
        fprintf(stderr, "child=%d status=%#x\n", child, status);
        exit(1);
    }
}

static void run(char *const argv[])
{
    if (getenv("DS_MACVLAN_TRACE")) {
        fputs("IP_CMD", stderr);
        for (unsigned i = 0; argv[i]; i++) fprintf(stderr, " %s", argv[i]);
        fputc('\n', stderr);
    }
    pid_t child = fork();
    CHECK(child >= 0);
    if (!child) { execv(argv[0], argv); _exit(127); }
    wait_ok(child);
}
#define IP(...) run((char *const[]){"/system/bin/ip", __VA_ARGS__, NULL})

static void token(int fd, int writing)
{
    char value = 'R';
    CHECK((writing ? write(fd, &value, 1) : read(fd, &value, 1)) == 1);
}

static void address(int family, int side, int port, struct sockaddr_storage *storage, socklen_t *length)
{
    memset(storage, 0, sizeof(*storage));
    if (family == AF_INET) {
        struct sockaddr_in *a = (void *)storage;
        a->sin_family = AF_INET;
        a->sin_port = htons(port);
        CHECK(inet_pton(AF_INET, side ? "198.18.10.11" : "198.18.10.10", &a->sin_addr) == 1);
        *length = sizeof(*a);
    } else {
        struct sockaddr_in6 *a = (void *)storage;
        a->sin6_family = AF_INET6;
        a->sin6_port = htons(port);
        CHECK(inet_pton(AF_INET6, side ? "fd7d:4453:10::11" : "fd7d:4453:10::10", &a->sin6_addr) == 1);
        *length = sizeof(*a);
    }
}

static int udp_socket(int family, int side)
{
    struct sockaddr_storage a;
    socklen_t length;
    struct timeval timeout = {.tv_sec = 2};
    int fd = socket(family, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    CHECK(fd >= 0);
    CHECK(setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0);
    address(family, side, side ? 0 : PORT, &a, &length);
    CHECK(bind(fd, (void *)&a, length) == 0);
    return fd;
}

static void exchange(int family, int fd, int sender, int blocked)
{
    struct sockaddr_storage a;
    socklen_t length = sizeof(a);
    char data[64] = {0};
    const char *payload = family == AF_INET ? "macvlan-ipv4" : "macvlan-ipv6";
    if (sender) {
        address(family, 0, PORT, &a, &length);
        ssize_t sent = sendto(fd, payload, strlen(payload) + 1, 0, (void *)&a, length);
        CHECK(sent > 0 || (blocked && (errno == EHOSTUNREACH || errno == ENETUNREACH)));
    }
    ssize_t n = recvfrom(fd, data, sizeof(data), 0, (void *)&a, &length);
    if (blocked) {
        CHECK(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EHOSTUNREACH));
        return;
    }
    CHECK(n == (ssize_t)strlen(payload) + 1 && !strcmp(data, payload));
    if (!sender) {
        char observed[INET6_ADDRSTRLEN];
        const void *source = family == AF_INET ? (void *)&((struct sockaddr_in *)&a)->sin_addr
                                               : (void *)&((struct sockaddr_in6 *)&a)->sin6_addr;
        CHECK(inet_ntop(family, source, observed, sizeof(observed)) != NULL);
        CHECK(!strcmp(observed, family == AF_INET ? "198.18.10.11" : "fd7d:4453:10::11"));
        CHECK(sendto(fd, data, n, 0, (void *)&a, length) == n);
    }
}

struct endpoint { int commands[2], reports[2]; pid_t pid; };

static struct endpoint spawn_endpoint(int sender, int blocked)
{
    struct endpoint e;
    CHECK(pipe(e.commands) == 0 && pipe(e.reports) == 0);
    e.pid = fork();
    CHECK(e.pid >= 0);
    if (!e.pid) {
        const char *name = sender ? "dsma" : "dsmb";
        alarm(18);
        close(e.commands[1]); close(e.reports[0]);
        CHECK(unshare(CLONE_NEWNET) == 0);
        token(e.reports[1], 1);  /* netns exists, move our link here */
        token(e.commands[0], 0);
        IP("link", "set", "lo", "up");
        IP("link", "set", "dev", (char *)name, "up");
        IP("addr", "add", sender ? "198.18.10.11/24" : "198.18.10.10/24", "dev", (char *)name);
        IP("-6", "addr", "add", sender ? "fd7d:4453:10::11/64" : "fd7d:4453:10::10/64", "dev", (char *)name, "nodad");
        int v4 = udp_socket(AF_INET, sender), v6 = udp_socket(AF_INET6, sender);
        token(e.reports[1], 1);  /* addresses and sockets are ready */
        token(e.commands[0], 0);
        exchange(AF_INET, v4, sender, blocked);
        exchange(AF_INET6, v6, sender, blocked);
        close(v4); close(v6);
        _exit(0);
    }
    close(e.commands[0]); close(e.reports[1]);
    token(e.reports[0], 0);
    return e;
}

static void move_link(const char *name, pid_t pid)
{
    char target[32];
    snprintf(target, sizeof(target), "%d", pid);
    IP("link", "set", (char *)name, "netns", target);
}

static void run_case(const char *mode, int sibling, int blocked)
{
    struct endpoint peer, guest;
    CHECK(unshare(CLONE_NEWNET) == 0);
    IP("link", "add", "dsmlower", "type", "veth", "peer", "name", "dsmb");
    IP("link", "set", "dsmlower", "up");
    if (sibling) {
        IP("link", "set", "dsmb", "name", "dsmfar");
        IP("link", "set", "dsmfar", "up");
        IP("link", "add", "dsmb", "link", "dsmlower", "type", "macvlan", "mode", (char *)mode);
    }
    IP("link", "add", "dsma", "link", "dsmlower", "type", "macvlan", "mode", (char *)mode);
    IP("link", "set", "dev", "dsma", "mtu", "1400");
    IP("link", "set", "dev", "dsma", "address", "02:44:53:00:10:11");
    peer = spawn_endpoint(0, blocked);
    guest = spawn_endpoint(1, blocked);
    move_link("dsmb", peer.pid); move_link("dsma", guest.pid);
    token(peer.commands[1], 1); token(guest.commands[1], 1);
    token(peer.reports[0], 0); token(guest.reports[0], 0);
    token(peer.commands[1], 1); token(guest.commands[1], 1);
    wait_ok(guest.pid); wait_ok(peer.pid);
    close(peer.commands[1]); close(peer.reports[0]);
    close(guest.commands[1]); close(guest.reports[0]);
    /* Deleting the lower device also exercises cross-netns teardown and
     * avoids depending on when deferred namespace cleanup is scheduled. */
    IP("link", "del", "dsmlower");
    IP("link", "add", "dsmlower", "type", "veth", "peer", "name", "dsmfar");
    IP("link", "set", "dsmlower", "up");
    IP("link", "set", "dsmfar", "up");
    for (int cycle = 0; cycle < 8; cycle++) {
        IP("link", "add", "dsmlife", "link", "dsmlower", "type", "macvlan", "mode", (char *)mode);
        IP("link", "set", "dsmlife", "up");
        IP("link", "del", "dsmlife");
    }
    IP("link", "del", "dsmlower");
    printf("MACVLAN_CASE_PASS mode=%s topology=%s ipv4=PASS ipv6=PASS expected=%s lifecycle_cycles=8\n",
           mode, sibling ? "siblings" : "external-peer", blocked ? "isolated" : "roundtrip");
}

int main(int argc, char **argv)
{
    setbuf(stdout, NULL);
    if (argc == 2 && (!strcmp(argv[1], "--udp-client") || !strcmp(argv[1], "--udp-server"))) {
        int sender = !strcmp(argv[1], "--udp-client");
        int v4 = udp_socket(AF_INET, sender), v6 = udp_socket(AF_INET6, sender);
        alarm(20);
        puts(sender ? "MACVLAN_UDP_CLIENT_READY" : "MACVLAN_UDP_SERVER_READY");
        exchange(AF_INET, v4, sender, 0);
        exchange(AF_INET6, v6, sender, 0);
        close(v4); close(v6);
        puts(sender ? "MACVLAN_CONTAINER_UDP=PASS" : "MACVLAN_PEER_UDP=PASS");
        return 0;
    }
    const struct { const char *mode; int sibling, blocked; } cases[] = {
        {"bridge",0,0}, {"private",0,0}, {"vepa",0,0}, {"passthru",0,0},
        {"bridge",1,0}, {"private",1,1}, {"vepa",1,1},
    };
    int selected = argc == 2 ? atoi(argv[1]) : -1;
    for (unsigned i = 0; i < sizeof(cases)/sizeof(cases[0]); i++) {
        if (selected >= 0 && i != (unsigned)selected) continue;
        pid_t child = fork();
        CHECK(child >= 0);
        if (!child) { alarm(25); run_case(cases[i].mode,cases[i].sibling,cases[i].blocked); _exit(0); }
        wait_ok(child);
    }
    puts(selected >= 0 ? "MACVLAN_SELECTED_CASE=PASS" : "MACVLAN_DUAL_STACK_MODES_AND_ISOLATION=PASS");
    return 0;
}
