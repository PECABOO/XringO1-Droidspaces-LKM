// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

struct ns_target {
	const char *name;
	int fd;
	int flags;
};

static void report(const char *kind, const char *name)
{
	fprintf(stderr, "SETNS_PROBE %s %s pid=%d\n", kind, name, getpid());
	fflush(stderr);
}

int main(int argc, char **argv)
{
	static struct ns_target targets[] = {
		{ "mnt", -1, CLONE_NEWNS },
		{ "uts", -1, CLONE_NEWUTS },
		{ "ipc", -1, CLONE_NEWIPC },
		{ "pid", -1, CLONE_NEWPID },
		{ "cgroup", -1, CLONE_NEWCGROUP },
		{ "net", -1, CLONE_NEWNET },
	};
	char path[128];
	char *child_argv[] = { (char *)"/bin/busybox", (char *)"id", NULL };
	char *envp[] = { (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin", NULL };
	pid_t pid;
	int status, i;

	if (argc != 2 || getuid() != 0 || geteuid() != 0) {
		fprintf(stderr, "usage: %s HOST_INIT_PID (run as host root)\n", argv[0]);
		return 2;
	}
	for (i = 0; i < (int)(sizeof(targets) / sizeof(targets[0])); i++) {
		snprintf(path, sizeof(path), "/proc/%s/ns/%s", argv[1], targets[i].name);
		targets[i].fd = open(path, O_RDONLY | O_CLOEXEC);
		if (targets[i].fd < 0) {
			fprintf(stderr, "SETNS_PROBE open %s failed: %d %s\n",
				targets[i].name, errno, strerror(errno));
			return 3;
		}
	}
	for (i = 0; i < (int)(sizeof(targets) / sizeof(targets[0])); i++) {
		if (setns(targets[i].fd, 0)) {
			fprintf(stderr, "SETNS_PROBE setns %s failed: %d %s\n",
				targets[i].name, errno, strerror(errno));
			return 4;
		}
		report("entered", targets[i].name);
	}
	for (i = 0; i < (int)(sizeof(targets) / sizeof(targets[0])); i++)
		close(targets[i].fd);
	pid = fork();
	if (pid < 0) {
		report("fork-failed", "pidns");
		return 5;
	}
	if (!pid) {
		report("child", "exec");
		execve(child_argv[0], child_argv, envp);
		fprintf(stderr, "SETNS_PROBE exec failed: %d %s\n", errno,
			strerror(errno));
		_exit(127);
	}
	if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) ||
	    WEXITSTATUS(status)) {
		fprintf(stderr, "SETNS_PROBE child status=0x%x\n", status);
		return 6;
	}
	report("complete", "all");
	return 0;
}
