/* SPDX-License-Identifier: GPL-2.0-only */
/* Only a checked, position-independent native prologue is copied here. */
.text
.balign 16
.long __kcfi_typeid_ds_userns_mm_init
.global ds_userns_mm_init_original
.type ds_userns_mm_init_original, %function
ds_userns_mm_init_original:
.rept 10
brk #0
.endr
.size ds_userns_mm_init_original, .-ds_userns_mm_init_original
