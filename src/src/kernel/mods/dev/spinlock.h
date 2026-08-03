#ifndef __SPINLOCK_H__
#define __SPINLOCK_H__

// A real hardware-atomic spinlock, safe to call from any CPL -- unlike
// enter_critical()/exit_critical() (mods/dev/port.cpp, cli/sti-based),
// which cannot be called from ring>0 code at all (EFLAGS.IOPL=0 blocks
// cli/sti exactly like IN/OUT, #GP on any CPL>0 caller).
//
// Only safe to use as a drop-in replacement for enter_critical()/
// exit_critical() where the protected state is never touched by a
// hardware IRQ handler -- confirmed true today (by an exhaustive audit of
// every irq_install_handler() call site) for malloc()/free()'s free-list,
// stdio.cpp's file_table[], vfs.cpp's mounts[], and ramfs.cpp's node/
// block/dirent lists, but NOT for state genuinely shared with an IRQ
// handler (the Wingman input queue, AC97's sound_buffer_refilling_info,
// netbuf.h's pools, task_wake()) -- a spinlock alone cannot protect
// against IRQ-handler reentrancy on a single core: if a task holds the
// lock and gets interrupted by an IRQ whose handler also wants it, the
// handler spins forever waiting for a holder that can't resume until the
// handler returns. Those stay cli-based; ring>0 code reaches them only
// through a syscall trap (which runs at ring 0, where cli is legal), never
// directly. See docs/DOCS.md ("mods/dev/spinlock.h").
//
// __sync_lock_test_and_set()/__sync_lock_release() are GCC/Clang builtins
// compiling to a locked bus-atomic exchange (no libgcc/runtime support
// needed, safe in -ffreestanding) -- this is the first spinlock/atomic-CAS
// primitive in this codebase; everything before it was cli-based.
typedef volatile int spinlock_t;

static inline void spinlock_acquire(spinlock_t* lock) {
    // Busy-waits on contention. Correctness-safe on this single-core
    // round-robin scheduler: whoever holds the lock will always eventually
    // be rescheduled and release it, since round-robin is fair and none of
    // these critical sections block or run long. No hlt/yield here for
    // simplicity; task_block()-based waiting would be a nicer future
    // improvement, not required for correctness.
    while (__sync_lock_test_and_set(lock, 1)) {
    }
}

static inline void spinlock_release(spinlock_t* lock) {
    __sync_lock_release(lock);
}

#endif
