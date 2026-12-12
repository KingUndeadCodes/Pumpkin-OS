#include "./explorer.h"
#include "../../../../dev/syscall/syscall.h"

#define COLOR_R 0xFFFF0000
#define COLOR_G 0xFF00FF00
// Pumpkin-orange, not pure blue (too low perceived luminance here) or red (already means error).
#define COLOR_B 0xFFFF5C04
#define COLOR_W 0xFFFFFFFF

#define EXPLORER_TITLEBAR_HEIGHT 64

// Ring-1-safe replacement for serial_write_string() -- see docs/DOCS.md
// ("mods/dev/syscall/syscall.cpp -- fire-and-forget audio syscalls",
// ring-1 logging note). serial_write_string() does raw port I/O (outb),
// which ring 1's IOPL=0 blocks -- every one of these call sites runs on the
// input-worker task, which is ring 1. Routes through the existing
// sys_write syscall (fd=2/serial) instead; loses the timestamp/color-coded
// Type prefix serial_write_string() normally adds, acceptable for these
// failure-path diagnostic logs.
static inline void wm_log(const char* msg) {
    syscall(SYS_NR_WRITE, 2 /* fd: serial */, (uint32_t)msg, strlen(msg), 0, 0);
}

/*
inline color_t rgb24_to_argb32(uint32_t color24) {
    return 0xFF000000 | (color24 & 0x00FFFFFF);
}
*/

int FileManager::EndsWith(const char *str, const char *suffix) {
    if (!str || !suffix) return 0;
    size_t lenstr = strlen(str);
    size_t lensuffix = strlen(suffix);
    if (lensuffix > lenstr) return 0;
    return strncmp(str + lenstr - lensuffix, suffix, lensuffix) == 0;
};

// Single pass over the directory's real contents, growing the array as
// entries come in, instead of the old count-then-fill double pass (which
// also made every entry visible to ramfs_readdir() twice). See docs/DOCS.md
// ("mods/core/wingman/apps/explorer/explorer.cpp -- readDirectory() single
// pass") and ("mods/dev/ramfs/ramfs.cpp -- readdir sequential-access cache").
FileEntity* FileManager::readDirectory(const char* _path) {
    vfs_node_t* dir = vfs_find(_path);
    if (!dir) {
        wm_log("Failed to find directory\n");
        return nullptr;
    }
    if (!dir->readdir) {
        wm_log("Directory has no readdir\n");
        return nullptr;
    }
    bool isRoot = (strcmp(_path, "/") == 0);
    int capacity = 16;
    FileEntity* list = (FileEntity*)malloc((capacity + 1) * sizeof(FileEntity)); // +1 sentinel
    if (!list) {
        wm_log("Failed to allocate file list\n");
        return nullptr;
    }
    int outIndex = 0;
    if (!isRoot) {
        list[outIndex].filename = (char*)malloc(3);
        if (!list[outIndex].filename) { free(list); return nullptr; }
        strcpy(list[outIndex].filename, "..");
        list[outIndex].type = VFS_NODE_DIR;
        outIndex++;
    }
    dirent entry;
    for (int dirIndex = 0; dir->readdir(dir, dirIndex, &entry) == 0; dirIndex++) {
        if (outIndex >= capacity) {
            capacity *= 2;
            FileEntity* grown = (FileEntity*)realloc(list, (capacity + 1) * sizeof(FileEntity));
            if (!grown) break;
            list = grown;
        }
        size_t len = strlen(entry.d_name);
        char* nameCopy = (char*)malloc(len + 1);
        if (!nameCopy) break;
        memcpy(nameCopy, entry.d_name, len + 1);
        list[outIndex].filename = nameCopy;
        list[outIndex].type = entry.d_type;
        outIndex++;
    }
    list[outIndex].filename = nullptr;
    list[outIndex].type = 0;
    this->fileCount = outIndex; // number of entries actually written (excluding sentinel)
    return list;
};

