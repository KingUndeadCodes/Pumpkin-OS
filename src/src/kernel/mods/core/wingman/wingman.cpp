#include "../../dev/chorus/chorus.h"
#include "../../dev/syscall/syscall.h"
#include "../../dev/pit/pit.h"
#include "../../dev/tasking/tasking.h"
#include "../../dev/port.cpp"
#include "./apps/explorer/explorer.h"
#include "./apps/message/message.h"
#include "./apps/widgetdemo/widgetdemo.h"
#include "./headers/wingman.h"

static WindowManager* wm = nullptr;
static size_t bufferSize = 0;

// Ring-buffer capacity for events queued to the input worker task. See docs/DOCS.md ("input queue / worker task").
#define WINGMAN_INPUT_QUEUE_SIZE 32

enum WingmanInputEventType { WINGMAN_EVENT_MOUSE, WINGMAN_EVENT_KEY };

struct WingmanInputEvent {
    WingmanInputEventType type;
    int x, y, dx, dy;
    unsigned char buttons;
    char key;
    bool shift, meta;
    unsigned char scancode;
};

static WingmanInputEvent g_inputQueue[WINGMAN_INPUT_QUEUE_SIZE];
static volatile int g_inputQueueHead = 0;
static volatile int g_inputQueueTail = 0;
static task_t* g_inputWorkerTask = nullptr;

// See docs/DOCS.md ("mods/dev/vbe/vbe.cpp -- hardware double buffering").
// Always a full-frame present now: real page-flipping means the back
// buffer's prior contents are two presents stale, not one, so a partial
// patch would leave the rest of the region wrong the instant it's shown.
// wm->screen is always a complete, current frame regardless of how little
// composite() actually recomputed, so copying all of it here is correct.
void redraw_screen(void) {
    if (wm == nullptr || wm->screen == nullptr) return;
    const color_t* buffer = wm->screen->getBuffer();
    color_t* back = (color_t*)vbe_get_back_buffer();
    memcpy(back, buffer, bufferSize);
    draw_cursor_into_buffer(back, wm->screen->getWidth(), wm->screen->getHeight());
    vbe_flip();
};

// See docs/DOCS.md (same section) -- dirty-rect compositing still narrows
// the blend work in WindowManager::composite(Rect); the present step
// itself can no longer be partial once real page-flipping is in play.
inline void redraw_screen_rect(Rect rect) {
    (void)rect;
    redraw_screen();
};

