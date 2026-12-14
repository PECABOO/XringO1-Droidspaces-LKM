/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_VM_LIFETIME_WAIT_H
#define DS_VM_LIFETIME_WAIT_H
#include <stdio.h>
#include <fcntl.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>
/* Native teardown can cascade through asynchronous queues. Keep exact object
 * expectations and a finite monotonic retry budget; never accept a leak. */
#define DS_LIFETIME_TIMEOUT_MS 5000ULL
static unsigned long long ds_lifetime_now_ms(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time)) { perror("clock_gettime"); _exit(1); }
    return (unsigned long long)time.tv_sec * 1000ULL + time.tv_nsec / 1000000ULL;
}
static int ds_lifetime_expired(unsigned long long start)
{
    return ds_lifetime_now_ms() - start >= DS_LIFETIME_TIMEOUT_MS;
}
static void ds_lifetime_quiesce_cpus(void)
{
    cpu_set_t saved, single;
    unsigned visited = 0;
    if (sched_getaffinity(0, sizeof(saved), &saved)) { perror("sched_getaffinity"); _exit(1); }
    /* CONFIG_MMU_LAZY_TLB_REFCOUNT=y permits an idle/kernel thread to retain
     * an exited mm (mm_users=0, mm_count=1) indefinitely. Execute userspace on
     * each allowed CPU, then restore this test process's original affinity.
     * Never drop an mm reference or rewrite the kernel object's count. */
    for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
        if (!CPU_ISSET(cpu, &saved)) continue;
        CPU_ZERO(&single); CPU_SET(cpu, &single);
        if (sched_setaffinity(0, sizeof(single), &single)) { perror("sched_setaffinity"); _exit(1); }
        ++visited;
    }
    if (sched_setaffinity(0, sizeof(saved), &saved)) { perror("restore affinity"); _exit(1); }
    printf("LIFETIME_LAZY_MM_QUIESCE cpus=%u\n", visited);
}
static void ds_lifetime_dump_status(void)
{
    const char *paths[] = {"/proc/ds_userns_task", "/proc/ds_userns_fscontext", "/proc/ds_userns_mntlife", "/proc/ds_userns_mnttree"};
    for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        int fd = open(paths[i], O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            char buffer[8192];
            ssize_t length = read(fd, buffer, sizeof(buffer));
            dprintf(2, "BEFORE_EXIT %s\n", paths[i]);
            if (length > 0) {
                ssize_t written = write(2, buffer, (size_t)length);
                if (written < 0) perror("diagnostic write");
            }
            close(fd);
        }
    }
}
#endif
