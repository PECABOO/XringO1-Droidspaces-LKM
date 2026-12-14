// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHILD_STACK_SIZE (1024 * 1024)

struct child_args {
	const char *rootfs;
};

static void report(const char *step)
{
	fprintf(stderr, "CONTAINER_CLONE_STEP %s errno=%d (%s)\n",
		step, errno, strerror(errno));
	fflush(stderr);
}

static int child_main(void *opaque)
{
	struct child_args *args = opaque;
	char path[512];
	char *busybox_argv[] = { (char *)"/bin/busybox", (char *)"id", NULL };
	char *envp[] = { (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin", NULL };
	int ret;

	fprintf(stderr, "CONTAINER_CLONE_CHILD pid=%d uid=%u\n", getpid(), getuid());
	fflush(stderr);
	if (getpid() != 1)
		return 20;
	if (mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL)) {
		report("make-private");
		return 21;
	}
	if (mount(args->rootfs, args->rootfs, NULL, MS_BIND | MS_REC, NULL)) {
		report("bind-rootfs");
		return 22;
	}
	if (snprintf(path, sizeof(path), "%s/old-root", args->rootfs) >=
	    (int)sizeof(path))
		return 23;
	if (mkdir(path, 0755) && errno != EEXIST) {
		report("mkdir-old-root");
		return 24;
	}
	if (chdir(args->rootfs)) {
		report("chdir-rootfs");
		return 25;
	}
	if (syscall(SYS_pivot_root, ".", "old-root")) {
		report("pivot-root");
		return 26;
	}
	if (chdir("/")) {
		report("chdir-new-root");
		return 27;
	}
	if (umount2("/old-root", MNT_DETACH)) {
		report("detach-old-root");
		return 28;
	}
	if (rmdir("/old-root")) {
		report("remove-old-root");
		return 29;
	}
	if (mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL)) {
		report("mount-proc");
		return 30;
	}
	if (mount("sysfs", "/sys", "sysfs",
		  MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL)) {
		report("mount-sysfs");
		return 31;
	}
	ret = execve("/bin/busybox", busybox_argv, envp);
	report("exec-busybox");
	return 32 + ret;
}

int main(int argc, char **argv)
{
	void *stack;
	struct child_args args;
	pid_t pid;
	int status;
	int flags = CLONE_NEWNS | CLONE_NEWPID | CLONE_NEWUTS | CLONE_NEWIPC |
		CLONE_NEWNET | CLONE_NEWCGROUP | SIGCHLD;

	if (argc != 2 || getuid() != 0 || geteuid() != 0) {
		fprintf(stderr, "usage: %s ROOTFS (run as host root)\n", argv[0]);
		return 2;
	}
	args.rootfs = argv[1];
	stack = malloc(CHILD_STACK_SIZE);
	if (!stack)
		return 3;
	pid = clone(child_main, (char *)stack + CHILD_STACK_SIZE, flags, &args);
	if (pid < 0) {
		report("clone");
		free(stack);
		return 4;
	}
	if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status)) {
		fprintf(stderr, "CONTAINER_CLONE_CHILD_FAILED pid=%d status=0x%x\n",
			pid, status);
		free(stack);
		return 5;
	}
	free(stack);
	puts("CONTAINER_NS_CLONE_PIVOT_PROC_SYSFS_PASS");
	return 0;
}
