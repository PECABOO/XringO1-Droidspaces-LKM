/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_PORT_H
#define DS_PORT_H

#include <linux/atomic.h>
#include <linux/jiffies.h>

extern atomic_t ds_pid_live;
extern atomic_t ds_ipc_live;
extern bool ds_pid_ref_trace;
int ds_memfd_init(void);
void ds_memfd_exit(void);
int ds_pid_init(void);
void ds_pid_exit(void);
int ds_pid_wait_for_drain(unsigned long timeout);
void ds_ipc_flush(void);
int ds_port_selftest(void);
int ds_hooks_install(void);
int ds_hooks_prepare(void);

#endif
