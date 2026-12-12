#include "include/stdlib.h"
#include "../../dev/serial/serial.h"
#include "../../dev/spinlock.h"
#include "../../dev/port.cpp"

// See docs/DOCS.md ("mods/dev/spinlock.h") -- malloc/free's free-list is
// confirmed touched only by task context, never an IRQ handler, so a
// spinlock (not cli/sti) is sufficient and, unlike enter_critical(), also
// safe to call from ring>0 code.
static spinlock_t g_malloc_lock = 0;

// Divide Functions
div_t div(int numerator, int denominator) {
    div_t div;
    div.quot = numerator / denominator;
    div.rem = numerator % denominator;
    return div;
}

// See docs/DOCS.md ("mods/std/stdlib.cpp -- ring-safe panic path"). raw
// port I/O (serial_write_string()) and `hlt` are both CPL0-only -- illegal
// above ring 0, exactly like the raw outb/inb elf_log()'s own comment
// documents faulting on. free()'s double-free check is reachable from
// ring 1 today (elf.cpp calls free(stack)/free(buffer) from the ring-1
// input-worker task while loading an ELF), so a double-free hit from there
// used to turn a diagnosable panic message into an unhandled #GP before
// the message ever got out. Checks CPL directly via %cs (not g_current's
// ring field) so this works even before tasking is initialized, since
// abort() also has to handle very-early boot failures. Ring 1+ callers are
// guaranteed the int 0x80 gate is already installed -- you can't reach any
// ring above 0 without the ring-transition machinery (which installs it)
// having already run first.
static void panic_log(const char* msg) {
    uint16_t cs;
    asm volatile ("mov %%cs, %0" : "=r"(cs));
    if ((cs & 3) == 0) {
        serial_write_string(msg);
    } else {
        syscall(2 /* sys_write */, 2 /* fd: serial */, (uint32_t)msg, strlen(msg), 0, 0);
    }
}

__attribute__((__noreturn__)) void abort(void) {
	panic_log("kernel: panic: abort()\n");
    uint16_t cs;
    asm volatile ("mov %%cs, %0" : "=r"(cs));
    if ((cs & 3) == 0) {
        asm volatile("hlt");
    }
	while (1);
	__builtin_unreachable();
}

// Define the memory region for dynamic allocation
static uint8_t memory_pool[POOL_SIZE];

// Define a linked list of free blocks in the memory pool
typedef struct _block_t {
    size_t size;
    struct _block_t *next;
    // See docs/DOCS.md ("mods/std/stdlib.cpp -- double-free detection") --
    // without this, free()-ing the same pointer twice corrupts free_list
    // (as of the coalescing fix, this can produce a self-referential node
    // and hang the kernel on the very next list walk, not just alias
    // memory between two live allocations like it used to).
    bool in_use;
} block_t;

static block_t *free_list = NULL;

size_t get_kmalloc_free_bytes(void) {
    spinlock_acquire(&g_malloc_lock);
    size_t total_free = 0;
    block_t *block = free_list;
    while (block != NULL) {
        total_free += block->size;
        block = block->next;
    }
    spinlock_release(&g_malloc_lock);
    return total_free;
}

// Initialize the free list with the entire memory pool
void initialize_memory_pool(void) {
    free_list = (block_t *)memory_pool;
    free_list->size = sizeof(memory_pool) - sizeof(block_t);
    free_list->next = NULL;
    free_list->in_use = false;
}

// Inserts `block` into free_list in address order, merging it with
// whichever physically-adjacent neighbor(s) are already free. free_list is
// kept address-sorted specifically so this can find those neighbors in one
// pass without boundary tags -- see docs/DOCS.md ("mods/std/stdlib.cpp --
// free-list coalescing") for the full design writeup and why this is the
// biggest structural fix to this allocator: without it, every free() just
// pushed onto an unordered list, so physically-adjacent free blocks never
// merged back into one, and the pool fragmented into unusable slivers over
// a long uptime even with plenty of total free memory.
//
// NOT thread/reentrancy-safe on its own -- callers must hold g_malloc_lock.
static void free_list_insert(block_t *block) {
    block->in_use = false;

    // Find the two free-list neighbors `block` sits between, in address order.
    block_t *prev = NULL;
    block_t *next = free_list;
    while (next != NULL && (uint8_t *)next < (uint8_t *)block) {
        prev = next;
        next = next->next;
    }

    // Merge with the physical predecessor first, if it's free and its end
    // exactly touches `block`'s start.
    if (prev != NULL && (uint8_t *)prev + sizeof(block_t) + prev->size == (uint8_t *)block) {
        prev->size += sizeof(block_t) + block->size;
        block = prev; // continue as the merged block for the forward check below
    } else if (prev != NULL) {
        prev->next = block;
    } else {
        free_list = block;
    }

    // Merge with the physical successor, if it's free and `block`'s end
    // exactly touches its start. Catches the three-way merge case too --
    // if the predecessor merge above happened, `block` is now that larger
    // merged block, so this checks adjacency against its new (further-out) end.
    if (next != NULL && (uint8_t *)block + sizeof(block_t) + block->size == (uint8_t *)next) {
        block->size += sizeof(block_t) + next->size;
        block->next = next->next;
    } else {
        block->next = next;
    }
}