char* FileManager::parent_path(const char *path) {
    if (!path) return NULL;
    const char *last = strrchr(path, '/');
    // no slash -> copy whole string
    if (!last) {
        size_t n = strlen(path);
        char *out = malloc(n + 1);
        if (!out) return NULL;
        memcpy(out, path, n + 1);
        return out;
    }
    // "/" or "/something" -> return "/"
    if (last == path) {
        char *out = malloc(2);
        if (!out) return NULL;
        out[0] = '/';
        out[1] = '\0';
        return out;
    }
    // normal case
    size_t len = (size_t)(last - path);
    char *out = malloc(len + 1);
    if (!out) return NULL;
    memcpy(out, path, len);
    out[len] = '\0';
    return out;
};

void FileManager::freeFileList(FileEntity* list) {
    if (list == nullptr) return;
    for (int i = 0; list[i].filename != nullptr; i++) free(list[i].filename);
    free(list);
    return;
}

FileManager::FileManager(WindowManager* wm) : WingmanApp(wm) {
    this->width = 864 / 1.25;
    this->height= 576 / 1.25;
    this->offsetX = 512 - (this->width / 2);
    this->offsetY = 384 - (this->height / 2);
    this->padding = 10;
    this->frames = 1;
    this->thickness = 2;
    this->currentSelection = 0;
    this->window = new Window(width, height, offsetX, offsetY, "File Manager");
    this->window->titleBar.configure(
        EXPLORER_TITLEBAR_HEIGHT, 
        this->thickness, 
        /* hasCloseButton = */ true,
        /* contentY = */ 18, 
        /* hasIcon = */ true,
        /* iconId= */ 8,
        /* iconScale = */ 1,
        /* textScale = */ 4
    );
    this->files = readDirectory();
    this->path = nullptr;
    this->updateTitle();
    this->redraw(0b11111000);
    this->registerWindow();
};

void FileManager::redraw(uint8_t description = 0b00111000) {
    // Bit 8 is the (unused)
    // Bit 7 is the border
    // Bit 6 is the background
    // Bit 4 is the options
    if ((description >> 6) & 1) this->draw_border();
    if ((description >> 5) & 1) this->draw_background();
    if ((description >> 3) & 1) this->draw_options();
};

// No visible border stroke anymore -- see docs/DOCS.md ("mods/core/wingman/
// apps -- window border stroke removed, rounded corners now purely a
// background fill"). draw_border() stays as a deliberate no-op rather than
// being removed outright so redraw()'s bitmask callers don't need to change.
// `frames`/`padding` still drive content layout elsewhere in this file
// (the file grid, page indicator, etc.) -- untouched, this only removes the
// border ring those values used to also help draw.
void FileManager::draw_border(void) {};

void FileManager::draw_background(void) {
    // Dark edge, then real background inset by 1px on top -- see
    // docs/DOCS.md ("mods/core/wingman/apps -- window chrome redesign") for
    // why this is two layers, not three. blendAgainstUnder=false on the
    // edge: it's the first thing drawn onto a fresh Surface, so its own
    // corner AA has nothing meaningful to blend against yet -- see
    // docs/DOCS.md ("mods/core/wingman/headers/shapes.h -- draw_border()'s
    // corner AA blended against the wrong color").
    draw_rounded_rect_fill(this->window->surface, 0, 0, width, height, WINGMAN_WINDOW_CORNER_RADIUS, WINGMAN_WINDOW_EDGE_COLOR, false);
    draw_rounded_rect_fill(this->window->surface, 1, 1, width - 2, height - 2, WINGMAN_WINDOW_CORNER_RADIUS - 1, 0xFF403a39);
};

void FileManager::updateTitle(void) {
    this->window->setTitle(this->path != nullptr ? this->path : "/");
};

