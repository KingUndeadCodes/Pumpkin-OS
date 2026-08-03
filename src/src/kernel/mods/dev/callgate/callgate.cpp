#include "callgate.h"
#include "../port.cpp"
#include <string.h>

// See docs/DOCS.md ("mods/dev/gdt/gdt.cpp -- Level 2 -> Level 1 call gate").
// This runs at CPL=1 (the call gate's target ring) -- it can't do raw port
// I/O or serial writes directly, so logging here goes through sys_write
// (fd=2/serial) exactly like Wingman's wm_log() helpers.
static inline void cg_log(const char* msg) {
    syscall(2 /* sys_write */, 2 /* fd: serial */, (uint32_t)msg, strlen(msg), 0, 0);
}

// Mechanism-proof pilot for the call gate itself -- reads its own CS to
// prove the far call actually landed at CPL=1, not silently ring 3 or
// faulted into ring 0. Real Level-1 operations (window create/blit/poll/
// close) are follow-up entries in level1_table[] below, not part of this.
static uint32_t level1_ping(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    (void)a; (void)b; (void)c; (void)d;
    uint16_t cs;
    asm volatile ("mov %%cs, %0" : "=r"(cs));
    uint8_t cpl = cs & 0x3;
    cg_log("callgate: level1_ping entered at CPL=");
    cg_log(itoa(cpl, 10));
    cg_log("\n");
    return 0xCA11DA7E;
}

typedef uint32_t (*level1_fn)(uint32_t, uint32_t, uint32_t, uint32_t);

static const level1_fn level1_table[] = {
    level1_ping,
};

#define LEVEL1_COUNT (sizeof(level1_table) / sizeof(level1_table[0]))

extern "C" uint32_t level1_dispatch(uint32_t op, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    if (op >= LEVEL1_COUNT) {
        cg_log("callgate: invalid op (");
        cg_log(itoa(op, 10));
        cg_log(")\n");
        return (uint32_t)-1;
    }
    return level1_table[op](a, b, c, d);
}
