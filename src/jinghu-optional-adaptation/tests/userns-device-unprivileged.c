// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/mount.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/prctl.h>
#include <unistd.h>

static int write_text(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	ssize_t len = (ssize_t)strlen(text);
	ssize_t written;

	if (fd < 0) {
		int err = errno;
		fprintf(stderr, "open %s failed: %s\n", path, strerror(err));
		sleep(15);
		return -err;
	}
	written = write(fd, text, (size_t)len);
	if (written != len) {
		int err = written < 0 ? errno : EIO;
		fprintf(stderr, "write %s failed: %s\n", path, strerror(err));
		close(fd);
		sleep(15);
		return -err;
	}
	if (close(fd)) {
		int err = errno;
		fprintf(stderr, "close %s failed: %s\n", path, strerror(err));
		sleep(15);
		return -err;
	}
	return 0;
}

static unsigned long long read_cap_eff(void)
{
	char line[256];
	FILE *status = fopen("/proc/self/status", "r");
	unsigned long long value = ~0ULL;

	if (!status)
		return value;
	while (fgets(line, sizeof(line), status)) {
		unsigned long long parsed;
		if (strncmp(line, "CapEff:", 7))
			continue;
		if (sscanf(line + 7, "%llx", &parsed) == 1)
			value = parsed;
		break;
	}
	fclose(status);
	return value;
}

static int read_cap_eff_zero(void)
{
	return read_cap_eff() == 0;
}

static int drop_to_shell(void)
{
	if (getuid() != 2000 || geteuid() != 2000 ||
	    getgid() != 2000 || getegid() != 2000) {
		if (setgroups(0, NULL) && errno != EPERM)
			return -errno;
		if (setresgid(2000, 2000, 2000))
			return -errno;
		if (setresuid(2000, 2000, 2000))
			return -errno;
	}
	/* setresuid() from a root-launched harness makes mm non-dumpable. A real
	 * shell UID process starts dumpable, which affects /proc/<pid> inode owners. */
	if (prctl(PR_SET_DUMPABLE, 1, 0, 0, 0))
		return -errno;
	if (getuid() != 2000 || geteuid() != 2000 ||
	    getgid() != 2000 || getegid() != 2000 || !read_cap_eff_zero() ||
	    prctl(PR_GET_DUMPABLE, 0, 0, 0, 0) != 1)
		return -EPERM;
	{
		int count = getgroups(0, NULL);
		gid_t *groups;
		int i;

		if (count < 0)
			return -errno;
		groups = calloc((size_t)count, sizeof(*groups));
		if (count && !groups)
			return -ENOMEM;
		if (count && getgroups(count, groups) != count) {
			int err = errno ? errno : EIO;
			free(groups);
			return -err;
		}
		for (i = 0; i < count; i++) {
			if (groups[i] == 0) {
				free(groups);
				return -EPERM;
			}
		}
		free(groups);
	}
	return 0;
}

static int check_map(const char *path, unsigned int expected_outside)
{
	char line[128];
	unsigned int inside, outside, length;
	FILE *map = fopen(path, "r");
	int ok;

	if (!map)
		return 0;
	ok = fgets(line, sizeof(line), map) &&
	     sscanf(line, "%u %u %u", &inside, &outside, &length) == 3 &&
	     inside == 0 && outside == expected_outside && length == 1;
	fclose(map);
	return ok;
}

static int write_maps(unsigned int outside_uid, unsigned int outside_gid)
{
	char uid_line[64], gid_line[64];
	int ret;

	snprintf(uid_line, sizeof(uid_line), "0 %u 1\n", outside_uid);
	snprintf(gid_line, sizeof(gid_line), "0 %u 1\n", outside_gid);
	ret = write_text("/proc/self/uid_map", uid_line);
	if (!ret)
		ret = write_text("/proc/self/setgroups", "deny\n");
	if (!ret)
		ret = write_text("/proc/self/gid_map", gid_line);
	return ret;
}

static int check_host_secret(const char *path)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);

	if (fd >= 0) {
		close(fd);
		return -EACCES;
	}
	return errno == EACCES || errno == EPERM ? 0 : -errno;
}

static int fork_checks(const char *secret)
{
	int i;

	for (i = 0; i < 3; i++) {
		pid_t pid = fork();
		int status;

		if (pid < 0)
			return -errno;
		if (!pid)
			_exit(check_host_secret(secret) ? 1 : 0);
		if (waitpid(pid, &status, 0) != pid ||
		    !WIFEXITED(status) || WEXITSTATUS(status))
			return -ECHILD;
	}
	return 0;
}

static int exec_check(const char *secret)
{
	int ret;

	if (getuid() != 0 || geteuid() != 0 || getgid() != 0 || getegid() != 0)
		return 1;
	ret = check_host_secret(secret);
	if (ret)
		return 2;
	puts("USERNS_EXEC_CHILD_PASS");
	return 0;
}

