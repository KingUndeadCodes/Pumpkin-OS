/*
#include "paging.h"

unsigned int page_directory[1024] __attribute__((aligned(4096)));
unsigned int first_page_table[1024] __attribute__((aligned(4096)));
uint32_t pheap_begin = 0;
uint32_t pheap_end = 0;
uint8_t *pheap_desc = 0;

void PagingInstall(void) {
    for (int i = 0; i < 1024; i++) page_directory[i] = 0x00000002;
    for (uint32_t i = 0; i < 1024; i++) { first_page_table[i] = (i * 0x1000) | 3; }
    page_directory[0] = ((unsigned int)first_page_table) | 3;
    loadPageDirectory(page_directory);
    enablePaging();
    // Other Page Alloc Stuff
    pheap_end = 0x400000;
	pheap_begin = pheap_end - (MAX_PAGE_ALIGNED_ALLOCS * 4096);
    pheap_desc = (uint8_t*)malloc(MAX_PAGE_ALIGNED_ALLOCS);
};
*/
// #include "paging_utils.h"
#include "../memory/allocator.h"
#include "../serial/serial.h"
#include "paging.h"
#include "pat/pat.h"
#include <stdlib.h>

void initialize_page_directory (unsigned int* page_directory){
    int i;
    for(i = 0; i < 1024; i++) {
        page_directory[i] = 0x00000000 | (PT_READWRITE);    // Last 3 bits are 010:
                                                            // - U/S = 0 : only the supervisor can access the page
                                                            // - R/W = 1 : the page is read/write
                                                            // - P   = 0 : the page is not present
    }   
}


void add_page (unsigned int * page_directory, unsigned int * page_table, int index, int offset, PT_FLAGS ptf, PD_FLAGS pdf){
    for(unsigned int i = 0; i < 1024; i++) {
        page_table[i] = (offset + (i * 0x1000)) | ptf; // U/S, R/W same. P = 1 present.
    }
    page_directory[index] = ((unsigned int)page_table) | pdf;
}

void init_paging(unsigned int * page_directory, unsigned int * first_page_table, unsigned int * second_page_table) {
    initialize_page_directory(page_directory);
    PD_FLAGS page_directory_flags = PD_PRESENT | PD_READWRITE;
    PT_FLAGS first_page_table_flags = PT_PRESENT | PT_READWRITE;
    add_page(page_directory, first_page_table,  0, 0, first_page_table_flags, page_directory_flags);
    // For now, since the kernel is mapped at 0x400000, we identity-map from 0x0 to 0x800000. Eventually, it would be nice to have a proper "kernel on the high memory"
    add_page(page_directory, second_page_table,  1, 0x400000, first_page_table_flags, page_directory_flags);
    loadPageDirectory(page_directory);
    enablePaging();
}

void stop_paging(){
    disablePaging();
}

void switch_page_directory(unsigned int * page_directory){
    loadPageDirectory(page_directory);
    enablePaging();
}

// Setup
#define NUM_MANY_PAGES (uint32_t)512

uint32_t page_directory[1024]       __attribute__((aligned(4096)));
uint32_t first_page_table[1024]     __attribute__((aligned(4096)));
uint32_t second_page_table[1024]    __attribute__((aligned(4096)));
uint32_t lots_of_pages[NUM_MANY_PAGES][1024]  __attribute__((aligned(4096)));

PD_FLAGS page_directory_flags   = PD_PRESENT | PD_READWRITE;
PT_FLAGS first_page_table_flags = PT_PRESENT | PT_READWRITE;

void PagingInstall(void) {
    init_paging(page_directory, first_page_table, second_page_table); // PagingInstall();
    setup_pat();
    for(uint32_t i = 0; i < NUM_MANY_PAGES; i++){
        add_page(page_directory, lots_of_pages[i], i + 2, 0x400000 * (i + 2), first_page_table_flags, page_directory_flags);
    }
}
// End Setup

// =====

