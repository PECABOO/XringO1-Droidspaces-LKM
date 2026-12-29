// SPDX-License-Identifier: LicenseRef-MITNC-1.0
/*
 * t54-idmap-probe.c — Static ARM64 user-space probe for T54-4
 * MOUNT_ATTR_IDMAP / mnt_idmap idmapped_binds on GKI 6.18.21 (CONFIG_USER_NS=n).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef __NR_open_tree
#define __NR_open_tree 428
#endif
#ifndef __NR_move_mount
#define __NR_move_mount 429
#endif
#ifndef __NR_mount_setattr
#define __NR_mount_setattr 442
#endif

#ifndef OPEN_TREE_CLONE
#define OPEN_TREE_CLONE 1
#endif
#ifndef OPEN_TREE_CLOEXEC
#define OPEN_TREE_CLOEXEC O_CLOEXEC
#endif
#ifndef MOVE_MOUNT_F_EMPTY_PATH
#define MOVE_MOUNT_F_EMPTY_PATH 0x00000004
#endif
#ifndef AT_EMPTY_PATH
#define AT_EMPTY_PATH 0x1000
#endif
#ifndef MOUNT_ATTR_IDMAP
#define MOUNT_ATTR_IDMAP 0x00100000
#endif

struct ds_mount_attr {
	uint64_t attr_set;
	uint64_t attr_clr;
	uint64_t propagation;
	uint64_t userns_fd;
};

static int sys_open_tree(int dfd, const char *path, unsigned int flags)
{
	return (int)syscall(__NR_open_tree, dfd, path, flags);
}

static int sys_move_mount(int from_dfd, const char *from_path,
			  int to_dfd, const char *to_path, unsigned int flags)
{
	return (int)syscall(__NR_move_mount, from_dfd, from_path,
			    to_dfd, to_path, flags);
}

static int sys_mount_setattr(int dfd, const char *path, unsigned int flags,
			     struct ds_mount_attr *attr, size_t size)
{
	return (int)syscall(__NR_mount_setattr, dfd, path, flags, attr, size);
}

static int write_file(const char *path, const char *data)
{
	int fd = open(path, O_WRONLY);
	ssize_t n;
	size_t len = strlen(data);

	if (fd < 0)
		return -errno;
	n = write(fd, data, len);
	if (n < 0) {
		int e = -errno;
		close(fd);
		return e;
	}
	close(fd);
	return (size_t)n == len ? 0 : -EIO;
}

static int check_owner(const char *path, uid_t exp_uid, gid_t exp_gid,
		       const char *label)
{
	struct stat st;

	if (stat(path, &st) < 0) {
		fprintf(stderr, "[idmap-probe] FAIL %s: stat(%s) failed: %s\n",
			label, path, strerror(errno));
		return -1;
	}
	printf("[idmap-probe] %s: %s uid=%u gid=%u (expect %u:%u)\n",
	       label, path, st.st_uid, st.st_gid, exp_uid, exp_gid);
	if (st.st_uid != exp_uid || st.st_gid != exp_gid) {
		fprintf(stderr, "[idmap-probe] FAIL %s: mismatch!\n", label);
		return -1;
	}
	return 0;
}

int main(void)
{
	const char *tmp_mnt = "/tmp";
	const char *src_dir = "/tmp/idmap-src";
	const char *dst_dir = "/tmp/idmap-dst";
	const char *src_host = "/tmp/idmap-src/hostfile";
	const char *dst_host = "/tmp/idmap-dst/hostfile";
	const char *dst_new = "/tmp/idmap-dst/newfile";
	const char *src_new = "/tmp/idmap-src/newfile";
	int p2c[2], c2p[2];
	pid_t pid = -1;
	int userns_fd = -1;
	int tree_fd = -1;
	int fd = -1;
	int mounted_tmp = 0;
	int mounted_dst = 0;
	int rc = 1;
	char ch;
	char pathbuf[128];
	struct ds_mount_attr attr;

	setvbuf(stdout, NULL, _IONBF, 0);
	setvbuf(stderr, NULL, _IONBF, 0);
	printf("[idmap-probe] starting T54-4 MOUNT_ATTR_IDMAP probe\n");

	/* Ensure /tmp is a fresh tmpfs (FS_ALLOW_IDMAP). */
	if (mount("tmpfs", tmp_mnt, "tmpfs", 0, "mode=0755,size=16m") == 0) {
		mounted_tmp = 1;
		printf("[idmap-probe] mounted tmpfs on %s\n", tmp_mnt);
	} else {
		printf("[idmap-probe] mount tmpfs on %s skipped/failed: %s\n",
		       tmp_mnt, strerror(errno));
	}

	if (mkdir(src_dir, 0755) < 0 && errno != EEXIST) {
		perror("[idmap-probe] mkdir src_dir");
		goto out;
	}
	if (mkdir(dst_dir, 0755) < 0 && errno != EEXIST) {
		perror("[idmap-probe] mkdir dst_dir");
		goto out;
	}

	/* Step 1: host directory & hostfile owned by 100000:100000. */
	fd = open(src_host, O_CREAT | O_WRONLY | O_TRUNC, 0644);
	if (fd < 0) {
		perror("[idmap-probe] create hostfile");
		goto out;
	}
	if (write(fd, "hello-idmap\n", 12) != 12) {
		perror("[idmap-probe] write hostfile");
		close(fd);
		goto out;
	}
	close(fd);
	if (chown(src_dir, 100000, 100000) < 0 ||
	    chown(src_host, 100000, 100000) < 0) {
		perror("[idmap-probe] chown 100000:100000");
		goto out;
	}
	if (check_owner(src_host, 100000, 100000, "pre-src-hostfile") != 0)
		goto out;

	/* Step 2: create child user_ns with 0 100000 65536 mapping. */
	if (pipe(p2c) < 0 || pipe(c2p) < 0) {
		perror("[idmap-probe] pipe");
		goto out;
	}
	pid = fork();
	if (pid < 0) {
		perror("[idmap-probe] fork");
		goto out;
	}
	if (pid == 0) {
		close(p2c[1]);
		close(c2p[0]);
		if (unshare(CLONE_NEWUSER) < 0) {
			perror("[idmap-probe] child unshare(CLONE_NEWUSER)");
			ch = 'E';
			(void)write(c2p[1], &ch, 1);
			_exit(1);
		}
		ch = 'R';
		(void)write(c2p[1], &ch, 1);
		/* Wait until parent opens ns/user and finishes test. */
		(void)read(p2c[0], &ch, 1);
		_exit(0);
	}
	close(p2c[0]);
	close(c2p[1]);
	if (read(c2p[0], &ch, 1) != 1 || ch != 'R') {
		fprintf(stderr, "[idmap-probe] FAIL child userns unshare\n");
		goto out;
	}
	close(c2p[0]);

	snprintf(pathbuf, sizeof(pathbuf), "/proc/%d/setgroups", pid);
	if (write_file(pathbuf, "deny\n") < 0) {
		/* Ignore if kernel doesn't expose setgroups for this path. */
		printf("[idmap-probe] note: setgroups write returned %s\n", strerror(errno));
	}
	snprintf(pathbuf, sizeof(pathbuf), "/proc/%d/uid_map", pid);
	if (write_file(pathbuf, "0 100000 65536\n") < 0) {
		fprintf(stderr, "[idmap-probe] FAIL write uid_map: %s\n", strerror(errno));
		goto out;
	}
	snprintf(pathbuf, sizeof(pathbuf), "/proc/%d/gid_map", pid);
	if (write_file(pathbuf, "0 100000 65536\n") < 0) {
		fprintf(stderr, "[idmap-probe] FAIL write gid_map: %s\n", strerror(errno));
		goto out;
	}

	snprintf(pathbuf, sizeof(pathbuf), "/proc/%d/ns/user", pid);
	userns_fd = open(pathbuf, O_RDONLY | O_CLOEXEC);
	if (userns_fd < 0) {
		fprintf(stderr, "[idmap-probe] FAIL open %s: %s\n",
			pathbuf, strerror(errno));
		goto out;
	}
	printf("[idmap-probe] child userns pid=%d fd=%d mapped 0 100000 65536\n",
	       pid, userns_fd);

	/* Step 3: open_tree(OPEN_TREE_CLONE) + mount_setattr(MOUNT_ATTR_IDMAP) + move_mount */
	tree_fd = sys_open_tree(AT_FDCWD, src_dir,
				OPEN_TREE_CLONE | OPEN_TREE_CLOEXEC);
	if (tree_fd < 0) {
		fprintf(stderr, "[idmap-probe] FAIL open_tree: %s\n", strerror(errno));
		goto out;
	}
	memset(&attr, 0, sizeof(attr));
	attr.attr_set = MOUNT_ATTR_IDMAP;
	attr.userns_fd = (uint64_t)userns_fd;
	if (sys_mount_setattr(tree_fd, "", AT_EMPTY_PATH, &attr, sizeof(attr)) < 0) {
		fprintf(stderr, "[idmap-probe] FAIL mount_setattr(MOUNT_ATTR_IDMAP): %s\n",
			strerror(errno));
		goto out;
	}
	printf("[idmap-probe] mount_setattr(MOUNT_ATTR_IDMAP) OK\n");

	if (sys_move_mount(tree_fd, "", AT_FDCWD, dst_dir,
			   MOVE_MOUNT_F_EMPTY_PATH) < 0) {
		fprintf(stderr, "[idmap-probe] FAIL move_mount: %s\n", strerror(errno));
		goto out;
	}
	mounted_dst = 1;
	close(tree_fd);
	tree_fd = -1;
	printf("[idmap-probe] move_mount to %s OK\n", dst_dir);

	/* Step 4: verify dst/hostfile is 0:0 while src/hostfile stays 100000:100000 */
	if (check_owner(dst_host, 0, 0, "dst-hostfile") != 0)
		goto out;
	if (check_owner(src_host, 100000, 100000, "src-hostfile") != 0)
		goto out;

	/* Step 5: create dst/newfile as uid 0, verify src/newfile lands as 100000:100000 */
	fd = open(dst_new, O_CREAT | O_WRONLY | O_TRUNC, 0644);
	if (fd < 0) {
		fprintf(stderr, "[idmap-probe] FAIL create %s: %s\n",
			dst_new, strerror(errno));
		goto out;
	}
	if (write(fd, "new-from-idmap\n", 15) != 15) {
		perror("[idmap-probe] write newfile");
		close(fd);
		goto out;
	}
	close(fd);
	if (check_owner(dst_new, 0, 0, "dst-newfile") != 0)
		goto out;
	if (check_owner(src_new, 100000, 100000, "src-newfile") != 0)
		goto out;

	/* Step 6: clean unmount */
	if (umount(dst_dir) < 0) {
		fprintf(stderr, "[idmap-probe] FAIL umount(%s): %s\n",
			dst_dir, strerror(errno));
		goto out;
	}
	mounted_dst = 0;
	printf("[idmap-probe] umount(%s) OK\n", dst_dir);
	rc = 0;

out:
	if (mounted_dst)
		umount(dst_dir);
	if (tree_fd >= 0)
		close(tree_fd);
	if (userns_fd >= 0)
		close(userns_fd);
	if (pid > 0) {
		ch = 'Q';
		(void)write(p2c[1], &ch, 1);
		close(p2c[1]);
		waitpid(pid, NULL, 0);
	}
	if (mounted_tmp)
		umount(tmp_mnt);
	printf("[idmap-probe] T54_IDMAP_PROBE=%s\n", rc == 0 ? "PASS" : "FAIL");
	return rc;
}
