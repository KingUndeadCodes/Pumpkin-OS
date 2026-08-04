#include "elf.h"
#include <stdint.h>
#include <stdarg.h>
#include "../tasking/tasking.h"
#include "../syscall/syscall.h"
#include "../port.cpp"

// This needs to be worked on.

// Ring-1-safe replacement for printf_serial() -- see docs/DOCS.md
// ("mods/dev/elf/elf.cpp -- ring-1-safe logging"). printf_serial()
// ultimately calls write_serial(), which does raw outb/inb port I/O --
// illegal above ring 0. Every function below runs synchronously on
// whatever task handles the Explorer click that triggers an ELF load
// (currently the ring-1 input-worker task), well before elf_spawn()
// creates the new task -- this has been silently broken (a #GP the
// moment any of these logged anything) ever since Wingman moved to
// ring 1, just never boot-tested via an actual ELF launch until it was
// found. Routes through sys_write (fd=2/serial) instead, matching
// Wingman's existing wm_log() helpers -- loses the timestamp/color-coded
// Type prefix printf_serial() normally adds, acceptable for these
// failure-path diagnostic logs.
static void elf_log(const char* fmt, ...) {
    char buf[256];
    va_list args;
    va_start(args, fmt);
    vsprintf(buf, fmt, args);
    va_end(args);
    syscall(2 /* sys_write */, 2 /* fd: serial */, (uint32_t)buf, strlen(buf), 0, 0);
}

static inline Elf32_Shdr *elf_sheader(Elf32_Ehdr *hdr) {
    return (Elf32_Shdr *)((uint8_t *)hdr + (uintptr_t)hdr->e_shoff);
}

static inline Elf32_Shdr *elf_section(Elf32_Ehdr *hdr, uint32_t idx) {
    if (idx >= hdr->e_shnum) return NULL;
    return &elf_sheader(hdr)[idx];
}

static inline char *elf_str_table(Elf32_Ehdr *hdr) {
    if (hdr->e_shstrndx == SHN_UNDEF) return NULL;
    Elf32_Shdr *s = elf_section(hdr, hdr->e_shstrndx);
    if (!s) return NULL;
    /* If the section was moved to memory, prefer sh_addr; otherwise use file offset. */
    if (s->sh_offset != 0) return (char *)hdr + s->sh_offset;
    return (char *)(uintptr_t)s->sh_addr;
}

static inline char *elf_lookup_string(Elf32_Ehdr *hdr, int offset) {
    char *strtab = elf_str_table(hdr);
    if (strtab == NULL) return NULL;
    return strtab + offset;
}

/* helper: return pointer to section data in-memory (either inside file buffer or allocated sh_addr) */
static inline void *elf_section_data(Elf32_Ehdr *hdr, Elf32_Shdr *section) {
    if (section->sh_type == SHT_NOBITS) {
        /* NOBITS won't be in file: should be allocated and pointed by sh_addr */
        return (void *)(uintptr_t)section->sh_addr;
    }
    if (section->sh_offset != 0) {
        return (void *)((uint8_t *)hdr + section->sh_offset);
    }
    /* fallback to sh_addr if sh_offset is zero */
    return (void *)(uintptr_t)section->sh_addr;
}

// See docs/DOCS.md ("mods/dev/elf/elf.cpp — elf_lookup_symbol()") for why this
// table, not a per-syscall approach, is how ELF programs reach the kernel.
struct elf_export_t {
    const char *name;
    void *addr;
};