uint32_t* get_or_create_page_table(size_t pd_index, uint32_t flags) {
    if (!(page_directory[pd_index] & PAGE_PRESENT)) {
        uintptr_t new_table_phys = (uintptr_t)alloc_phys_page();
        // See docs/DOCS.md ("mods/dev/paging/paging.cpp -- get_or_create_page_table()
        // OOM check"). Without this, an exhausted physical allocator returns NULL
        // (address 0), and the code below would zero-fill and install physical page
        // 0 -- the real-mode IVT/BDA -- as a live page table, corrupting low memory
        // instead of failing the mapping cleanly.
        if (new_table_phys == 0) {
            serial_write_string("kernel: panic: out of physical memory in get_or_create_page_table()\n");
            abort();
        }

        // Optional: identity-map the new page table temporarily so you can write to it
        map_physical_memory(new_table_phys, new_table_phys, PAGE_SIZE, PAGE_PRESENT | PAGE_WRITABLE);

        // Clear the table
        uint32_t* new_table_virt = (uint32_t*)new_table_phys;
        for (int i = 0; i < 1024; i++) new_table_virt[i] = 0;

        page_directory[pd_index] = (new_table_phys & ~0xFFF) | flags | PAGE_PRESENT;
    }

    // Get the virtual address of the page table
    // return (uint32_t*)((page_directory[pd_index] & ~0xFFF));
    uintptr_t phys = page_directory[pd_index] & ~0xFFF;
    return (uint32_t*)phys;
}

void map_physical_memory(uintptr_t phys_addr, uintptr_t virt_addr, size_t size, uint32_t flags) {
    // Page count must account for virt_addr's own offset into its first
    // page -- ceil(size / PAGE_SIZE) alone under-covers a misaligned
    // virt_addr by one page whenever the tail end spills past what that
    // count reaches. See docs/DOCS.md ("mods/dev/paging/paging.cpp --
    // map_physical_memory() misaligned-base page count").
    size_t offset = virt_addr & (PAGE_SIZE - 1);
    size_t pages = (offset + size + PAGE_SIZE - 1) / PAGE_SIZE;

    for (size_t i = 0; i < pages; i++) {
        uintptr_t va = virt_addr + i * PAGE_SIZE;
        uintptr_t pa = phys_addr + i * PAGE_SIZE;

        size_t pd_index = (va >> 22) & 0x3FF;
        size_t pt_index = (va >> 12) & 0x3FF;

        uint32_t* page_table = get_or_create_page_table(pd_index, flags);
        page_table[pt_index] = (pa & ~0xFFF) | flags | PAGE_PRESENT;
    }

    // Optional: flush TLB
    asm volatile (
        "mov %%cr3, %%eax\n"
        "mov %%eax, %%cr3\n"
        :::"eax"
    );
}

// map_physical_memory() alone isn't enough for ring-3 access: x86 requires PAGE_USER set at
// both the PDE and PTE, but existing PDEs from boot never have it. This ORs it into the PDE too.
void mark_region_user(uintptr_t addr, size_t size, bool writable) {
    uint32_t flags = PAGE_PRESENT | PAGE_USER | (writable ? PAGE_WRITABLE : 0);
    map_physical_memory(addr, addr, size, flags);
    size_t pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    for (size_t i = 0; i < pages; i++) {
        size_t pd_index = ((addr + i * PAGE_SIZE) >> 22) & 0x3FF;
        page_directory[pd_index] |= PAGE_USER;
    }
}

// See docs/DOCS.md ("mods/dev/syscall/syscall.cpp -- ring-3 syscall gate
// (Phase 1)"). CPL0 code is exempt from the CPU's own U/S check, so a
// syscall handler validating a ring-3 caller's buffer has to replicate
// it deliberately -- checks both PDE and PTE, same PAGE_USER asymmetry
// mark_region_user() already has to fix up.
bool is_user_accessible(uintptr_t addr, size_t size) {
    if (size == 0) return true;
    uintptr_t end = addr + size;
    if (end < addr) return false; // overflow wraparound
    uintptr_t page = addr & ~0xFFF;
    while (page < end) {
        size_t pd_index = (page >> 22) & 0x3FF;
        if (!(page_directory[pd_index] & PAGE_PRESENT)) return false;
        if (!(page_directory[pd_index] & PAGE_USER)) return false;
        uint32_t* page_table = (uint32_t*)(page_directory[pd_index] & ~0xFFF);
        size_t pt_index = (page >> 12) & 0x3FF;
        if (!(page_table[pt_index] & PAGE_PRESENT)) return false;
        if (!(page_table[pt_index] & PAGE_USER)) return false;
        page += PAGE_SIZE;
    }
    return true;
}

// =====
