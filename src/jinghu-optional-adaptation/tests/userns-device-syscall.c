// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

int main(void)
{
	long ret;
	errno = 0;
	ret = syscall(SYS_unshare, CLONE_NEWUSER);
	printf("uid=%u gid=%u unshare=%ld errno=%d (%s)\n",
	       getuid(), getgid(), ret, errno, strerror(errno));
	if (!ret) {
		char link[128];
		ssize_t n = readlink("/proc/self/ns/user", link, sizeof(link) - 1);
		if (n >= 0) { link[n] = 0; printf("user_ns=%s\n", link); }
	}
	return 0;
}