static const elf_export_t elf_exports[] = {
    // mods/std/include/stdlib.h
    { "malloc",  (void*)malloc },
    { "free",    (void*)free },
    { "calloc",  (void*)calloc },
    { "realloc", (void*)realloc },
    // mods/std/include/string.h
    { "sprintf",   (void*)sprintf },
    { "atoi",      (void*)atoi },
    { "itoa",      (void*)itoa },
    { "strtok",    (void*)strtok },
    { "strtok_r",  (void*)strtok_r },
    { "strlen",    (void*)strlen },
    { "strspn",    (void*)strspn },
    { "strcspn",   (void*)strcspn },
    { "strcmp",    (void*)strcmp },
    { "strncmp",   (void*)strncmp },
    { "strcpy",    (void*)strcpy },
    { "strncpy",   (void*)strncpy },
    { "strcat",    (void*)strcat },
    { "strdup",    (void*)strdup },
    { "strrchr",   (void*)strrchr },
    { "memmove",   (void*)memmove },
    { "memchr",    (void*)memchr },
    { "memset",    (void*)memset },
    { "memcpy",    (void*)memcpy },
    { "memcmp",    (void*)memcmp },
    // mods/std/include/stdio.h
    { "fopen",  (void*)fopen },
    { "fclose", (void*)fclose },
    { "fread",  (void*)fread },
    { "fwrite", (void*)fwrite },
    { "fseek",  (void*)fseek },
    { "mkdir",  (void*)mkdir },
    // mods/dev/syscall/syscall.h
    { "sys_open",  (void*)sys_open },
    { "sys_read",  (void*)sys_read },
    { "sys_write", (void*)sys_write },
    { "sys_close", (void*)sys_close },
    { "sys_exit",  (void*)sys_exit },
};

void *elf_lookup_symbol(const char *name) {
    if (!name) return NULL;
    constexpr size_t elf_exports_count = sizeof(elf_exports) / sizeof(elf_exports[0]);
    for (size_t i = 0; i < elf_exports_count; i++) {
        if (strcmp(elf_exports[i].name, name) == 0) return elf_exports[i].addr;
    }
    return NULL;
}

static int elf_get_symval(Elf32_Ehdr *hdr, int table, uint32_t idx) {
    if (table == SHN_UNDEF || idx == SHN_UNDEF) return 0;

    Elf32_Shdr *symtab = elf_section(hdr, table);
    if (!symtab) {
        elf_log("ERROR: symtab section %d not found\n", table);
        return ELF_RELOC_ERR;
    }
    if (symtab->sh_entsize == 0) {
        elf_log("ERROR: symtab section %d has sh_entsize == 0\n", table);
        return ELF_RELOC_ERR;
    }

    uint32_t symtab_entries = symtab->sh_size / symtab->sh_entsize;
    if (idx >= symtab_entries) {
        elf_log("Symbol Index out of Range (%d:%u).\n", table, idx);
        return ELF_RELOC_ERR;
    }

    /* get pointer to symbol table data (file-backed or allocated) */
    Elf32_Sym *symbols = (Elf32_Sym *)elf_section_data(hdr, symtab);
    if (!symbols) {
        elf_log("ERROR: symtab data for section %d is NULL\n", table);
        return ELF_RELOC_ERR;
    }
    Elf32_Sym *symbol = &symbols[idx];

    if (symbol->st_shndx == SHN_UNDEF) {
        /* External symbol: look up in linked string table and call elf_lookup_symbol */
        Elf32_Shdr *strtab = elf_section(hdr, symtab->sh_link);
        if (!strtab) {
            elf_log("ERROR: symtab linked strtab %u missing\n", symtab->sh_link);
            return ELF_RELOC_ERR;
        }
        const char *strbase = (const char *)elf_section_data(hdr, strtab);
        if (!strbase) {
            elf_log("ERROR: strtab data is NULL for section %u\n", symtab->sh_link);
            return ELF_RELOC_ERR;
        }
        const char *name = strbase + symbol->st_name;

        void *target = elf_lookup_symbol(name);
        if (target == NULL) {
            /* Not found */
            if ((ELF32_ST_BIND(symbol->st_info) & STB_WEAK)) {
                return 0; /* weak symbol resolves to 0 */
            } else {
                elf_log("Undefined External Symbol : %s.\n", name);
                return ELF_RELOC_ERR;
            }
        } else {
            return (int)(intptr_t)target;
        }
    } else if (symbol->st_shndx == SHN_ABS) {
        /* absolute symbol: value is the absolute value */
        return (int)symbol->st_value;
    } else {
        /* internal symbol: locate referenced section and compute runtime address */
        Elf32_Shdr *target = elf_section(hdr, symbol->st_shndx);
        if (!target) {
            elf_log("ERROR: symbol references invalid section %u\n", symbol->st_shndx);
            return ELF_RELOC_ERR;
        }
        void *target_base = elf_section_data(hdr, target);
        if (!target_base) {
            elf_log("ERROR: target section %u has no data\n", symbol->st_shndx);
            return ELF_RELOC_ERR;
        }
        /* symbol->st_value is the offset inside the section */
        return (int)((uintptr_t)target_base + (uintptr_t)symbol->st_value);
    }
}

