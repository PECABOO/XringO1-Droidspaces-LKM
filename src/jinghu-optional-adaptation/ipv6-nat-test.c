// SPDX-License-Identifier: GPL-2.0-only
/* Two disposable net namespaces; no routes or firewall rules in Android's netns. */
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

#define PRIVATE "fd7d:4453:2::10"
#define ROUTER "fd7d:4453:1::1"
#define PEER "fd7d:4453:1::2"
#define PORT 47483

static void fail(const char *what)
{
	perror(what);
	exit(1);
}

static void run(char *const argv[])
{
	pid_t pid = fork();
	int status;
	if (pid < 0)
		fail("fork command");
	if (!pid) {
		execv(argv[0], argv);
		_exit(127);
	}
	if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status)) {
		fprintf(stderr, "command failed: %s %s\n", argv[0], argv[1]);
		exit(1);
	}
}

#define IP(...) run((char *const[]){"/system/bin/ip", __VA_ARGS__, NULL})
#define IPT(...) run((char *const[]){"/system/bin/ip6tables", "-t", "nat", __VA_ARGS__, NULL})

static void token(int fd, int writing)
{
	char value = 'R';
	if ((writing ? write(fd, &value, 1) : read(fd, &value, 1)) != 1)
		fail("namespace handshake");
}

static int udp_socket(const char *address, int port)
{
	struct sockaddr_in6 addr = { .sin6_family = AF_INET6, .sin6_port = htons(port) };
	struct timeval timeout = { .tv_sec = 8 };
	int fd = socket(AF_INET6, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		fail("socket");
	if (inet_pton(AF_INET6, address, &addr.sin6_addr) != 1)
		fail("inet_pton");
	if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
	    bind(fd, (struct sockaddr *)&addr, sizeof(addr)))
		fail("UDP bind/timeout");
	return fd;
}

static void peer(int commands, int reports)
{
	int fd, i;
	if (unshare(CLONE_NEWNET))
		fail("peer unshare");
	token(reports, 1);
	token(commands, 0);
	IP("link", "set", "lo", "up");
	IP("link", "set", "ds6peer", "up");
	IP("-6", "addr", "add", PEER "/64", "dev", "ds6peer", "nodad");
	IP("-6", "route", "add", PRIVATE "/128", "via", ROUTER, "dev", "ds6peer");
	fd = udp_socket(PEER, PORT);
	token(reports, 1);
	for (i = 0; i < 2; i++) {
		struct sockaddr_in6 source;
		socklen_t len = sizeof(source);
		char packet[64], observed[INET6_ADDRSTRLEN];
		ssize_t count = recvfrom(fd, packet, sizeof(packet), 0,
					(struct sockaddr *)&source, &len);
		if (count < 0)
			fail("peer recvfrom");
		if (!inet_ntop(AF_INET6, &source.sin6_addr, observed, sizeof(observed)))
			fail("peer inet_ntop");
		printf("peer packet %d source=%s\n", i, observed);
		if (sendto(fd, observed, strlen(observed) + 1, 0,
			   (struct sockaddr *)&source, len) < 0)
			fail("peer sendto");
	}
	close(fd);
	_exit(0);
}

static void exchange(const char *expected)
{
	struct sockaddr_in6 destination = { .sin6_family = AF_INET6, .sin6_port = htons(PORT) };
	char observed[64] = {0};
	int fd = udp_socket(PRIVATE, 0);
	ssize_t count;
	inet_pton(AF_INET6, PEER, &destination.sin6_addr);
	if (sendto(fd, "probe", 6, 0, (struct sockaddr *)&destination, sizeof(destination)) < 0)
		fail("send probe");
	count = recv(fd, observed, sizeof(observed) - 1, 0);
	if (count < 0)
		fail("receive reply");
	close(fd);
	printf("IPv6 peer observed %s; expected %s; reply delivered\n", observed, expected);
	if (strcmp(observed, expected))
		exit(1);
}

int main(void)
{
	int commands[2], reports[2], status;
	pid_t child;
	char child_id[32];
	setbuf(stdout, NULL);
	alarm(35);
	if (unshare(CLONE_NEWNET))
		fail("router unshare");
	if (pipe(commands) || pipe(reports))
		fail("pipe");
	child = fork();
	if (child < 0)
		fail("fork peer");
	if (!child) {
		close(commands[1]);
		close(reports[0]);
		peer(commands[0], reports[1]);
	}
	close(commands[0]);
	close(reports[1]);
	token(reports[0], 0);
	snprintf(child_id, sizeof(child_id), "%d", child);
	IP("link", "add", "ds6r", "type", "veth", "peer", "name", "ds6peer");
	IP("link", "set", "ds6peer", "netns", child_id);
	IP("link", "set", "lo", "up");
	IP("link", "set", "ds6r", "up");
	IP("-6", "addr", "add", ROUTER "/64", "dev", "ds6r", "nodad");
	IP("-6", "addr", "add", PRIVATE "/128", "dev", "lo", "nodad");
	token(commands[1], 1);
	token(reports[0], 0);
	exchange(PRIVATE);
	IPT("-A", "POSTROUTING", "-s", PRIVATE "/128", "-o", "ds6r", "-j", "MASQUERADE");
	exchange(ROUTER);
	IPT("-L", "POSTROUTING", "-n", "-v");
	IPT("-F");
	if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status))
		fail("peer exit");
	puts("IPV6_MASQUERADE_AND_REPLY=PASS");
	return 0;
}
