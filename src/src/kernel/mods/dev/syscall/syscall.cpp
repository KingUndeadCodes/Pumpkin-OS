#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "syscall.h"
#include "../ramfs/ramfs.h"
#include "../serial/serial.h"
#include "../kb/kb.h"
#include "../tasking/tasking.h"
#include "../paging/paging.h"
#include "../chorus/chorus.h"
#include "../chorus/wav.h"
#include "../chorus/mp3.h"
#include "../port.cpp"

#define SYSCALL_COUNT (sizeof(syscall_table) / sizeof(syscall_fn))
#define MAX_SYSCALL_FDS 16
#define SYS_OPEN_MAX_PATH 256

typedef uint32_t syscall_t;

// fd 0 = stdin (keyboard), fd 1/2 = stdout/stderr (serial), fd >= 3 = real VFS files
static FILE* syscall_fd_table[MAX_SYSCALL_FDS];

// See docs/DOCS.md ("mods/dev/syscall/syscall.cpp -- syscall_fd_table()
// locking"). These bodies run at ring 0 regardless of the caller's ring
// (every syscall traps through int 0x80 first), so a cli-based critical
// section is legal here -- and needed, since real tasking means two tasks
// can genuinely call sys_open()/sys_close() "simultaneously" (one
// preempted mid-scan), which could otherwise hand out the same fd slot to
// both. Claims the slot inside the same critical section as the scan that
// found it, same pattern as stdio.cpp's alloc_fd().
static int alloc_syscall_fd(FILE* f) {
    unsigned long flags = enter_critical();
    for (int i = 3; i < MAX_SYSCALL_FDS; i++) {
        if (!syscall_fd_table[i]) {
            syscall_fd_table[i] = f;
            exit_critical(flags);
            return i;
        }
    }
    exit_critical(flags);
    return -1;
}

// See docs/DOCS.md ("mods/dev/syscall/syscall.cpp -- ring-3 syscall gate
// (Phase 1)"). Ring 0/1 callers are already trusted and unaffected; a
// no-op for them, same as before this existed.
static bool syscall_buf_ok(uint32_t buf, uint32_t size) {
    if (g_current->ring != 3) return true;
    return is_user_accessible((uintptr_t)buf, (size_t)size);
}

syscall_t sys_open(uint32_t path, uint32_t flags, uint32_t, uint32_t, uint32_t) {
    if (g_current->ring == 3) {
        if (!is_user_accessible((uintptr_t)path, SYS_OPEN_MAX_PATH)) return (uint32_t)-1;
        bool terminated = false;
        for (uint32_t i = 0; i < SYS_OPEN_MAX_PATH; i++) {
            if (((const char*)path)[i] == '\0') { terminated = true; break; }
        }
        if (!terminated) return (uint32_t)-1;
    }

    const char* mode = "r";
    if (flags == SYS_O_WRITE) mode = "w";
    else if (flags == SYS_O_APPEND) mode = "a";

    FILE* f = fopen((const char*)path, mode);
    if (!f) return (uint32_t)-1;

    int fd = alloc_syscall_fd(f);
    if (fd < 0) {
        fclose(f);
        return (uint32_t)-1;
    }
    return (uint32_t)fd;
}

// --- blocking stdin (fd 0) support, driven by the keyboard event system ---
// See docs/DOCS.md ("mods/dev/syscall/syscall.cpp — stdin keyboard
// ownership") for why this is a small LIFO stack of readers rather than
// one global: with real task blocking (tasking Phase 3), more than one
// task can legitimately be mid-sys_read on stdin at once. Whichever task
// most recently started reading owns the keyboard exclusively -- the
// same nesting a stack of modal dialogs would have -- until it
// completes, at which point ownership reverts to whichever task (if any)
// was reading before it.
#define MAX_STDIN_DEPTH 8

struct StdinFrame {
    task_t*  waiter;
    char*    buf;
    uint32_t size;
    uint32_t pos;
};

static StdinFrame stdin_stack[MAX_STDIN_DEPTH];
static int stdin_stack_depth = 0;
static int stdin_kb_event_id = -1;

bool stdin_is_reading(void) { return stdin_stack_depth > 0; }

static void stdin_kb_callback(char key, bool shift, bool meta, unsigned char scancode) {
    if (!key) return;
    if (stdin_stack_depth == 0) return;
    StdinFrame* top = &stdin_stack[stdin_stack_depth - 1];
    if (key == '\n') {
        if (top->waiter) task_wake(top->waiter);
        return;
    }
    if (top->pos < top->size - 1) {
        top->buf[top->pos++] = key;
    }
}

