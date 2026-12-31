/* data_dir.h: where FreeToon's files are, also while /mnt/data is read-only (#180). */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int fake_rc, fake_errno;
static int fake_access(const char * p, int mode) {
    (void)p; (void)mode;
    if (fake_rc) errno = fake_errno;
    return fake_rc;
}
#define access fake_access
#include "../src/data_dir.h"

static int fails;
static void check(const char * what, int rc, int err, const char * want) {
    fake_rc = rc; fake_errno = err;
    errno = EROFS;                       /* left over from an earlier call: must not matter */
    if (rc) errno = 0;
    const char * got = data_dir_default();
    if (strcmp(got, want)) { printf("FAIL %s: %s, expected %s\n", what, got, want); fails++; }
}

int main(void) {
    check("writable", 0, 0, "/mnt/data");
    check("read-only for now", -1, EROFS, "/mnt/data");
    check("not there (PC)", -1, ENOENT, ".");
    check("someone else's folder (PC)", -1, EACCES, ".");
    printf("data_dir: %d failed\n", fails);
    return fails != 0;
}