/* Find a defined (non-external) symbol by name and return its resolved
 * runtime address. Used to locate "_start" since e_entry is 0/unreliable
 * for ET_REL objects. */
static void *elf_find_symbol_addr(Elf32_Ehdr *hdr, const char *name) {
    Elf32_Shdr *shdr = elf_sheader(hdr);

    for (unsigned int i = 0; i < hdr->e_shnum; i++) {
        Elf32_Shdr *section = &shdr[i];
        if (section->sh_type != SHT_SYMTAB) continue;
        if (section->sh_entsize == 0) continue;

        Elf32_Shdr *strtab = elf_section(hdr, section->sh_link);
        const char *strbase = strtab ? (const char *)elf_section_data(hdr, strtab) : NULL;
        if (!strbase) continue;

        Elf32_Sym *symbols = (Elf32_Sym *)elf_section_data(hdr, section);
        if (!symbols) continue;

        uint32_t count = section->sh_size / section->sh_entsize;
        for (uint32_t s = 0; s < count; s++) {
            Elf32_Sym *symbol = &symbols[s];
            if (symbol->st_shndx == SHN_UNDEF) continue; // not defined in this file

            const char *symname = strbase + symbol->st_name;
            if (strcmp(symname, name) != 0) continue;

            if (symbol->st_shndx == SHN_ABS) {
                return (void *)(uintptr_t)symbol->st_value;
            }

            Elf32_Shdr *target = elf_section(hdr, symbol->st_shndx);
            void *target_base = target ? elf_section_data(hdr, target) : NULL;
            if (!target_base) continue;
            return (void *)((uintptr_t)target_base + (uintptr_t)symbol->st_value);
        }
    }

    return NULL;
}

// ...existing code...
static int elf_load_stage1(Elf32_Ehdr *hdr) {
    Elf32_Shdr *shdr = elf_sheader(hdr);
    unsigned int i;

    for (i = 0; i < hdr->e_shnum; i++) {
        Elf32_Shdr *section = &shdr[i];

        if (section->sh_type == SHT_NOBITS) {
            if (!section->sh_size) continue;
            if (section->sh_flags & SHF_ALLOC) {
                void *mem = malloc(section->sh_size);
                if (!mem) {
                    elf_log("ERROR: malloc failed allocating %u bytes for section %u\n",
                           (unsigned)section->sh_size, i);
                    return ELF_RELOC_ERR;
                }
                memset(mem, 0, section->sh_size);

                /* store runtime pointer in sh_addr and clear sh_offset to indicate no file data */
                section->sh_addr = (Elf32_Addr)(uintptr_t)mem;
                section->sh_offset = 0;
                elf_log("DEBUG: Allocated %u bytes for section %u at %p.\n",
                       (unsigned)section->sh_size, i, mem);
            }
        }
    }
    return 0;
}
// ...existing code...

