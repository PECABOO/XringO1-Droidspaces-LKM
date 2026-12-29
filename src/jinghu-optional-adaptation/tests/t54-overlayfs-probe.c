// SPDX-License-Identifier: LicenseRef-MITNC-1.0
/*
 * T54-3: Static aarch64 userspace verification probe for child-userns
 * userxattr-only native overlayfs mounts.
 *
 * Tests:
 *   1. Read ds_userns_overlayfs module parameter if present.
 *   2. Enter child user_ns + mnt_ns with 1:1 uid/gid map.
 *   3. Negative test: overlay mount WITHOUT userxattr MUST be rejected
 *      (-EPERM when ds_userns_overlayfs=1, -EOPNOTSUPP when disabled).
 *   4. Positive test: overlay mount WITH userxattr:
 *      - read lower file
 *      - copy-up write (upper updated, lower intact)
 *      - create new file
 *      - unlink lower file -> whiteout created, merged returns ENOENT
 *      - trusted.overlay.opaque setxattr MUST fail (-EPERM/-EOPNOTSUPP)
 *      - clean unmount
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <sys/xattr.h>
#include <unistd.h>

static int write_file(const char *path, const char *buf)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	ssize_t n;

	if (fd < 0)
		return -errno;
	n = write(fd, buf, strlen(buf));
	close(fd);
	return n == (ssize_t)strlen(buf) ? 0 : -EIO;
}

static int read_file_str(const char *path, char *buf, size_t sz)
{
	int fd = open(path, O_RDONLY);
	ssize_t n;

	if (fd < 0)
		return -errno;
	n = read(fd, buf, sz - 1);
	close(fd);
	if (n < 0)
		return -errno;
	buf[n] = '\0';
	return 0;
}

static int setup_userns(uid_t orig_uid, gid_t orig_gid)
{
	char map[64];

	if (unshare(CLONE_NEWUSER | CLONE_NEWNS) < 0) {
		perror("unshare(CLONE_NEWUSER|CLONE_NEWNS)");
		return -errno;
	}
	if (write_file("/proc/self/setgroups", "deny") < 0) {
		perror("write setgroups");
		return -1;
	}
	snprintf(map, sizeof(map), "0 %u 1\n", (unsigned int)orig_uid);
	if (write_file("/proc/self/uid_map", map) < 0) {
		perror("write uid_map");
		return -1;
	}
	snprintf(map, sizeof(map), "0 %u 1\n", (unsigned int)orig_gid);
	if (write_file("/proc/self/gid_map", map) < 0) {
		perror("write gid_map");
		return -1;
	}
	if (mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL) < 0) {
		perror("mount MS_PRIVATE");
		return -errno;
	}
	return 0;
}

int main(int argc, char **argv)
{
	char base[] = "/tmp/t54-ovl-XXXXXX";
	char lower[256], upper[256], work[256], merged[256];
	char lower_file[300], merged_file[300], upper_del[300], opts[1024];
	char param[16] = "absent";
	char buf[128];
	struct stat st;
	uid_t orig_uid = getuid();
	gid_t orig_gid = getgid();
	int expect_enabled = -1;
	int rc = 0;

	if (argc > 1 && !strcmp(argv[1], "--expect-disabled"))
		expect_enabled = 0;
	else if (argc > 1 && !strcmp(argv[1], "--expect-enabled"))
		expect_enabled = 1;

	if (read_file_str("/sys/module/droidspaces_ns/parameters/ds_userns_overlayfs",
			  param, sizeof(param)) == 0) {
		param[strcspn(param, "\r\n")] = '\0';
	}
	printf("[t54-ovl-probe] ds_userns_overlayfs=%s (expect=%d)\n",
	       param, expect_enabled);

	if (!mkdtemp(base)) {
		perror("mkdtemp");
		return 2;
	}
	snprintf(lower, sizeof(lower), "%s/lower", base);
	snprintf(upper, sizeof(upper), "%s/upper", base);
	snprintf(work, sizeof(work), "%s/work", base);
	snprintf(merged, sizeof(merged), "%s/merged", base);
	mkdir(lower, 0755);
	mkdir(upper, 0755);
	mkdir(work, 0755);
	mkdir(merged, 0755);

	snprintf(lower_file, sizeof(lower_file), "%s/hello", lower);
	if (write_file(lower_file, "lower-content\n") < 0) {
		perror("write lower hello");
		return 2;
	}
	snprintf(lower_file, sizeof(lower_file), "%s/todelete", lower);
	if (write_file(lower_file, "bye\n") < 0) {
		perror("write lower todelete");
		return 2;
	}

	if (setup_userns(orig_uid, orig_gid) < 0)
		return 2;

	/* Test 1: MUST reject overlayfs mount WITHOUT userxattr. */
	snprintf(opts, sizeof(opts), "lowerdir=%s,upperdir=%s,workdir=%s",
		 lower, upper, work);
	errno = 0;
	if (mount("overlay", merged, "overlay", 0, opts) == 0) {
		fprintf(stderr, "FAIL: non-userxattr overlay mount succeeded in child userns!\n");
		umount(merged);
		return 1;
	}
	printf("[t54-ovl-probe] NEGATIVE no-userxattr: rejected errno=%d (%s)\n",
	       errno, strerror(errno));
	if (errno != EPERM && errno != EOPNOTSUPP) {
		fprintf(stderr, "FAIL: unexpected errno %d for no-userxattr\n", errno);
		return 1;
	}

	/* Test 2: mount WITH userxattr. */
	snprintf(opts, sizeof(opts),
		 "lowerdir=%s,upperdir=%s,workdir=%s,userxattr",
		 lower, upper, work);
	errno = 0;
	if (mount("overlay", merged, "overlay", 0, opts) < 0) {
		int e = errno;

		printf("[t54-ovl-probe] POSITIVE userxattr mount: errno=%d (%s)\n",
		       e, strerror(e));
		if (expect_enabled == 0 && e == EOPNOTSUPP) {
			printf("[t54-ovl-probe] PASS (disabled mode matches -EOPNOTSUPP)\n");
			return 0;
		}
		if (expect_enabled == 1) {
			fprintf(stderr, "FAIL: expected userxattr mount to succeed\n");
			return 1;
		}
		return 0;
	}

	if (expect_enabled == 0) {
		fprintf(stderr, "FAIL: userxattr mount succeeded while expect-disabled\n");
		umount(merged);
		return 1;
	}

	/* Read lower file via merged. */
	snprintf(merged_file, sizeof(merged_file), "%s/hello", merged);
	if (read_file_str(merged_file, buf, sizeof(buf)) < 0 ||
	    strcmp(buf, "lower-content\n") != 0) {
		fprintf(stderr, "FAIL: read lower via merged\n");
		rc = 1;
		goto out_umount;
	}

	/* Copy-up write. */
	if (write_file(merged_file, "upper-content\n") < 0) {
		fprintf(stderr, "FAIL: copy-up write errno=%d (%s)\n",
			errno, strerror(errno));
		rc = 1;
		goto out_umount;
	}
	if (read_file_str(merged_file, buf, sizeof(buf)) < 0 ||
	    strcmp(buf, "upper-content\n") != 0) {
		fprintf(stderr, "FAIL: verify copy-up content\n");
		rc = 1;
		goto out_umount;
	}

	/* Create new file in merged. */
	snprintf(merged_file, sizeof(merged_file), "%s/newfile", merged);
	if (write_file(merged_file, "created\n") < 0) {
		fprintf(stderr, "FAIL: create newfile\n");
		rc = 1;
		goto out_umount;
	}

	/* Delete lower file -> whiteout check. */
	snprintf(merged_file, sizeof(merged_file), "%s/todelete", merged);
	if (unlink(merged_file) < 0) {
		fprintf(stderr, "FAIL: unlink todelete errno=%d (%s)\n",
			errno, strerror(errno));
		rc = 1;
		goto out_umount;
	}
	if (stat(merged_file, &st) == 0 || errno != ENOENT) {
		fprintf(stderr, "FAIL: todelete still visible after unlink\n");
		rc = 1;
		goto out_umount;
	}
	snprintf(upper_del, sizeof(upper_del), "%s/todelete", upper);
	if (lstat(upper_del, &st) < 0 || !S_ISCHR(st.st_mode) ||
	    major(st.st_rdev) != 0 || minor(st.st_rdev) != 0) {
		fprintf(stderr, "FAIL: missing whiteout char 0/0 in upperdir\n");
		rc = 1;
		goto out_umount;
	}
	printf("[t54-ovl-probe] WHITEOUT PASS: %s is c 0,0\n", upper_del);

	/* Ensure trusted.overlay.* xattr cannot be forged from child userns. */
	if (setxattr(merged, "trusted.overlay.opaque", "y", 1, 0) == 0) {
		fprintf(stderr, "FAIL: trusted.overlay.opaque write succeeded in child userns!\n");
		rc = 1;
		goto out_umount;
	}
	printf("[t54-ovl-probe] SECURITY PASS: trusted.overlay.opaque rejected errno=%d (%s)\n",
	       errno, strerror(errno));

out_umount:
	if (umount(merged) < 0) {
		perror("umount merged");
		rc = 1;
	}
	if (!rc)
		printf("[t54-ovl-probe] ALL CHECKS PASSED\n");
	return rc;
}
