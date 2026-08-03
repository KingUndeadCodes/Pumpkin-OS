#include "gdt.h"
#include <string.h>

// A second, C++-built GDT superseding the bootloader's -- the bootloader's can't host a
// TSS descriptor, since a TSS needs &g_tss, a C++ address that doesn't exist at boot time.
struct GDTEntry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  base_high;
} __attribute__((packed));

struct GDTPointer {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed));

// Same 8 bytes as GDTEntry, split differently -- a call gate is a code
// pointer + target selector + privilege check, not a segment. See
// docs/DOCS.md ("mods/dev/gdt/gdt.cpp -- Level 2 -> Level 1 call gate").
struct CallGateEntry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t  param_count;   // dwords copied from caller stack; 0 -- args go in registers, like syscalls
    uint8_t  access;
    uint16_t offset_high;
} __attribute__((packed));

struct TSS {
    uint32_t prev_tss;
    uint32_t esp0;
    uint32_t ss0;
    uint32_t esp1, ss1, esp2, ss2;
    uint32_t cr3;
    uint32_t eip, eflags;
    uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi;
    uint32_t es, cs, ss, ds, fs, gs;
    uint32_t ldt;
    uint16_t trap;
    uint16_t iomap_base;
} __attribute__((packed));

struct GDTEntry GDT[9];
struct GDTPointer _GDTPointer;
static struct TSS g_tss;

extern "C" void GDTLoad();
extern "C" void level1_gate_entry();  // mods/dev/callgate/callgate.asm

static void GDTSetEntry(int idx, uint32_t base, uint32_t limit, uint8_t access, uint8_t granularity) {
    GDT[idx].base_low    = base & 0xFFFF;
    GDT[idx].base_mid    = (base >> 16) & 0xFF;
    GDT[idx].base_high   = (base >> 24) & 0xFF;
    GDT[idx].limit_low   = limit & 0xFFFF;
    GDT[idx].granularity = (granularity & 0xF0) | ((limit >> 16) & 0x0F);
    GDT[idx].access      = access;
}

// See docs/DOCS.md ("mods/dev/gdt/gdt.cpp -- Level 2 -> Level 1 call gate")
// for the descriptor encoding and why this reuses GDT[]'s storage instead of
// a separate array.
static void GDTSetCallGate(int idx, uint16_t selector, uint32_t offset, uint8_t dpl, uint8_t param_count) {
    struct CallGateEntry* gate = (struct CallGateEntry*)&GDT[idx];
    gate->offset_low   = offset & 0xFFFF;
    gate->offset_high  = (offset >> 16) & 0xFFFF;
    gate->selector      = selector;
    gate->param_count  = param_count & 0x1F;
    gate->access        = 0x80 | ((dpl & 0x3) << 5) | 0x0C; // P=1, DPL, S=0, type=0xC (32-bit call gate)
}

void GDTInstall(void) {
    GDTSetEntry(0, 0, 0, 0x00, 0x00);                    // null
    GDTSetEntry(1, 0, 0xFFFFF, 0x9A, 0xC0);               // 0x08 ring0 code
    GDTSetEntry(2, 0, 0xFFFFF, 0x92, 0xC0);               // 0x10 ring0 data
    GDTSetEntry(3, 0, 0xFFFFF, 0xBA, 0xC0);               // 0x18 ring1 code
    GDTSetEntry(4, 0, 0xFFFFF, 0xB2, 0xC0);               // 0x20 ring1 data
    GDTSetEntry(5, 0, 0xFFFFF, 0xFA, 0xC0);               // 0x28 ring3 code
    GDTSetEntry(6, 0, 0xFFFFF, 0xF2, 0xC0);               // 0x30 ring3 data
    GDTSetEntry(7, 0, 0, 0x89, 0x00);                     // 0x38 TSS -- base/limit patched by TSSInstall()
    GDTSetCallGate(8, 0x18, (uint32_t)level1_gate_entry, 3, 0); // 0x40 Level 2 -> Level 1 call gate

    _GDTPointer.limit = sizeof(GDT) - 1;
    _GDTPointer.base = (uint32_t)&GDT;
    GDTLoad();
}

void TSSInstall(void) {
    memset(&g_tss, 0, sizeof(g_tss));
    g_tss.ss0 = 0x10;
    g_tss.esp0 = 0; // patched by tasking.cpp on every context switch once tasks exist
    g_tss.ss1 = 0x21; // ring1 data -- target ring for the Level2->Level1 call gate
    g_tss.esp1 = 0;   // patched by tasking.cpp for ring-3 tasks, same as esp0
    g_tss.iomap_base = sizeof(struct TSS);

    GDTSetEntry(7, (uint32_t)&g_tss, sizeof(struct TSS) - 1, 0x89, 0x00);

    asm volatile ("ltr %%ax" :: "a"((uint16_t)0x38));
}

// Called every context switch so esp0 is valid before any interrupt can catch a ring>0 task running.
void GDTSetKernelStack(uint32_t esp0) {
    g_tss.esp0 = esp0;
}

// Called every context switch (for ring-3 tasks only) so esp1 is valid
// before a Level2->Level1 call gate transition can catch this task running.
// See docs/DOCS.md ("mods/dev/gdt/gdt.cpp -- Level 2 -> Level 1 call gate").
void GDTSetRing1Stack(uint32_t esp1) {
    g_tss.esp1 = esp1;
}