static int elf_do_reloc(Elf32_Ehdr *hdr, Elf32_Rel *rel, Elf32_Shdr *reltab_section) {
    if (!reltab_section) {
        elf_log("ERROR: reltab_section is NULL\n");
        return ELF_RELOC_ERR;
    }
    Elf32_Shdr *target_section = elf_section(hdr, reltab_section->sh_info);
    if (!target_section) {
        elf_log("ERROR: target section (sh_info=%u) missing\n", (unsigned)reltab_section->sh_info);
        return ELF_RELOC_ERR;
    }

    uint8_t *base = (uint8_t *)elf_section_data(hdr, target_section);
    if (!base) {
        elf_log("ERROR: target section %u has no base pointer\n", (unsigned)reltab_section->sh_info);
        return ELF_RELOC_ERR;
    }

    /* sanity check offset */
    if ((uintptr_t)rel->r_offset + sizeof(int) > (uintptr_t)target_section->sh_size) {
        elf_log("ERROR: relocation offset out of bounds (off=%u secsize=%u)\n",
               (unsigned)rel->r_offset, (unsigned)target_section->sh_size);
        return ELF_RELOC_ERR;
    }

    int *ref = (int *)(base + rel->r_offset);

    int symval = 0;
    if (ELF32_R_SYM(rel->r_info) != 0) {
        symval = elf_get_symval(hdr, reltab_section->sh_link, ELF32_R_SYM(rel->r_info));
        if (symval == ELF_RELOC_ERR) return ELF_RELOC_ERR;
    }

    switch (ELF32_R_TYPE(rel->r_info)) {
        case R_386_NONE:
            break;
        case R_386_32:
            *ref = DO_386_32(symval, *ref);
            break;
        case R_386_PC32: {
            /* compute the address of the relocated word as an integer */
            int ref_addr = (int)(intptr_t)ref;
            *ref = DO_386_PC32(symval, *ref, ref_addr);
            break;
        }
        default:
            elf_log("Unsupported Relocation Type (%u).\n", (unsigned)ELF32_R_TYPE(rel->r_info));
            return ELF_RELOC_ERR;
    }
    return symval;
}


static int elf_load_stage2(Elf32_Ehdr *hdr) {
    Elf32_Shdr *shdr = elf_sheader(hdr);

    unsigned int i, idx;
    for (i = 0; i < hdr->e_shnum; i++) {
		// elf_log("DEBUG: Processing section %u/%u\n", i + 1, hdr->e_shnum);
        Elf32_Shdr *section = &shdr[i];

        if (section->sh_type == SHT_REL) {
            if (section->sh_entsize == 0) {
                elf_log("ERROR: relocation section %u has sh_entsize == 0\n", i);
                return ELF_RELOC_ERR;
            }
            uint32_t entries = section->sh_size / section->sh_entsize;

            /* get pointer to the relocation table (file-backed or in-memory) */
            Elf32_Rel *rel_table = (Elf32_Rel *)elf_section_data(hdr, section);
            if (!rel_table) {
                elf_log("ERROR: could not get relocation table pointer for section %u\n", i);
                return ELF_RELOC_ERR;
            }

            for (idx = 0; idx < entries; idx++) {
                Elf32_Rel *rel = &rel_table[idx];
                int result = elf_do_reloc(hdr, rel, section);
                if (result == ELF_RELOC_ERR) {
                    elf_log("Failed to relocate symbol (rel idx %u in section %u).\n", idx, i);
                    return ELF_RELOC_ERR;
                }
            }
        }
    }
    return 0;
}

