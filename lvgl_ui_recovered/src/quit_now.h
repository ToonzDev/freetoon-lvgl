/* The end of this process, for a restart: the log goes out, the rest does not wait.
 * Not fflush(NULL): that takes the lock of every open FILE, and a thread that is reading from a popen()ed curl holds
 * the lock of its own until something comes in. A client Toon listens to its master that way all day: with the network
 * away, "Indeling wordt toegepast" stood on the screen for 2 min 39 s (2 Jan 2027). Files with something to keep are
 * closed by who wrote them. */
#ifndef QUIT_NOW_H
#define QUIT_NOW_H

#include <stdio.h>
#include <unistd.h>

static inline void flush_log(void) { fflush(stdout); fflush(stderr); }
static inline void quit_now(int rc) { flush_log(); _exit(rc); }

#endif
