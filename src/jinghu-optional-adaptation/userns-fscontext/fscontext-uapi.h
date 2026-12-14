/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DS_FSCONTEXT_UAPI_H
#define DS_FSCONTEXT_UAPI_H
#include <linux/types.h>
#include <linux/ioctl.h>
#define DS_FSC_CREATE _IO('D', 0x61)
#define DS_FSC_DUP _IO('D', 0x62)
#define DS_FSC_INFO _IOR('D', 0x63, struct ds_fsc_info)
#define DS_FSC_REAL _IO('D', 0x64)
#define DS_FSC_GET_TREE _IO('D', 0x65)
#define DS_FSC_SUBMOUNT 1U
#define DS_FSC_RECONFIGURE 2U
#define DS_FSC_FAIL_INIT (1U << 4)
#define DS_FSC_FAIL_DUP (1U << 5)
#define DS_FSC_NO_DUP (1U << 6)
#define DS_FSC_LOG (1U << 7)
#define DS_FSC_LEGACY (1U << 8)
struct ds_fsc_info {
    __u32 owner_is_current;
    __u32 owner_is_initial;
    __u32 cred_is_current;
    __u32 purpose;
    __u32 log_refs;
    __u32 private_valid;
};
#endif