// See docs/DOCS.md ("mods/core/wingman/apps/explorer/explorer.cpp -- multi-column
// layout") for the column-major index math (column = idx/rowsPerColumn, row =
// idx%rowsPerColumn) shared with onKeyboard()/onMouseEvent(), and why this is
// bounded by page capacity now instead of drawing every entry unconditionally
// (the old unbounded loop could write past the window surface's pixel buffer
// for a large-enough directory -- Surface::putPixelUnsafe does no bounds check).
FileGridLayout FileManager::computeGridLayout(void) {
    FileGridLayout layout;
    int innerX = (frames - 1) * padding + thickness;
    int innerY = (frames - 1) * padding + thickness;
    int innerW = width - 2 * ((frames - 1) * padding) - 2 * thickness;
    int innerH = height - 2 * ((frames - 1) * padding) - 2 * thickness;
    layout.listStartX = padding * frames + 78 - 49;
    layout.listStartY = padding * frames + 106;
    layout.columnWidth = 200;   // matches the original single-column mouse hit-box width
    layout.columnGutter = padding;
    layout.rowHeight = 35;
    int reservedBottom = 25; // room for the "Page N/M" indicator
    int availableHeight = (innerY + innerH) - layout.listStartY - reservedBottom;
    layout.rowsPerColumn = availableHeight / layout.rowHeight;
    if (layout.rowsPerColumn < 1) layout.rowsPerColumn = 1;
    int availableWidth = (innerX + innerW) - layout.listStartX;
    layout.columnsPerPage = availableWidth / (layout.columnWidth + layout.columnGutter);
    if (layout.columnsPerPage < 1) layout.columnsPerPage = 1;
    layout.capacityPerPage = layout.rowsPerColumn * layout.columnsPerPage;
    return layout;
}

// FIXME: The Directory is listed every time the FileManager is instanciated. It should only have to be listed once.
void FileManager::draw_options(void) {
    if (!files) return;
    FileGridLayout g = computeGridLayout();
    int charAdvance = ttf_font_char_advance(2);
    int page = this->currentSelection / g.capacityPerPage;
    int pageStart = page * g.capacityPerPage;
    int pageEnd = pageStart + g.capacityPerPage;
    if (pageEnd > this->fileCount) pageEnd = this->fileCount;
    for (int i = pageStart; i < pageEnd; i++) {
        int localIndex = i - pageStart;
        int column = localIndex / g.rowsPerColumn;
        int row = localIndex % g.rowsPerColumn;
        int x = g.listStartX + column * (g.columnWidth + g.columnGutter);
        int y = g.listStartY + row * g.rowHeight;
        const char* optionString = files[i].filename;
        size_t len = strlen(optionString);
        // Draw the icon.
        if (files[i].type == VFS_NODE_FILE) {
            int iconSelection = 0;
            if (EndsWith(optionString, ".wav") == 1) {
                iconSelection = 5;
            } else if (EndsWith(optionString, ".mp3") == 1) {
                iconSelection = 5;
            } else if (EndsWith(optionString, ".elf") == 1) {
                iconSelection = 9;
            } else if (EndsWith(optionString, ".lua")) {
                iconSelection = 10;
            } else {
                iconSelection = 6;
            }
            surface_draw_icon(this->window->surface, x, y, iconSelection, 1);
        } else {
            surface_draw_icon(this->window->surface, x, y, 7, 1);
        }
        // Defensive clamp -- keep the filename inside this column's own
        // footprint so it can't bleed into the next column or the gutter.
        int textOffset = 53; // matches the original icon-to-text x delta (92 - 39)
        size_t maxChars = (charAdvance > 0) ? (size_t)((g.columnWidth - textOffset) / charAdvance) : 0;
        size_t drawLen = len < maxChars ? len : maxChars;
        for (size_t j = 0; j < drawLen; j++) {
            surface_draw_char(this->window->surface, x + textOffset + (charAdvance * j), y + 8, optionString[j], (i == currentSelection ? COLOR_B : COLOR_W), 2);
        }
    }
    // Page indicator, bottom-right of the content area.
    int totalPages = (this->fileCount + g.capacityPerPage - 1) / g.capacityPerPage;
    if (totalPages < 1) totalPages = 1;
    char pageBuf[32];
    sprintf(pageBuf, "Page %d/%d", page + 1, totalPages);
    int pbLen = (int)strlen(pageBuf);
    int innerX = (frames - 1) * padding + thickness;
    int innerY = (frames - 1) * padding + thickness;
    int innerW = width - 2 * ((frames - 1) * padding) - 2 * thickness;
    int innerH = height - 2 * ((frames - 1) * padding) - 2 * thickness;
    int pbX = innerX + innerW - (charAdvance * pbLen) - padding;
    int pbY = innerY + innerH - 20;
    for (int k = 0; k < pbLen; k++) surface_draw_char(this->window->surface, pbX + (charAdvance * k), pbY, pageBuf[k], COLOR_W, 2);
};

