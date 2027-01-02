/* quit_now.h: a restart does not wait for a thread that is reading from a command that says nothing.
 *   make test-quit-now */
#include "../src/quit_now.h"
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>

static volatile int reading;
static void * reader(void * a) {
    FILE * p = popen("exec sleep 20", "r");          /* the master's line, with the network away */
    char b[64];
    (void)a;
    reading = 1;
    if (p) { while (fgets(b, sizeof b, p)) {} pclose(p); }
    return NULL;
}
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

int main(void) {
    int fd[2];
    if (pipe(fd)) return 2;
    double t0 = now();
    pid_t c = fork();
    if (c == 0) {
        setpgid(0, 0);
        dup2(fd[1], 1); close(fd[0]); close(fd[1]);  /* stdout is a pipe: what is printed waits in its buffer */
        pthread_t t;
        pthread_create(&t, NULL, reader, NULL);
        while (!reading) usleep(1000);
        usleep(300 * 1000);                          /* it waits in fgets() now */
        printf("the last line\n");
        quit_now(7);
    }
    close(fd[1]);
    int st = 0, done = 0;
    while (!done && now() - t0 < 5) { done = waitpid(c, &st, WNOHANG) == c; usleep(10 * 1000); }
    double took = now() - t0;
    kill(-c, SIGKILL);                               /* the sleep, and the process when it hangs */
    char b[64] = "";
    ssize_t n = read(fd[0], b, sizeof b - 1);
    int ok = done && WIFEXITED(st) && WEXITSTATUS(st) == 7 && n > 0 && !strcmp(b, "the last line\n");
    printf("%s quit_now: ended=%d after %.1f s, the log's last line %s\n", ok ? "ok  " : "FAIL", done, took, n > 0 ? "came out" : "is lost");
    return !ok;
}
