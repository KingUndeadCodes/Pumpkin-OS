#pragma once
#include <stdint.h>

// See docs/DOCS.md ("mods/dev/gdt/gdt.cpp -- Level 2 -> Level 1 call gate").
// Reached only via a far CALL through the GDT call-gate descriptor
// (selector 0x40) -- level1_gate_entry (callgate.asm) is the actual target,
// this is the C dispatch it calls into once registers are on the stack.
extern "C" uint32_t level1_dispatch(uint32_t op, uint32_t a, uint32_t b, uint32_t c, uint32_t d);