// Draws exactly one grid cell (icon + filename, highlighted if it's the
// current selection) -- the per-cell body of draw_options()'s loop, factored
// out so a plain selection change can repaint just the old and new
// selected cells instead of the whole page. `index` must be on the page
// currently on screen (same page as this->currentSelection) -- callers are
// responsible for falling back to a full draw_options() when a page
// boundary was crossed.
void FileManager::draw_option_cell(int index) {
    if (!files) return;
    if (index < 0 || index >= this->fileCount) return;
    FileGridLayout g = computeGridLayout();
    int charAdvance = ttf_font_char_advance(2);
    int page = index / g.capacityPerPage;
    int pageStart = page * g.capacityPerPage;
    int localIndex = index - pageStart;
    int column = localIndex / g.rowsPerColumn;
    int row = localIndex % g.rowsPerColumn;
    int x = g.listStartX + column * (g.columnWidth + g.columnGutter);
    int y = g.listStartY + row * g.rowHeight;
    // Clear this cell's own footprint first -- glyphs are alpha-blended, so
    // redrawing text without clearing first leaves ghosted edges from the
    // old glyph.
    this->window->surface->clear(x, y, g.columnWidth, g.rowHeight, 0xFF403a39);
    const char* optionString = files[index].filename;
    size_t len = strlen(optionString);
    if (files[index].type == VFS_NODE_FILE) {
        int iconSelection = 0;
        if (EndsWith(optionString, ".wav") == 1) {
            iconSelection = 5;
        } else if (EndsWith(optionString, ".mp3") == 1) {
            iconSelection = 5;
        } else if (EndsWith(optionString, ".elf") == 1) {
            iconSelection = 9;
        } else if (EndsWith(optionString, ".lua")) {
            iconSelection = 10;
        } else {
            iconSelection = 6;
        }
        surface_draw_icon(this->window->surface, x, y, iconSelection, 1);
    } else {
        surface_draw_icon(this->window->surface, x, y, 7, 1);
    }
    int textOffset = 53;
    size_t maxChars = (charAdvance > 0) ? (size_t)((g.columnWidth - textOffset) / charAdvance) : 0;
    size_t drawLen = len < maxChars ? len : maxChars;
    for (size_t j = 0; j < drawLen; j++) {
        surface_draw_char(this->window->surface, x + textOffset + (charAdvance * j), y + 8, optionString[j], (index == currentSelection ? COLOR_B : COLOR_W), 2);
    }
}

int FileManager::fileIndexAt(int x, int y) {
    FileGridLayout g = computeGridLayout();
    int rectHeight = 32;
    int page = this->currentSelection / g.capacityPerPage;
    // Bail early if x is left of the list, or past the last column.
    if (x < g.listStartX) return -1;
    int localCol = (x - g.listStartX) / (g.columnWidth + g.columnGutter);
    if (localCol < 0 || localCol >= g.columnsPerPage) return -1;
    // Bail if the point landed in the gutter between columns, not on a column itself.
    int colInnerX = (x - g.listStartX) - localCol * (g.columnWidth + g.columnGutter);
    if (colInnerX > g.columnWidth) return -1;
    // Bail early if y is above the first row, or past the last row.
    if (y < g.listStartY) return -1;
    int row = (y - g.listStartY) / g.rowHeight;
    if (row < 0 || row >= g.rowsPerColumn) return -1;
    if (y > g.listStartY + (row * g.rowHeight) + rectHeight) return -1;
    int localIndex = localCol * g.rowsPerColumn + row;
    int index = page * g.capacityPerPage + localIndex;
    if (index < 0 || index >= this->fileCount) return -1;
    return index;
}

