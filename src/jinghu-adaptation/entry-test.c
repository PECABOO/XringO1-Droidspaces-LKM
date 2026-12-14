#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

static int call(const char *name, long nr, long arg, int expected)
{
	errno = 0;
	long ret = syscall(nr, arg, 0, 0, 0, 0, 0);
	int actual = ret == -1 ? errno : 0;
	printf("%s: ret=%ld errno=%d (%s), expected=%d\n",
		name, ret, actual, strerror(actual), expected);
	return actual != expected;
}

int main(int argc, char **argv)
{
	int loaded = argc > 1 && !strcmp(argv[1], "loaded"), failed = 0;
	prctl(PR_SET_NAME, "ds-entry-test", 0, 0, 0);
	failed += call("unshare(0) passthrough", SYS_unshare, 0, 0);
	failed += call("unshare sentinel", SYS_unshare, 0x44535052,
		loaded ? EUCLEAN : EINVAL);
	failed += call("msgget sentinel", SYS_msgget, 0x44535052,
		loaded ? EUCLEAN : ENOSYS);
	failed += call("semget unhooked entry", SYS_semget, 0x44535052, ENOSYS);
	/* A different argument must keep the stock ENOSYS result. */
	failed += call("shmget passthrough", SYS_shmget, 0, ENOSYS);
	return failed ? 1 : 0;
}
