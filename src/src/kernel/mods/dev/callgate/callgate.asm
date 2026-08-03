; Level 2 (ring 3) -> Level 1 (ring 1) call gate entry point. Reached via a
; far CALL through the GDT call-gate descriptor (mods/dev/gdt/gdt.cpp), not
; an interrupt -- no vector/error code is pushed, and EFLAGS is not
; auto-saved/restored the way IRETD does it for the int 0x80 path.
;
; Register-save doubles as level1_dispatch()'s cdecl argument list, same
; trick mods/dev/syscall/syscall.asm's syscall_handler uses -- see its
; comment for the full explanation. eax is deliberately left un-popped so
; level1_dispatch()'s return value (already in eax after `call`) survives to
; the retf.

[extern level1_dispatch]

section .text
global level1_gate_entry

level1_gate_entry:
    push ebp
    push edi
    push esi
    push edx
    push ecx
    push ebx
    push eax
    call level1_dispatch
    add esp, 4
    pop ebx
    pop ecx
    pop edx
    pop esi
    pop edi
    pop ebp
    retf