// See docs/DOCS.md ("mods/dev/syscall/syscall.cpp -- stdin stack locking").
// stdin_kb_callback() (above) runs from the keyboard IRQ, which pushes/pops
// against this same stack's bookkeeping (stdin_stack_depth, the frame
// contents) from task context with interrupts on -- a keystroke landing
// mid-push/pop here could see a half-initialized frame or a stale depth.
// The IRQ side needs no separate guard: it runs under IF=0 already (a
// standard interrupt gate, no explicit sti anywhere in this call chain), so
// it can't itself be interrupted by another IRQ -- cli-ing out here on the
// task side is what excludes it from these specific windows.
static uint32_t stdin_read_line(char* buf, uint32_t size) {
    if (size == 0) return 0;

    unsigned long flags = enter_critical();
    if (stdin_stack_depth >= MAX_STDIN_DEPTH) {
        exit_critical(flags);
        return 0;
    }

    StdinFrame* frame = &stdin_stack[stdin_stack_depth];
    frame->buf = buf;
    frame->size = size;
    frame->pos = 0;
    frame->waiter = g_current;
    stdin_stack_depth++;

    // Only register once, when the stack goes empty -> non-empty -- every
    // frame shares the one stdin_kb_callback registration (kb_add_event()
    // is already idempotent for a repeat callback), so it must stay
    // registered as long as *any* frame is waiting, not just the top one.
    if (stdin_stack_depth == 1) {
        stdin_kb_event_id = kb_add_event(stdin_kb_callback);
    }
    exit_critical(flags);

    // task_block() yields to another READY task (real concurrency) instead
    // of hlt-spinning until any interrupt fires, and only returns once
    // stdin_kb_callback calls task_wake() on us from the keyboard IRQ once
    // Enter is pressed -- no separate "done" flag to poll anymore. Only
    // the top frame ever receives '\n', so only the top frame's task can
    // ever be woken -- we're guaranteed to still be on top when this
    // returns, since nothing pushed after us could have completed first.
    // Must run outside the critical section above -- it yields to another
    // task, which cli held across a task switch would never allow safely.
    task_block();

    flags = enter_critical();
    stdin_stack_depth--;
    if (stdin_stack_depth == 0) {
        kb_remove_event(stdin_kb_event_id);
        stdin_kb_event_id = -1;
    }
    exit_critical(flags);

    buf[frame->pos] = '\0';
    return frame->pos;
}

syscall_t sys_read(uint32_t fd, uint32_t buf, uint32_t size, uint32_t, uint32_t) {
    if (!syscall_buf_ok(buf, size)) return (uint32_t)-1;
    if (fd == 0) {
        return stdin_read_line((char*)buf, size);
    }
    if (fd >= MAX_SYSCALL_FDS || !syscall_fd_table[fd]) return 0;
    return (uint32_t)fread((void*)buf, 1, size, syscall_fd_table[fd]);
}

syscall_t sys_write(uint32_t fd, uint32_t buf, uint32_t size, uint32_t, uint32_t) {
    if (!syscall_buf_ok(buf, size)) return (uint32_t)-1;
    if (fd == 1 || fd == 2) {
        const char* data = (const char*)buf;
        for (uint32_t i = 0; i < size; i++) {
            write_serial(data[i]);
        }
        return size;
    }
    if (fd >= MAX_SYSCALL_FDS || !syscall_fd_table[fd]) return 0;
    return (uint32_t)fwrite((void*)buf, 1, size, syscall_fd_table[fd]);
}

syscall_t sys_close(uint32_t fd, uint32_t, uint32_t, uint32_t, uint32_t) {
    if (fd >= MAX_SYSCALL_FDS) return (uint32_t)-1;
    // Claim (NULL out) the slot inside the critical section, same idea as
    // alloc_syscall_fd() -- otherwise two concurrent sys_close() calls on
    // the same fd could both pass the null-check before either clears it
    // and both fclose() the same FILE*.
    unsigned long flags = enter_critical();
    FILE* f = syscall_fd_table[fd];
    if (f) syscall_fd_table[fd] = NULL;
    exit_critical(flags);
    if (!f) return (uint32_t)-1;
    fclose(f);
    return 0;
}

syscall_t sys_exit(uint32_t code, uint32_t, uint32_t, uint32_t, uint32_t) {
    (void)code;
    task_exit();
    return 0; // unreachable: task_exit() never returns
}