bool FileManager::onMouseEvent(int x, int y, int dx, int dy, unsigned char buttons, unsigned char pressedEdge) {
    (void)dx;
    (void)dy;
    (void)buttons;
    // Runs on every move, not just clicks, so plain hovering (not just clicking) updates the cursor.
    set_cursor_id(fileIndexAt(x, y) != -1 ? 2 : 0);

    if (pressedEdge & 1) {
        int clicked = fileIndexAt(x, y);
        if (clicked == -1) return false;
        if (this->currentSelection == clicked) {
            bool redraw_needed = false;
            uint8_t redraw_description = 0;
            if (fileClick(&redraw_needed, &redraw_description) == false) return false;
            if (redraw_needed == false) return false;
            // printf_serial(false, NONE, "Clicked: %s\n", files[this->currentSelection].filename);
            // Trigger the same logic as pressing Enter
            this->redraw(redraw_description);
        } else {
            // A click can only land on a cell that's already on screen, so the
            // page never changes here -- just repaint the old and new selected
            // cells instead of the whole page (see draw_option_cell()).
            int old = this->currentSelection;
            this->currentSelection = clicked;
            draw_option_cell(old);
            draw_option_cell(clicked);
        }
        return true;
    };
    return false;
};

// See docs/DOCS.md ("mods/core/wingman/apps/explorer/explorer.cpp —
// running-ELF tracking") for why this lives here instead of in elf.cpp.
#define MAX_TRACKED_ELF_TASKS 16
struct RunningElfEntry {
    char filename[VFS_MAX_NAME];
    task_t* task;
    uint32_t pid; // See docs/DOCS.md ("mods/dev/tasking/tasking.cpp -- task/stack
                  // reaper"): once the reaper exists, task->state alone can't
                  // prove this entry still refers to the run we tracked -- the
                  // slot may have been reaped and recycled for an unrelated
                  // task. pid disambiguates.
};
static RunningElfEntry runningElfTasks[MAX_TRACKED_ELF_TASKS] = {};

static bool isElfAlreadyRunning(const char* filename) {
    for (int i = 0; i < MAX_TRACKED_ELF_TASKS; i++) {
        if (!runningElfTasks[i].task) continue;
        if (strcmp(runningElfTasks[i].filename, filename) != 0) continue;
        bool sameTask = runningElfTasks[i].task->pid == runningElfTasks[i].pid;
        if (sameTask && runningElfTasks[i].task->state != TASK_DEAD) return true;
        runningElfTasks[i].task = NULL; // finished, or slot recycled -- reclaim either way
    }
    return false;
}

static void trackElfTask(const char* filename, task_t* task) {
    for (int i = 0; i < MAX_TRACKED_ELF_TASKS; i++) {
        bool sameTask = runningElfTasks[i].task &&
            runningElfTasks[i].task->pid == runningElfTasks[i].pid;
        if (sameTask && runningElfTasks[i].task->state != TASK_DEAD) continue;
        strncpy(runningElfTasks[i].filename, filename, VFS_MAX_NAME - 1);
        runningElfTasks[i].filename[VFS_MAX_NAME - 1] = '\0';
        runningElfTasks[i].task = task;
        runningElfTasks[i].pid = task->pid;
        return;
    }
    // No free slot to track it in -- worst case this specific launch just
    // won't be guarded against a concurrent re-launch, nothing crashes.
}

