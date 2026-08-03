#ifndef __NETBUF_H__
#define __NETBUF_H__

#include <stdint.h>
#include <stddef.h>
#include "../port.cpp"

// Fixed-size packet buffer pools, replacing per-packet malloc()/free() across
// rtl8139.cpp/ip.cpp/udp.cpp/arp.cpp -- see docs/DOCS.md ("mods/dev/net/
// netbuf.h -- preallocated packet buffer pools"). One slot size shared by
// every pool, sized for the largest Ethernet frame this stack ever builds
// (1514-byte standard max frame) with headroom; each protocol layer enforces
// its own request against this same cap, so an outer header just eats a few
// bytes of an inner layer's margin, never more.
#define NETBUF_SLOT_SIZE 1600

// Allocates one slot from a caller-supplied pool if `size` fits, else NULL
// (oversized request or pool exhausted) -- same failure contract as
// malloc(), so existing "if (!buf) ..." checks at call sites keep working
// unchanged. Guarded by enter_critical()/exit_critical(), already proven
// nesting-safe when called from IRQ context elsewhere in this codebase.
static inline void* netbuf_pool_alloc(uint8_t* storage, bool* used, int count, size_t size) {
    if (size == 0 || size > NETBUF_SLOT_SIZE) return nullptr;
    unsigned long flags = enter_critical();
    for (int i = 0; i < count; i++) {
        if (!used[i]) {
            used[i] = true;
            exit_critical(flags);
            return storage + (size_t)i * NETBUF_SLOT_SIZE;
        }
    }
    exit_critical(flags);
    return nullptr;
}

static inline void netbuf_pool_free(uint8_t* storage, bool* used, int count, void* ptr) {
    if (ptr == nullptr) return;
    long offset = (uint8_t*)ptr - storage;
    if (offset < 0 || offset % NETBUF_SLOT_SIZE != 0) return;
    int idx = (int)(offset / NETBUF_SLOT_SIZE);
    if (idx < 0 || idx >= count) return;
    unsigned long flags = enter_critical();
    used[idx] = false;
    exit_critical(flags);
}

// Declares one pool's storage (fixed NETBUF_SLOT_SIZE slots + in-use flags)
// plus <name>_alloc()/<name>_free() wrappers, at file scope. Every real
// malloc/free pair this replaces already has its alloc and free in the same
// function/file -- see docs/DOCS.md -- so each call site owns its own pool
// instance; nothing here is shared across translation units.
#define NETBUF_DECLARE_POOL(name, count) \
    static uint8_t name##_storage[(count) * NETBUF_SLOT_SIZE]; \
    static bool name##_used[(count)] = {}; \
    static inline void* name##_alloc(size_t size) { return netbuf_pool_alloc(name##_storage, name##_used, (count), size); } \
    static inline void name##_free(void* ptr) { return netbuf_pool_free(name##_storage, name##_used, (count), ptr); }

#endif
