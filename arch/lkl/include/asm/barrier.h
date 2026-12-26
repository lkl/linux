/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_LKL_BARRIER_H
#define _ASM_LKL_BARRIER_H

/*
 * LKL has one CPU, but its virtio devices run in other host threads, so
 * mb(), dma_mb(), virt_mb() and friends must order the host CPU too.
 * The fence alone does not imply barrier() with Clang.
 */
#define __lkl_fence(order) \
	do { barrier(); __atomic_thread_fence(order); barrier(); } while (0)
#define __mb()	__lkl_fence(__ATOMIC_SEQ_CST)
#define __rmb()	__lkl_fence(__ATOMIC_ACQUIRE)
#define __wmb()	__lkl_fence(__ATOMIC_RELEASE)

#include <asm-generic/barrier.h>

#endif /* _ASM_LKL_BARRIER_H */