/*
void *load_segment_to_memory(void *mem, Elf64_Phdr *phdr, int elf_fd) {
    size_t mem_size = phdr->p_memsz;
    off_t mem_offset = phdr->p_offset;
    size_t file_size = phdr->p_filesz;
    void *vaddr = (void *)(phdr->p_vaddr);
    // mmap the memory region with the correct protections
    int prot = 0;
    if (phdr->p_flags & PF_R) prot |= PROT_READ;
    if (phdr->p_flags & PF_W) prot |= PROT_WRITE;
    if (phdr->p_flags & PF_X) prot |= PROT_EXEC;

    off_t page_offset = (uint64_t)vaddr % PAGE_SIZE;
    void *aligned_vaddr = (void *)((uint64_t)vaddr - page_offset);
    size_t aligned_size = mem_size + page_offset;

    mmap(aligned_vaddr, file_size + page_offset, prot, MAP_PRIVATE | MAP_ANONYMOUS, fd, mem_offset - page_offset);
    // technically we can just have vaddr as the first argument as mmap will 
    // automatically truncate to the start of the page
    if (mem_size > file_size) {
        void *page_break = ((uint64_t)vaddr + mem_offset + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
        memset((uint64_t)vaddr + file_size, 0, (uint64_t)page_break - (uint64_t)vaddr - file_size);
        if (mem_size > page_break - (uint64_t)vaddr) {
            mmap(page_break, mem_size - (page_break - (uint64_t)vaddr), flags, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            memset(page_break, 0, mem_size - (page_break - (uint64_t)vaddr));
        }
    }
}
*/

void assert(bool condition, const char* message, bool* error) {
    if (!condition) {
        elf_log("Assertion failed: %s\n", message);
        *error = true;
        return;
    }
}

bool elf_check_file(const Elf32_Ehdr* ehdr) {
    bool error = false;
    assert((ehdr->e_ident[0] == 0x7F), "Not a valid ELF file (invalid magic number)", &error);
    assert((ehdr->e_ident[1] == 'E'), "Not a valid ELF file (expected character 'E')", &error);
    assert((ehdr->e_ident[2] == 'L'), "Not a valid ELF file (expected character 'L')", &error);
    assert((ehdr->e_ident[3] == 'F'), "Not a valid ELF file (expected character 'F')", &error);
    return !error;
};

// Confirms e_shoff/e_shnum and e_phoff/e_phnum describe a header/program
// table that actually fits inside the loaded buffer, before anything walks
// off elf_sheader()/elf_section() using them. Must run before any other
// field past e_ident is trusted, since a buffer smaller than the fixed
// header itself would make even reading e_shoff/e_shnum an out-of-bounds
// read.
static bool elf_validate_bounds(const Elf32_Ehdr* ehdr, size_t buffer_size) {
    if (buffer_size < sizeof(Elf32_Ehdr)) {
        elf_log("ELF: file too small for header (%u bytes)\n", (unsigned)buffer_size);
        return false;
    }
    if (ehdr->e_shnum != 0) {
        if ((size_t)ehdr->e_shoff > buffer_size ||
            ehdr->e_shnum > (buffer_size - ehdr->e_shoff) / sizeof(Elf32_Shdr)) {
            elf_log("ELF: section header table out of bounds (shoff=%u shnum=%u size=%u)\n",
                (unsigned)ehdr->e_shoff, (unsigned)ehdr->e_shnum, (unsigned)buffer_size);
            return false;
        }
    }
    if (ehdr->e_phnum != 0) {
        if ((size_t)ehdr->e_phoff > buffer_size ||
            ehdr->e_phnum > (buffer_size - ehdr->e_phoff) / sizeof(Elf32_Phdr)) {
            elf_log("ELF: program header table out of bounds (phoff=%u phnum=%u size=%u)\n",
                (unsigned)ehdr->e_phoff, (unsigned)ehdr->e_phnum, (unsigned)buffer_size);
            return false;
        }
    }
    return true;
}

bool elf_check_supported(const Elf32_Ehdr* ehdr) {
    bool error = false;
    if (elf_check_file(ehdr) == false) return false;
    assert((ehdr->e_ident[4] == 0x01), "Unsupported, Not a 32-bit ELF file", &error);
    assert((ehdr->e_ident[5] == 0x01), "Unsupported, Not a little-endian ELF file", &error);
    assert((ehdr->e_ident[6] == 0x01), "Unsupported, Foreign ELF version", &error);
    assert((ehdr->e_machine == ELFARCH_X86), "Unsupported, Not a valid architecture (non-x86 architecture detected)", &error);
	return !error;
};