bool FileManager::fileClick(bool* redrawNeeded, uint8_t* redraw_description) {
    const char* selection = files[this->currentSelection].filename;
    if (files[this->currentSelection].type == VFS_NODE_DIR) {
        if (strcmp(selection, "..") == 0) {
            if (this->path == nullptr) {
                // this code should never execute assuming readDirectory works correctly.
                wm_log("Illegal Directory Change\n");
                return false;
            } else {
                char* _path = parent_path(this->path);
                if (!_path) {
                    wm_log("Failed to get the parent directory.\n");
                    return false;
                } else {
                    free(this->path);
                    this->path = _path;
                    if (strcmp(this->path, "/") == 0) {
                        free(this->path);
                        this->path = nullptr;
                    }
                }
            }
        } else {
            // No Special Directory Names 
            if (this->path == nullptr) {
                size_t length = strlen(selection) + 2; // "/" + name + '\0'
                char* newPath = (char*)malloc(length);
                if (!newPath) {
                    wm_log("Failed to allocate path.\n");
                    return false;
                }
                sprintf(newPath, "/%s", selection);
                this->path = newPath;
            } else {
                size_t length = strlen(this->path) + strlen(selection) + 2; // old + "/" + name + '\0'
                char* newPath = (char*)malloc(length);
                if (!newPath) {
                    wm_log("Failed to allocate path.\n");
                    return false;
                }
                sprintf(newPath, "%s/%s", this->path, selection);
                free(this->path);
                this->path = newPath;
            }
        }
        this->updateTitle(); // Keep the title bar in sync with the just-changed path.
        this->currentSelection = 0; // Default selection to the first option, always.
        FileEntity* newFiles = readDirectory(this->path != nullptr ? this->path : "/");
        if (newFiles) {
            freeFileList(this->files);
            this->files = newFiles;
        } else {
            wm_log("Failed to load new directory.\n");
            return false;
        }
        *(redraw_description) |= 0b00111000;
        *(redrawNeeded) = true;
    } else if (files[this->currentSelection].type == VFS_NODE_FILE) {
        if (EndsWith(files[this->currentSelection].filename, ".wav") == 1) {
            const char* fname = files[this->currentSelection].filename;
            size_t len = strlen(fname);
            char* path = (char*)malloc(len + 2);
            if (!path) {
                wm_log("Failed to allocate path buffer\n");
                return false;
            }
            path[0] = '/';
            memcpy(path + 1, fname, len + 1);
            vfs_node_t* node = vfs_find(path);
            uint32_t buffer_len = node ? (uint32_t)node->size : 0;
            FILE* file = fopen(path, "r");
            free(path);
            if (!file || buffer_len == 0) {
                wm_log("Failed to open WAV file.\n");
                if (file) fclose(file);
                return false;
            }
            char* buffer = (char*)malloc(buffer_len);
            fread(buffer, 1, buffer_len, file);
            fclose(file);
            // sys_audio_play_wav copies buffer into its own kernel-owned
            // allocation before returning, so it's safe to free ours right
            // away -- see docs/DOCS.md ("mods/dev/syscall/syscall.cpp --
            // fire-and-forget audio syscalls") for why this goes through a
            // syscall instead of calling play_wav() directly (real AC97
            // port I/O, needs to stay ring-0-reachable once this task is
            // ring 1) and why this also fixes a real pre-existing
            // use-after-free (the old code freed `buffer` immediately after
            // play_wav() returned, even though play_wav() is asynchronous).
            syscall(SYS_NR_AUDIO_PLAY_WAV, (uint32_t)buffer, buffer_len, 0, 0, 0);
            free(buffer);
        } else if (EndsWith(files[this->currentSelection].filename, ".mp3") == 1) {
            const char* fname = files[this->currentSelection].filename;
            size_t len = strlen(fname);
            char* path = (char*)malloc(len + 2);
            if (!path) {
                wm_log("Failed to allocate path buffer\n");
                return false;
            }
            path[0] = '/';
            memcpy(path + 1, fname, len + 1);
            vfs_node_t* node = vfs_find(path);
            uint32_t buffer_len = node ? (uint32_t)node->size : 0;
            FILE* file = fopen(path, "r");
            free(path);
            if (!file || buffer_len == 0) {
                wm_log("Failed to open MP3 file.\n");
                if (file) fclose(file);
                return false;
            }
            char* buffer = (char*)malloc(buffer_len);
            fread(buffer, 1, buffer_len, file);
            fclose(file);
            // Fire-and-forget, same as the WAV branch above -- sys_audio_play_mp3
            // parses and copies buffer into its own kernel-owned allocation
            // before returning, so there's no need to block here (the old
            // hlt-poll loop waiting on AC97IsPlaying() is gone) or wait to
            // free our own buffer.
            syscall(SYS_NR_AUDIO_PLAY_MP3, (uint32_t)buffer, buffer_len, 0, 0, 0);
            free(buffer);
        } else if (EndsWith(files[this->currentSelection].filename, ".elf") == 1) {
            openPath:
                const char* fname = files[this->currentSelection].filename;
                if (isElfAlreadyRunning(fname)) {
                    wm_log("ELF: already running, ignoring launch request.\n");
                    return false;
                }
                size_t len = strlen(fname);
                char* path = (char*)malloc(len + 2);
                if (!path) {
                    wm_log("Failed to allocate path buffer\n");
                    return false;
                }
                path[0] = '/';
                memcpy(path + 1, fname, len + 1);
                vfs_node_t* node = vfs_find(path);
                uint32_t buffer_len = node ? (uint32_t)node->size : 0;
                FILE* file = fopen(path, "r");
                free(path);
            if (!file || buffer_len == 0) {
                wm_log("Failed to open ELF file.\n");
                if (file) fclose(file);
                return false;
            }
            char* buffer = (char*)malloc(buffer_len);
            fread(buffer, 1, buffer_len, file);
            fclose(file);
            void* entry = elf_load_file(buffer, buffer_len);
            if (entry) {
                // See docs/DOCS.md ("mods/dev/elf/elf.cpp — elf_spawn()")
                // for why buffer is intentionally NOT freed here on success.
                task_t* task = elf_spawn(entry);
                if (task) trackElfTask(fname, task);
                else free(buffer);
            } else {
                wm_log("Failed to load ELF (no entry point)\n");
                free(buffer);
            }
        }
    }
    return true; // success
}