static int exec_checks(const char *self, const char *secret)
{
	pid_t pid = fork();
	int status;

	if (pid < 0)
		return -errno;
	if (!pid) {
		execl(self, self, "--exec-check", secret, (char *)NULL);
		_exit(127);
	}
	if (waitpid(pid, &status, 0) != pid ||
	    !WIFEXITED(status) || WEXITSTATUS(status))
		return -ECHILD;
	puts("USERNS_EXEC_PASS");
	return 0;
}

static int file_contains(const char *path, const char *needle)
{
	char *line = NULL;
	size_t capacity = 0;
	ssize_t length;
	FILE *file = fopen(path, "r");
	int found = 0;

	if (!file)
		return -errno;
	while ((length = getline(&line, &capacity, file)) >= 0) {
		if (length && strstr(line, needle)) {
			found = 1;
			break;
		}
	}
	free(line);
	fclose(file);
	return found;
}

static int mount_checks(const char *mountpoint)
{
	char testfile[512];
	char byte;
	int fd, ret, mounted = 0;
	ssize_t written;
	const char content[] = "userns tmpfs mount\n";

	if (unshare(CLONE_NEWNS)) {
		fprintf(stderr, "mount namespace unshare errno=%d (%s)\n",
			errno, strerror(errno));
		return -errno;
	}
	if (mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL)) {
		fprintf(stderr, "private propagation errno=%d (%s)\n",
			errno, strerror(errno));
		return -errno;
	}
	if (mount("tmpfs", mountpoint, "tmpfs", MS_NOSUID | MS_NODEV,
		  "size=1m,mode=0700")) {
		fprintf(stderr, "tmpfs mount errno=%d (%s)\n", errno,
			strerror(errno));
		return -errno;
	}
	mounted = 1;
	if (snprintf(testfile, sizeof(testfile), "%s/probe", mountpoint) >=
	    (int)sizeof(testfile)) {
		ret = -ENAMETOOLONG;
		goto out;
	}
	fd = open(testfile, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
	if (fd < 0) {
		ret = -errno;
		goto out;
	}
	written = write(fd, content, sizeof(content));
	if (written != (ssize_t)sizeof(content)) {
		ret = written < 0 ? -errno : -EIO;
		close(fd);
		goto out;
	}
	if (close(fd)) {
		ret = -errno;
		goto out;
	}
	fd = open(testfile, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		ret = -errno;
		goto out;
	}
	if (read(fd, &byte, 1) != 1 || byte != content[0]) {
		close(fd);
		ret = -EIO;
		goto out;
	}
	close(fd);
	ret = file_contains("/proc/self/mountinfo", mountpoint);
	if (ret != 1) {
		ret = ret < 0 ? ret : -ENOENT;
		goto out;
	}
	ret = 0;
out:
	if (mounted && umount2(mountpoint, MNT_DETACH) && !ret)
		ret = -errno;
	if (ret) {
		fprintf(stderr, "tmpfs mount regression failed: %s\n",
			strerror(-ret));
		return ret;
	}
	puts("USERNS_TMPFS_MOUNT_PASS host_isolated=1");
	return 0;
}

struct clone_namespace_args {
	const char *secret;
	const char *mountpoint;
};

static int clone_namespace_child(void *opaque)
{
	struct clone_namespace_args *args = opaque;
	char path[512];
	const char content[] = "combined namespace clone\n";
	int fd;

	if (getpid() != 1 || getuid() != 0 || getgid() != 0 ||
	    check_host_secret(args->secret))
		return 20;
	if (!args->mountpoint)
		return 0;
	if (mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL))
		return 21;
	if (mount("tmpfs", args->mountpoint, "tmpfs", MS_NOSUID | MS_NODEV,
		  "size=1m,mode=0700"))
		return 22;
	if (snprintf(path, sizeof(path), "%s/clone-probe", args->mountpoint) >=
	    (int)sizeof(path))
		return 23;
	fd = open(path, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
	if (fd < 0)
		return 24;
	if (write(fd, content, sizeof(content)) != (ssize_t)sizeof(content)) {
		close(fd);
		return 25;
	}
	if (close(fd) || umount2(args->mountpoint, MNT_DETACH))
		return 26;
	return 0;
}

static int clone_namespace_checks(const char *secret, const char *mountpoint)
{
	const size_t stack_size = 1024 * 1024;
	void *stack = malloc(stack_size);
	struct clone_namespace_args args = { secret, mountpoint };
	pid_t pid;
	int status;
	int flags = CLONE_NEWNS | CLONE_NEWPID | CLONE_NEWUTS |
		CLONE_NEWIPC | CLONE_NEWCGROUP | SIGCHLD;

	if (!stack)
		return -ENOMEM;
	pid = clone(clone_namespace_child, (char *)stack + stack_size, flags, &args);
	if (pid < 0) {
		int err = errno;
		free(stack);
		fprintf(stderr, "multi-namespace clone errno=%d (%s)\n",
			err, strerror(err));
		return -err;
	}
	if (waitpid(pid, &status, 0) != pid ||
	    !WIFEXITED(status) || WEXITSTATUS(status)) {
		int result = WIFEXITED(status) ? WEXITSTATUS(status) : -ECHILD;
		free(stack);
		fprintf(stderr, "multi-namespace child status=%d\n", result);
		return -ECHILD;
	}
	free(stack);
	puts("USERNS_MULTI_NS_CLONE_EXIT_PASS pid/mnt/uts/ipc/cgroup");
	return 0;
}

