#ifndef PIT_H
#define PIT_H

#include "../tasking/tasking.h"
#include "../idt/irq.h"
#include "../idt/idt.h"
#include "../console/console.h"
#include <stdint.h>

#define PIT_BASE_FREQUENCY 1193182u

// Ticks since boot. Once pit_init() has been called this many times per
// second, this is directly milliseconds since boot at 1000Hz.
//
// Don't read this directly -- on 32-bit x86 a 64-bit read/increment isn't
// atomic, and timer_handler() below increments it from IRQ0. A reader
// preempted mid-read by that increment can observe a torn value (e.g. old
// low dword + new high dword). Use get_timer_ticks() instead, which
// guards against exactly that. See docs/DOCS.md ("mods/dev/pit/pit.cpp --
// timer_ticks locking").
extern volatile uint64_t timer_ticks;

void pit_init(uint32_t hz);
void TimerInit();
void timer_handler(struct regs *r);
void timer_wait(int ticks);

// cli-based (enter_critical()/exit_critical()) -- legal at ring 0 only.
// Ring-1 Wingman code (or anything else running above ring 0) must not
// call this; read `timer_ticks` directly there instead and accept the
// (rare, cosmetic-only) torn-read risk documented above, same as
// mods/core/wingman/manager.cpp's drag-throttle read already does.
uint64_t get_timer_ticks(void);

#endif
