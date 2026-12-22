/* SPDX-License-Identifier: LGPL-2.1-or-later
 * codec2's heap (fdv_alloc.c). */
#ifndef FDV_ALLOC_H
#define FDV_ALLOC_H

void fdv_arena_reset(void);             /* everything free again */
int fdv_arena_failed(void);             /* 1: an allocation has failed since */

#endif