// Splits `block` into a `size`-byte block (returned) and a leftover
// remainder, which this inserts into free_list (coalesced with whichever
// neighbor(s) it's physically adjacent to, via free_list_insert() above --
// e.g. splitting off part of a free block that sits right before another
// free block must not leave a sliver un-merged with that neighbor).
// Callers must already have removed `block` from free_list (or never added
// it, e.g. it's a live allocation, as in realloc()'s shrink path below)
// before calling this. See docs/DOCS.md ("mods/std/stdlib.cpp --
// split_block()'s free-list splice") for why this owns the insertion
// instead of leaving it to the caller: an earlier version left it to the
// caller, and realloc()'s shrink path forgot to do it, silently leaking
// the trimmed-off remainder on every shrink.
//
// NOT thread/reentrancy-safe on its own -- callers must hold g_malloc_lock.
block_t *split_block(block_t *block, size_t size) {
    block_t *new_block = (block_t *)((uint8_t *)block + sizeof(block_t) + size);
    new_block->size = block->size - sizeof(block_t) - size;
    block->size = size;

    free_list_insert(new_block);

    return block;
}

void *malloc(size_t size) {
    // size + sizeof(block_t) is computed below (the split-vs-no-split
    // check, and inside split_block()) -- for a size within sizeof(block_t)
    // of SIZE_MAX that addition wraps, which could make an oversized
    // request look small enough to (mis-)split. No call site today passes
    // anything near that large, but a syscall path that ever forwards a
    // caller-controlled size straight into malloc() shouldn't be trusted
    // not to. Rejecting up front means every arithmetic use of `size`
    // downstream (here and in split_block()) is safe from this wrap by
    // construction, rather than needing its own guard.
    if (size > (size_t)-1 - sizeof(block_t)) return NULL;

    spinlock_acquire(&g_malloc_lock);

    // Find the first free block that is large enough
    block_t *prev_block = NULL;
    block_t *block = free_list;
    while (block != NULL && block->size < size) {
        prev_block = block;
        block = block->next;
    }

    // If no free block is large enough, return NULL
    if (block == NULL) {
        spinlock_release(&g_malloc_lock);
        return NULL;
    }

    // Remove the block from the free list first -- split_block() below
    // inserts any leftover remainder back into free_list itself, so block
    // must already be fully detached before that happens.
    if (prev_block == NULL) {
        free_list = block->next;
    } else {
        prev_block->next = block->next;
    }

    // If the free block is larger than necessary, split it
    if (block->size > size + sizeof(block_t)) {
        block = split_block(block, size);
    }
    block->in_use = true;

    spinlock_release(&g_malloc_lock);
    return (void *)((uint8_t *)block + sizeof(block_t));
}

void free(void *ptr) {
    // See docs/DOCS.md ("Font Rendering System" -> "Two real bugs found
    // while building this" -> Bug 1) for how this was found: free(NULL)
    // is standard-mandated to be a safe no-op (same
    // as every real libc), but this never null-checked -- it computed
    // ptr - sizeof(block_t) unconditionally and wrote through the result,
    // which for ptr==NULL lands at a small, very-likely-unmapped address
    // and page-faults. Latent until stb_truetype's real, correct usage
    // (freeing a NULL vertex-list pointer for a glyph with no outline,
    // e.g. space) finally exercised the path.
    if (ptr == NULL) return;
    spinlock_acquire(&g_malloc_lock);
    block_t *block = (block_t *)((uint8_t *)ptr - sizeof(block_t));
    // See docs/DOCS.md ("mods/std/stdlib.cpp -- double-free detection").
    // Must check before free_list_insert() touches anything -- once that
    // runs, block->in_use is unconditionally false and the list itself may
    // already be corrupted.
    if (!block->in_use) {
        panic_log("kernel: panic: double free detected\n");
        abort();
    }
    free_list_insert(block);
    spinlock_release(&g_malloc_lock);
}

void *calloc(size_t nmemb, size_t size) {
    // CWE-190: nmemb * size can wrap on a large-enough caller-supplied pair,
    // handing back an allocation far smaller than the caller believes it
    // asked for -- classic setup for a heap overflow on the first write.
    // Division catches it without itself risking overflow (a/b never wraps).
    if (nmemb != 0 && size > (size_t)-1 / nmemb) return NULL;
    size_t total_size = nmemb * size;
    void *ptr = malloc(total_size);
    if (ptr == NULL) {
        return NULL;
    }
    memset(ptr, 0, total_size);
    return ptr;
}

void *realloc(void *ptr, size_t size) {
    if (ptr == NULL) {
        return malloc(size);
    }

    block_t *block = (block_t *)((uint8_t *)ptr - sizeof(block_t));
    if (size <= block->size) {
        if (block->size - size >= sizeof(block_t)) {
            // block is a live allocation, never in free_list, so it's
            // already "removed" as far as split_block()'s contract cares --
            // this just needs the lock, since split_block() now touches
            // free_list directly to push the trimmed-off remainder.
            spinlock_acquire(&g_malloc_lock);
            block = split_block(block, size);
            spinlock_release(&g_malloc_lock);
        }
        return ptr;
    }

    void *new_ptr = malloc(size);
    if (new_ptr == NULL) {
        return NULL;
    }
    memcpy(new_ptr, ptr, block->size);
    free(ptr);
    return new_ptr;
}