// Defined in mods/core/wingman/wingman.cpp -- forward-declared here rather
// than pulling in wingman.h's full Window/Surface/WindowManager headers
// into this file, matching the existing layering (dev/ doesn't depend on
// core/). See docs/DOCS.md ("mods/core/wingman/wingman.cpp --
// sys_wingman_present").
extern uint32_t sys_wingman_present(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
extern uint32_t sys_wingman_wait_event(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);

// Fire-and-forget AC97 entry points -- see docs/DOCS.md ("mods/dev/syscall/
// syscall.cpp -- fire-and-forget audio syscalls") for why these exist: both
// chorus_initalize() and play_wav()/play_mp3() are triggered from Wingman UI
// callbacks (MessageBox's "Initialize" button, Explorer's file-open) running
// on the same task that's moving to ring 1, and all three do real AC97 port
// I/O.
syscall_t sys_audio_init(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {
    chorus_initalize();
    return 0;
}

// Copies the caller's buffer into a fresh kernel allocation rather than
// keeping a pointer into the caller's own buffer -- the AC97 IRQ-driven
// refill reads from it for the entire (asynchronous, fire-and-forget)
// playback duration, well past the point this syscall returns, so the
// caller's own buffer (e.g. Explorer's local file-read buffer) can be freed
// immediately after this call regardless of how long playback takes.
// Deliberately not freed here once ownership transfers to playback --
// same as the pre-existing code's own wav_info_t/mp3_info_t structs, which
// were never freed either. This also fixes a real pre-existing bug: the old
// WAV path (mods/core/wingman/apps/explorer/explorer.cpp) called
// free(buffer) immediately after play_wav() returned, even though play_wav()
// itself is asynchronous -- a genuine use-after-free race with the AC97
// refill IRQ for the entire song. See docs/TODO.md for the follow-up item
// (wiring a real completion callback so this copy gets freed once playback
// actually finishes, instead of leaking one buffer per play).
static syscall_t sys_audio_play(uint32_t buf, uint32_t size, bool isMp3) {
    if (!syscall_buf_ok(buf, size)) return (uint32_t)-1;
    if (size == 0) return (uint32_t)-1;
    uint8_t* copy = (uint8_t*)malloc(size);
    if (!copy) return (uint32_t)-1;
    memcpy(copy, (void*)buf, size);
    if (isMp3) {
        struct mp3_info_t* info = read_mp3_info(copy, size);
        if (!info) { free(copy); return (uint32_t)-1; }
        play_mp3(info, 0);
    } else {
        struct wav_info_t* info = read_wav_info(copy, size);
        if (!info) { free(copy); return (uint32_t)-1; }
        play_wav(info, 0);
    }
    return 0;
}

syscall_t sys_audio_play_wav(uint32_t buf, uint32_t size, uint32_t, uint32_t, uint32_t) {
    return sys_audio_play(buf, size, false);
}

syscall_t sys_audio_play_mp3(uint32_t buf, uint32_t size, uint32_t, uint32_t, uint32_t) {
    return sys_audio_play(buf, size, true);
}

const syscall_fn syscall_table[] = {
    sys_open,
    sys_read,
    sys_write,
    sys_exit,
    sys_close,
    sys_wingman_present,
    sys_audio_init,
    sys_audio_play_wav,
    sys_audio_play_mp3,
    sys_wingman_wait_event,
};

/*
mov eax, 0x0 ; syscall number
mov ebx, 0x0 ; arg1
mov ecx, 0x0 ; arg2
mov edx, 0x0 ; arg3
mov esi, 0x0 ; arg4
mov edi, 0x0 ; arg5
int 0x80
*/

extern "C" uint32_t syscall_dispatch(uint32_t syscall_number, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t arg4, uint32_t arg5) {
    if (syscall_number >= SYSCALL_COUNT) {
        serial_write_string("Invalid syscall (syscall: ");
        serial_write_string(itoa(syscall_number, 10), false, NONE);
        serial_write_string(") <", false, NONE);
        uint32_t argvs[] = {arg1, arg2, arg3, arg4, arg5};
        for (uint32_t i = 0; i < 5; i++) {
            serial_write_string(itoa(argvs[i], 10), false, NONE);
            if (i < 4) serial_write_string(", ", false, NONE);
        }
        serial_write_string(">\n", false, NONE);
        return -1; // Invalid syscall
    } else {
        return syscall_table[syscall_number](arg1, arg2, arg3, arg4, arg5);
    }
}