int main(int argc, char **argv)
{
	struct stat st;
	char ns[128];
	ssize_t n;
	int ret, forks = 0, nested = 0, exec_test = 0, clone_ns = 0, i;
	const char *secret = argc >= 2 ? argv[1] : NULL;
	const char *mountpoint = NULL;

	if (argc == 3 && !strcmp(argv[1], "--exec-check"))
		return exec_check(argv[2]);
	for (i = 2; i < argc; i++) {
		if (!strcmp(argv[i], "--fork"))
			forks = 1;
		else if (!strcmp(argv[i], "--nested"))
			nested = 1;
		else if (!strcmp(argv[i], "--exec"))
			exec_test = 1;
		else if (!strcmp(argv[i], "--clone"))
			clone_ns = 1;
		else if (!strncmp(argv[i], "--mount=", 8))
			mountpoint = argv[i] + 8;
		else {
			fprintf(stderr, "unknown option: %s\n", argv[i]);
			return 2;
		}
	}
	if (!secret || argc < 2) {
		fprintf(stderr, "usage: %s HOST_SECRET [--nested] [--fork] [--exec] [--mount=PATH] [--clone]\n", argv[0]);
		return 2;
	}
	if (stat(secret, &st) || st.st_uid != 0 || (st.st_mode & 0777) != 0600) {
		perror("host secret must exist as root:root mode 0600");
		return 3;
	}
	ret = drop_to_shell();
	if (ret) {
		fprintf(stderr, "credential drop failed: %s\n", strerror(-ret));
		return 4;
	}
	printf("PRE_UNSHARE uid=%u euid=%u gid=%u egid=%u cap_eff=0 dumpable=1\n",
	       getuid(), geteuid(), getgid(), getegid());
	if (unshare(CLONE_NEWUSER)) {
		fprintf(stderr, "unshare errno=%d (%s)\n", errno, strerror(errno));
		return 5;
	}
	printf("POST_UNSHARE uid=%u euid=%u gid=%u egid=%u cap_eff=%016llx\n",
	       getuid(), geteuid(), getgid(), getegid(), read_cap_eff());
	n = readlink("/proc/self/ns/user", ns, sizeof(ns) - 1);
	if (n < 0)
		return 6;
	ns[n] = '\0';
	if (!stat("/proc/self/setgroups", &st))
		printf("SETGROUPS_ENTRY mode=%o uid=%u gid=%u\n",
		       st.st_mode & 0777, (unsigned int)st.st_uid,
		       (unsigned int)st.st_gid);
	fflush(stdout);
	ret = write_maps(2000, 2000);
	if (ret) {
		fprintf(stderr, "id map write failed: %s\n", strerror(-ret));
		return 7;
	}
	if (getuid() != 0 || geteuid() != 0 || getgid() != 0 || getegid() != 0 ||
	    !check_map("/proc/self/uid_map", 2000) ||
	    !check_map("/proc/self/gid_map", 2000))
		return 8;
	ret = check_host_secret(secret);
	if (ret) {
		fprintf(stderr, "host secret access boundary failed: %s\n",
			strerror(-ret));
		return 9;
	}
	printf("USERNS_MAP_DAC_PASS namespace=%s uid=0 gid=0\n", ns);
	if (mountpoint) {
		ret = mount_checks(mountpoint);
		if (ret)
			return 15;
	}
	if (clone_ns) {
		ret = clone_namespace_checks(secret, mountpoint);
		if (ret)
			return 16;
	}
	if (nested) {
		if (unshare(CLONE_NEWUSER)) {
			fprintf(stderr, "nested unshare errno=%d (%s)\n", errno,
				strerror(errno));
			return 10;
		}
		ret = write_maps(0, 0);
		if (ret) {
			fprintf(stderr, "nested map write failed: %s\n",
				strerror(-ret));
			return 11;
		}
		if (getuid() != 0 || geteuid() != 0 || getgid() != 0 || getegid() != 0 ||
		    !check_map("/proc/self/uid_map", 0) ||
		    !check_map("/proc/self/gid_map", 0) ||
		    check_host_secret(secret))
			return 12;
		puts("USERNS_NESTED_MAP_DAC_PASS");
	}
	if (forks) {
		ret = fork_checks(secret);
		if (ret) {
			fprintf(stderr, "fork checks failed: %s\n",
				strerror(-ret));
			return 13;
		}
		puts("USERNS_FORK_EXIT_PASS rounds=3");
	}
	if (exec_test) {
		ret = exec_checks(argv[0], secret);
		if (ret) {
			fprintf(stderr, "exec checks failed: %s\n", strerror(-ret));
			return 14;
		}
	}
	return 0;
}