// Syscall wrapper around redraw_screen() -- see docs/DOCS.md ("mods/core/
// wingman/wingman.cpp -- sys_wingman_present"). redraw_screen() itself
// stays a plain ring-0 function (still called directly from
// initalizeWindowSystem()'s boot-time first paint below, which runs on the
// boot task at ring 0) -- this is only the trap Wingman's own input-worker
// task needs once it's ring 1, since vbe_flip() inside redraw_screen() does
// real port I/O (`outw`), which ring 1's IOPL=0 blocks.
uint32_t sys_wingman_present(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {
    redraw_screen();
    return 0;
}

// What keyboardFunctionWindowManager()/mouseFunctionWindowManager() call
// instead of redraw_screen_rect() directly -- always goes through the
// syscall regardless of the caller's current ring, so this doesn't need to
// change again once the input-worker task actually moves to ring 1 (and
// costs nothing extra at ring 0 today beyond one int 0x80 round trip).
static inline void wingman_present_via_syscall(void) {
    syscall(SYS_NR_WINGMAN_PRESENT, 0, 0, 0, 0, 0);
}

static void keyboardFunctionWindowManager(char key, bool shift, bool meta, unsigned char scancode) {
    // Don't also deliver keystrokes to Wingman while a task owns stdin -- see docs/DOCS.md ("stdin_is_reading() / stdin exclusivity").
    if (stdin_is_reading()) return;
    if (wm == nullptr) return;
    Rect dirty;
    if (wm->handleKeyboardEvent(key, shift, meta, scancode, &dirty)) {
        wingman_present_via_syscall();
    }
};

static void mouseFunctionWindowManager(int x, int y, int dx, int dy, unsigned char buttons) {
    if (wm == nullptr) return;
    const int mouse_x = mouse_get_x();
    const int mouse_y = mouse_get_y();
    // Reset each event; a delegate sets it back if still hovering something clickable.
    set_cursor_id(0);
    Rect dirty;
    if (wm->handleMouseEvent(mouse_x, mouse_y, dx, dy, buttons, &dirty)) {
        // handleMouseEvent() may have just blocked for a while (e.g. the MP3
        // playback branch in explorer.cpp), during which the real mouse
        // kept moving -- re-read its current position rather than reusing
        // x/y, which are still whatever they were when this event started.
        update_mouse_position(mouse_get_x(), mouse_get_y());
        wingman_present_via_syscall();
    } else {
        // See docs/DOCS.md ("mods/core/wingman/wingman.cpp -- cursor
        // duplication during drag") for why this reads the driver's live
        // position instead of the possibly-stale x/y parameters.
        redraw_cursor(wm, mouse_get_x(), mouse_get_y());
    }
    return;
}

// Producer side of the queue drained by the input worker task.
void queueMouseEventForWingman(int x, int y, int dx, int dy, unsigned char buttons) {
    unsigned long flags = enter_critical();
    int next = (g_inputQueueHead + 1) % WINGMAN_INPUT_QUEUE_SIZE;
    if (next != g_inputQueueTail) {
        WingmanInputEvent& e = g_inputQueue[g_inputQueueHead];
        e.type = WINGMAN_EVENT_MOUSE;
        e.x = x; e.y = y; e.dx = dx; e.dy = dy; e.buttons = buttons;
        g_inputQueueHead = next;
    }
    exit_critical(flags);
    if (g_inputWorkerTask) task_wake(g_inputWorkerTask);
}

void queueKeyEventForWingman(char key, bool shift, bool meta, unsigned char scancode) {
    unsigned long flags = enter_critical();
    int next = (g_inputQueueHead + 1) % WINGMAN_INPUT_QUEUE_SIZE;
    if (next != g_inputQueueTail) {
        WingmanInputEvent& e = g_inputQueue[g_inputQueueHead];
        e.type = WINGMAN_EVENT_KEY;
        e.key = key; e.shift = shift; e.meta = meta; e.scancode = scancode;
        g_inputQueueHead = next;
    }
    exit_critical(flags);
    if (g_inputWorkerTask) task_wake(g_inputWorkerTask);
}

// The syscall handler body -- runs at ring 0 regardless of the caller's own
// ring (that's what a trap is), so task_block()/enter_critical() here are
// exactly as safe as they already are for stdin_read_line()'s identical
// block-inside-a-syscall pattern (see docs/DOCS.md, "stdin_read_line() real
// blocking"). See docs/DOCS.md ("mods/core/wingman/wingman.cpp --
// sys_wingman_wait_event") for why the input-worker task's own dequeue loop
// had to move behind a syscall once that task is ring 1: task_block() and
// enter_critical() both do `cli` directly, which ring 1's IOPL=0 blocks
// exactly like IN/OUT. `event_out` is always a local stack variable on the
// input-worker task's own (trusted) stack, never externally supplied, so
// this skips the is_user_accessible() validation sys_read/sys_write use for
// genuinely untrusted ring-3 buffers.
uint32_t sys_wingman_wait_event(uint32_t event_out, uint32_t, uint32_t, uint32_t, uint32_t) {
    // See docs/DOCS.md ("mods/core/wingman/wingman.cpp -- sys_wingman_wait_event()
    // lost-wakeup fix"). The empty-queue check and the TASK_BLOCKED transition
    // used to happen as two separate steps (a plain read, then task_block()
    // internally setting the state) -- queueMouseEventForWingman()/
    // queueKeyEventForWingman() run directly in mouse/keyboard IRQ context
    // (registered via kb_add_event()/mouse_add_event()), so an event could be
    // queued and task_wake() called in the gap between the two, while this
    // task's state was still TASK_RUNNING -- task_wake() only promotes
    // TASK_BLOCKED -> TASK_READY, so that wake is silently a no-op, and the
    // task then blocks anyway on an event that already arrived. Holding
    // enter_critical() (cli) across the check and the state transition closes
    // this: the producer only ever runs from a real hardware IRQ, which
    // cli literally masks, so it cannot observe (or race) this task in the
    // TASK_RUNNING state while the section is held. Duplicates task_block()'s
    // own state-transition lines (rather than calling it with the section
    // still held) so the critical section's exact boundary -- release right
    // before the same `int $0x20` task_block() itself would issue -- is
    // explicit here, instead of threading a held lock through a shared helper
    // every other caller uses lock-free.
    unsigned long flags = enter_critical();
    while (g_inputQueueTail == g_inputQueueHead) {
        sched_lock();
        if (g_current) g_current->state = TASK_BLOCKED;
        sched_unlock();
        exit_critical(flags);
        asm volatile("int $0x20");
        flags = enter_critical();
    }
    WingmanInputEvent e = g_inputQueue[g_inputQueueTail];
    g_inputQueueTail = (g_inputQueueTail + 1) % WINGMAN_INPUT_QUEUE_SIZE;
    exit_critical(flags);
    memcpy((void*)event_out, &e, sizeof(WingmanInputEvent));
    return 0;
}

static void wingman_input_worker_fn(void* arg) {
    while (true) {
        WingmanInputEvent e;
        syscall(SYS_NR_WINGMAN_WAIT_EVENT, (uint32_t)&e, 0, 0, 0, 0);
        if (e.type == WINGMAN_EVENT_MOUSE) mouseFunctionWindowManager(e.x, e.y, e.dx, e.dy, e.buttons);
        else keyboardFunctionWindowManager(e.key, e.shift, e.meta, e.scancode);
    }
}

void wingman_spawn_input_worker(void* stack_mem) {
    // Ring 1, like ring 3, needs its own execution stack distinct from
    // stack_mem/kernel_stack_top (the ESP0 target on a trap back into ring
    // 0) -- see docs/DOCS.md ("mods/dev/tasking/tasking.cpp --
    // ring-transition GDT/TSS"). Kept local here rather than changing this
    // function's own signature/call site in p-kernel.cpp.
    static uint8_t inputWorkerUserStack[KSTACK_SIZE] __attribute__((aligned(16)));
    sched_lock();
    g_inputWorkerTask = task_create(wingman_input_worker_fn, nullptr, stack_mem, true, 1, inputWorkerUserStack + sizeof(inputWorkerUserStack));
    sched_unlock();
}

void initalizeWindowSystem(void) {
    wm = new WindowManager();
    new FileManager(wm);
    // chorus_initalize() sets up the AC97 DMA ring and isn't called automatically at boot -- shown so the user can trigger it manually.
    MessageBox* messageBox = new MessageBox(wm, DialogBoxInformational, "chorus: not initialized; call initalize() first.", 5);
    messageBox->addButton("Initialize", 0xFF605a59, [](void* userdata) {
        (void)userdata;
        // Both the log line and the actual init go through syscalls now --
        // serial_write_string() does raw port I/O (outb) exactly like
        // chorus_initalize() does, and this button callback runs on the
        // input-worker task, which is ring 1. See docs/DOCS.md ("mods/dev/
        // syscall/syscall.cpp -- fire-and-forget audio syscalls", ring-1
        // logging note).
        const char msg[] = "Initializing AC97 Audio Codec...\n";
        syscall(SYS_NR_WRITE, 2 /* fd: serial */, (uint32_t)msg, strlen(msg), 0, 0);
        syscall(SYS_NR_AUDIO_INIT, 0, 0, 0, 0, 0);
    });
    messageBox->addButton("Ignore", rgb(255, 0, 0));
    new WidgetDemo(wm);
    kb_add_event(queueKeyEventForWingman);
    mouse_add_event(queueMouseEventForWingman);
    set_cursor_id(0);
    wm->composite();
    bufferSize = wm->screen->getWidth() * wm->screen->getHeight() * sizeof(color_t);
    redraw_screen();
    return;
}