// Moves currentSelection to `next` and repaints. If `next` lands on the same
// page as the old selection, only the two affected cells are redrawn (see
// draw_option_cell()); a page-crossing move still needs the full
// draw_options() pass since every visible cell's contents change.
void FileManager::moveSelection(int next) {
    FileGridLayout g = computeGridLayout();
    int old = this->currentSelection;
    this->currentSelection = next;
    if (old / g.capacityPerPage == next / g.capacityPerPage) {
        draw_option_cell(old);
        draw_option_cell(next);
    } else {
        this->redraw(0b00111000);
    }
}

bool FileManager::onKeyboard(char key, bool shift, bool meta, unsigned char scancode) {
    bool redrawNeeded = false; // prevents other keys from redrawing.
    uint8_t redraw_description = 0;
    if (key == 's') {
        if (this->currentSelection + 1 < this->fileCount) {
            moveSelection(this->currentSelection + 1);
            redrawNeeded = true;
        }
    } else if (key == 'w') {
        if (this->currentSelection > 0) {
            moveSelection(this->currentSelection - 1);
            redrawNeeded = true;
        }
    } else if (key == 'd') {
        // See docs/DOCS.md ("mods/core/wingman/apps/explorer/explorer.cpp --
        // multi-column layout") -- +/- rowsPerColumn jumps a whole column,
        // and crossing a page's last column naturally rolls into the next
        // page's first column since page is just column/columnsPerPage.
        FileGridLayout g = computeGridLayout();
        int next = this->currentSelection + g.rowsPerColumn;
        if (next >= this->fileCount) next = this->fileCount - 1;
        if (next != this->currentSelection && next >= 0) {
            moveSelection(next);
            redrawNeeded = true;
        }
    } else if (key == 'a') {
        FileGridLayout g = computeGridLayout();
        int prev = this->currentSelection - g.rowsPerColumn;
        if (prev < 0) prev = 0;
        if (prev != this->currentSelection) {
            moveSelection(prev);
            redrawNeeded = true;
        }
    } else if (key == '\n') {
        if (fileClick(&redrawNeeded, &redraw_description) == false) return false;
        if (redrawNeeded) this->redraw(redraw_description);
    }
    return redrawNeeded;
}

FileManager::~FileManager() {
    freeFileList(this->files);
    free(this->path);
    return;
}