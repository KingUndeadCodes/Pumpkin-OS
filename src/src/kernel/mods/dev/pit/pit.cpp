#include "pit.h"
#include "../port.cpp"

volatile uint64_t timer_ticks = 0;

// See docs/DOCS.md ("mods/dev/pit/pit.cpp -- timer_ticks locking"). The
// increment in timer_handler() below never needs its own guard: it runs
// entirely inside IRQ0 (interrupts off for the whole handler, no explicit
// sti anywhere in this call chain), so it always completes as one
// indivisible unit from any other context's point of view. Guarding the
// read here is what actually matters -- it excludes IRQ0 from firing
// mid-read, which is the only way a torn value could be observed.
uint64_t get_timer_ticks(void) {
    unsigned long flags = enter_critical();
    uint64_t ticks = timer_ticks;
    exit_critical(flags);
    return ticks;
}

/* Handles the timer. In this case, it's very simple: We
*  increment the 'timer_ticks' variable every time the
*  timer fires. Rate is whatever pit_init() last programmed
*  (1000Hz if called as recommended, so this is milliseconds
*  since boot rather than the PIT's uninitialized ~18.222Hz default). */
void timer_handler(struct regs *r)
{
    /* Increment our 'tick count' */
    timer_ticks++;
    // scheduler_tick(r);
}

/* Programs PIT channel 0 (ports 0x40/0x43) for the given interrupt rate.
 * Call before enabling interrupts so the very first IRQ0 already ticks at
 * the desired rate. */
void pit_init(uint32_t hz)
{
    uint32_t divisor = PIT_BASE_FREQUENCY / hz;
    outb(0x43, 0x36); // channel 0, lobyte/hibyte access, mode 3 (square wave), binary
    outb(0x40, (uint8_t)(divisor & 0xFF));
    outb(0x40, (uint8_t)((divisor >> 8) & 0xFF));
}

/* Sets up the system clock by installing the timer handler
*  into IRQ0 */
void TimerInit()
{
    /* Installs 'timer_handler' to IRQ0 */
    irq_install_handler(0, timer_handler);
}

void timer_wait(int ticks)
{
    uint64_t eticks;
    eticks = get_timer_ticks() + ticks;
    while(get_timer_ticks() < eticks) asm("hlt");
}