static inline void *elf_load_rel(Elf32_Ehdr *hdr) {
	int result;
    result = elf_load_stage1(hdr);
    if(result == ELF_RELOC_ERR) {
		elf_log("%s", "Unable to load ELF file.\n");
		return NULL;
	}
	result = elf_load_stage2(hdr);
	if(result == ELF_RELOC_ERR) {
		elf_log("%s", "Unable to load ELF file.\n");
		return NULL;
	}
	// TODO : Parse the program header (if present)
	void *entry = elf_find_symbol_addr(hdr, "_start");
	if (!entry && hdr->e_entry != 0) {
		entry = (void*)hdr->e_entry;
	}
	if (!entry) {
		elf_log("%s", "ELF: could not resolve _start entry point.\n");
	}
	return entry;
}

void* elf_load_file(void* b, size_t buffer_size) {
	// Validate the ELF header
	// Elf32_Ehdr* ehdr = (Elf32_Ehdr*)b;
	Elf32_Ehdr* ehdr = (Elf32_Ehdr*)b;
    if (!elf_validate_bounds(ehdr, buffer_size)) {
        elf_log("%s", "ELF cannot be loaded.\n");
        return NULL;
    }
    if (!elf_check_supported(ehdr)) {
        elf_log("%s", "ELF cannot be loaded.\n");
        return NULL;
    }
    switch (ehdr->e_type) {
        case ET_EXEC: return NULL;
        case ET_REL: return elf_load_rel(ehdr);
    }
    // Load each program header
    return NULL;
};

#define ELF_TASK_STACK_SIZE (64 * 1024)

// See docs/DOCS.md ("mods/dev/elf/elf.cpp — elf_spawn()") for why this
// doesn't need to call task_exit() itself.
static void elf_task_trampoline(void* entry_point) {
    ((void (*)(void))entry_point)();
}

task_t* elf_spawn(void *entry_point) {
    if (!entry_point) return NULL;
    void* stack = malloc(ELF_TASK_STACK_SIZE);
    if (!stack) {
        elf_log("%s", "ELF: failed to allocate task stack.\n");
        return NULL;
    }
    // See docs/DOCS.md ("p-kernel.cpp — kernel_main() task-creation race")
    // for why task_create()'s runqueue_push() needs sched_lock() held --
    // that fix only covered kernel_main()'s own direct task_create() calls,
    // this call site had the exact same gap.
    sched_lock();
    task_t* t = task_create(elf_task_trampoline, entry_point, stack);
    sched_unlock();
    if (!t) {
        free(stack);
        elf_log("%s", "ELF: failed to create task.\n");
        return NULL;
    }
    t->stack_base = stack; // dynamically allocated -- reaper frees this on exit
    return t;
}

/*
int main(int argc, char** argv) {
    if (argc < 2) {
        elf_log("Usage: %s <elf_file>\n", argv[0]);
        return 1;
    }
    const char* elf_file = argv[1];
    FILE* fp = fopen(elf_file, "rb");
    if (!fp) {
        elf_log("Failed to open file: %s\n", elf_file);
        return 1;
    }
    fseek(fp, 0, SEEK_END);
    size_t file_size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    void* buffer = malloc(file_size);
    if (!buffer) {
        elf_log("Failed to allocate memory for file\n");
        fclose(fp);
        return 1;
    }
    size_t read_size = fread(buffer, 1, file_size, fp);
    if (read_size != file_size) {
        elf_log("Failed to read file\n");
        free(buffer);
        fclose(fp);
        return 1;
    }
    fclose(fp);
	void* entry = elf_load_file(buffer);
	// run the entry point
	// void (*entry_point)() = (void (*)())entry;
	// entry_point();
    free(buffer);
    return 0;
}
*/