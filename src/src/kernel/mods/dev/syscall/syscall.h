#ifndef __SYSCALL_H__
#define __SYSCALL_H__

#include <stdint.h>

typedef uint32_t (*syscall_fn)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);

enum {
    SYS_O_READ   = 0,
    SYS_O_WRITE  = 1,
    SYS_O_APPEND = 2,
};

// Indices into syscall_table[] (mods/dev/syscall/syscall.cpp) -- must stay
// in sync with that array's actual order. See docs/DOCS.md ("mods/dev/
// syscall/syscall.h -- named syscall numbers") for why these replaced bare
// integer literals at each call site (wingman.cpp, cursor.cpp,
// explorer.cpp, widgetdemo.cpp, elf.cpp): reordering or inserting a
// syscall_table[] entry used to silently repoint every hardcoded-number
// call site at the wrong handler, with no compiler error.
enum {
    SYS_NR_OPEN               = 0,
    SYS_NR_READ               = 1,
    SYS_NR_WRITE              = 2,
    SYS_NR_EXIT               = 3,
    SYS_NR_CLOSE              = 4,
    SYS_NR_WINGMAN_PRESENT    = 5,
    SYS_NR_AUDIO_INIT         = 6,
    SYS_NR_AUDIO_PLAY_WAV     = 7,
    SYS_NR_AUDIO_PLAY_MP3     = 8,
    SYS_NR_WINGMAN_WAIT_EVENT = 9,
};

uint32_t sys_open(uint32_t path, uint32_t flags, uint32_t, uint32_t, uint32_t);
uint32_t sys_read(uint32_t fd, uint32_t buf, uint32_t size, uint32_t, uint32_t);
uint32_t sys_write(uint32_t fd, uint32_t buf, uint32_t size, uint32_t, uint32_t);
uint32_t sys_exit(uint32_t code, uint32_t, uint32_t, uint32_t, uint32_t);
uint32_t sys_close(uint32_t fd, uint32_t, uint32_t, uint32_t, uint32_t);

extern "C" uint32_t syscall_dispatch(uint32_t syscall_number, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t arg4, uint32_t arg5);

// True for the duration of stdin_read_line()'s blocking wait, so other keyboard
// consumers (e.g. Wingman) know not to also process the same keystrokes.
bool stdin_is_reading(void);

#endif