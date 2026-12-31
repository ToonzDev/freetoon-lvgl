/* The folder with FreeToon's own files: /mnt/data on a Toon, "." on a PC.
 * TOONUI_DATA_DIR (sim, tests) is up to the caller.
 *
 * Read-only for now is still that folder (#180): on a Toon 1 with ReToon,
 * toon-boilerd makes /mnt/data read-only after it saved its state, and the boot
 * script makes it writable again at most 20 s later. FreeToon starting in
 * between took "." and came up with the default home screen. */
#ifndef DATA_DIR_H
#define DATA_DIR_H

#include <errno.h>
#include <unistd.h>

static inline const char * data_dir_default(void) {
    if (access("/mnt/data", W_OK) == 0 || errno == EROFS) return "/mnt/data";
    return ".";
}

#endif
