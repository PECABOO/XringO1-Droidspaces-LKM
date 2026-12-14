// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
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

static int step_error(const char *step)
{
	int err = errno;
	fprintf(stderr, "DROIDSPACES_INIT_STEP_FAIL %s errno=%d (%s)\n",
		step, err, strerror(err));
	fflush(stderr);
	return -err;
}

static int make_dir(const char *path)
{
	if (!mkdir(path, 0755) || errno == EEXIST)
		return 0;
	return step_error(path);
}

static int init_child(const char *rootfs)
{
	char *argv[] = { (char *)"/bin/busybox", (char *)"sh", (char *)"-c",
		(char *)"echo DROIDSPACES_ROOTFS_EXEC_PASS; id; sleep 2", NULL };
	char *envp[] = { (char *)"PATH=/bin:/sbin:/usr/bin:/usr/sbin", NULL };

	if (getpid() != 1) {
		fprintf(stderr, "DROIDSPACES_INIT_NOT_PID1 pid=%d\n", getpid());
		return 10;
	}
	if (unshare(CLONE_NEWNS))
		return 20 + -step_error("unshare-mount");
	fprintf(stderr, "DROIDSPACES_INIT_STEP_PASS unshare-mount\n");
	if (mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL))
		return 30 + -step_error("make-private");
	if (mount(rootfs, rootfs, NULL, MS_BIND | MS_REC, NULL))
		return 40 + -step_error("bind-rootfs");
	if (chdir(rootfs))
		return 50 + -step_error("chdir-rootfs");
	if (make_dir(".old_root") || make_dir("proc") || make_dir("sys") ||
	    make_dir("run") || make_dir("tmp"))
		return 60;
	if (mount("tmpfs", "dev", "tmpfs", MS_NOSUID | MS_STRICTATIME,
		  "mode=0755,size=1m"))
		return 70 + -step_error("mount-dev-tmpfs");
	if (syscall(SYS_pivot_root, ".", ".old_root"))
		return 80 + -step_error("pivot-root");
	fprintf(stderr, "DROIDSPACES_INIT_STEP_PASS pivot-root\n");
	if (chdir("/"))
		return 90 + -step_error("chdir-new-root");
	if (umount2("/.old_root", MNT_DETACH))
		return 100 + -step_error("detach-old-root");
	if (rmdir("/.old_root"))
		return 110 + -step_error("remove-old-root");
	if (mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL))
		return 120 + -step_error("mount-proc");
	if (mount("sysfs", "/sys", "sysfs",
		  MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL))
		return 130 + -step_error("mount-sysfs");
	if (make_dir("/run/droidspaces") || make_dir("/run/droidspaces/proc") ||
	    make_dir("/run/droidspaces/sys"))
		return 140;
	if (mount("proc", "/run/droidspaces/proc", "proc",
		  MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL))
		return 150 + -step_error("mount-pristine-proc");
	if (mount("sysfs", "/run/droidspaces/sys", "sysfs",
		  MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL))
		return 160 + -step_error("mount-pristine-sysfs");
	fprintf(stderr, "DROIDSPACES_INIT_STEP_PASS pristine-proc-sys\n");
	fflush(stderr);
	execve("/bin/busybox", argv, envp);
	return 170 + -step_error("exec-rootfs-init");
}

int main(int argc, char **argv)
{
	pid_t child;
	int status;
	int flags = CLONE_NEWPID | CLONE_NEWNET | CLONE_NEWCGROUP;

	if (argc != 2 || getuid() != 0 || geteuid() != 0) {
		fprintf(stderr, "usage: %s ROOTFS (run as host root)\n", argv[0]);
		return 2;
	}
	if (unshare(flags))
		return 3 + -step_error("monitor-unshare-pid-net-cgroup");
	fprintf(stderr, "DROIDSPACES_INIT_STEP_PASS monitor-unshare-pid-net-cgroup\n");
	child = fork();
	if (child < 0)
		return 4 + -step_error("fork-pid1");
	if (!child)
		_exit(init_child(argv[1]));
	if (waitpid(child, &status, 0) != child || !WIFEXITED(status) ||
	    WEXITSTATUS(status)) {
		fprintf(stderr, "DROIDSPACES_INIT_CHILD_FAILED pid=%d status=0x%x\n",
			child, status);
		return 5;
	}
	puts("DROIDSPACES_INIT_SEQUENCE_PASS");
	return 0;
}
