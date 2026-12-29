/* The setpoint on the screen after a change made here - see setpoint_hold.h. */
#include "setpoint_hold.h"
#include "boxtalk.h"
#include <pthread.h>
#include <time.h>

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static int       g_held;            /* our own change counts */
static long long g_until;           /* ... until this moment (ms) */
static float     g_reported;        /* the last report since our own change; 0 = none */

#ifndef SETPOINT_NOW_MS
static long long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
#define SETPOINT_NOW_MS() now_ms()
#endif

static void release(void) {         /* under g_mu */
    g_held = 0;
    if (g_reported > 0) toon_state.setpoint = g_reported;
}

void setpoint_own(float temp) {
    pthread_mutex_lock(&g_mu);
    g_held  = 1;
    g_until = SETPOINT_NOW_MS() + SETPOINT_HOLD_MS;
    g_reported = 0;
    toon_state.setpoint = temp;
    pthread_mutex_unlock(&g_mu);
}

void setpoint_report(float temp) {
    pthread_mutex_lock(&g_mu);
    g_reported = temp;
    if (!g_held || SETPOINT_NOW_MS() >= g_until) {
        g_held = 0;
        toon_state.setpoint = temp;
    }
    pthread_mutex_unlock(&g_mu);
}

void setpoint_follow(void) {
    pthread_mutex_lock(&g_mu);
    if (g_held) release();
    pthread_mutex_unlock(&g_mu);
}

void setpoint_tick(void) {
    pthread_mutex_lock(&g_mu);
    if (g_held && SETPOINT_NOW_MS() >= g_until) release();
    pthread_mutex_unlock(&g_mu);
}
