// SPDX-License-Identifier: GPL-2.0-only
/* Runtime-filled native prologues with the CFI types of the syscall wrappers. */
.text
.balign 16
.long __kcfi_typeid___arm64_sys_ds_memfd_create
.global ds_userns_memfd_create_original
.type ds_userns_memfd_create_original, %function
ds_userns_memfd_create_original:
.rept 10
brk #0
.endr
.size ds_userns_memfd_create_original, .-ds_userns_memfd_create_original
