// SPDX-License-Identifier: GPL-2.0-only
/* Exercise native reboot/memfd trampolines without requesting a reboot. */
#define _GNU_SOURCE
#include <errno.h>
#include <linux/memfd.h>
#include <stdio.h>
#include <sys/syscall.h>
#include <unistd.h>

int main(void)
{
	int i;

	for (i = 0; i < 64; i++) {
		long result;
		int fd;

		errno = 0;
		result = syscall(SYS_reboot, 0, 0, 0, 0);
		if (result != -1 || errno != EINVAL) {
			fprintf(stderr, "reboot trampoline mismatch: result=%ld errno=%d\n",
				result, errno);
			return 1;
		}

		fd = syscall(SYS_memfd_create, "droidspaces-kcfi-smoke", MFD_CLOEXEC);
		if (fd < 0) {
			perror("memfd_create trampoline");
			return 2;
		}
		if (write(fd, "ok", 2) != 2 || close(fd)) {
			perror("memfd trampoline I/O");
			return 3;
		}
	}

	puts("LIVE_REBOOT_TRAMPOLINE_PASS rounds=64");
	puts("LIVE_MEMFD_TRAMPOLINE_PASS rounds=64");
	return 0;
}
