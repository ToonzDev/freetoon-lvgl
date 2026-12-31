/* waste_kinds.c: leave out the kinds of waste the user has no bin for. See waste_kinds.h. */
#include "waste_kinds.h"
#include <stdio.h>
#include <string.h>

void waste_kind_clean(char * name) {
    char * w = name;
    for (const char * r = name; *r; r++) {
        unsigned char c = (unsigned char)*r;
        if (c == '|') c = '/';
        if (c < 0x20) c = ' ';
        if (c == ' ' && w == name) continue;
        *w++ = (char)c;
    }
    while (w > name && w[-1] == ' ') w--;
    *w = 0;
}

/* The start of `name` in the list, or NULL. */
static const char * find(const char * list, const char * name) {
    size_t n = strlen(name);
    if (!n) return NULL;
    for (const char * p = list; *p; ) {
        size_t k = strcspn(p, "|");
        if (k == n && !memcmp(p, name, n)) return p;
        p += k;
        if (*p) p++;
    }
    return NULL;
}

int waste_hidden_has(const char * list, const char * name) { return find(list, name) != NULL; }

void waste_hidden_set(char * list, size_t size, const char * name, int off) {
    const char * at = find(list, name);
    size_t n = strlen(name);
    if (!off) {
        if (!at) return;
        char * p = list + (at - list);
        char * rest = p + n;
        if (*rest) rest++;                                     /* the '|' behind it */
        memmove(p, rest, strlen(rest) + 1);
        size_t len = strlen(list);
        if (len && list[len - 1] == '|') list[len - 1] = 0;    /* it was the last one */
        return;
    }
    if (at || !n || n + 1 > size) return;
    while (list[0] && strlen(list) + 1 + n + 1 > size) {       /* full: the oldest name goes */
        char * bar = strchr(list, '|');
        if (bar) memmove(list, bar + 1, strlen(bar + 1) + 1);
        else list[0] = 0;
    }
    size_t len = strlen(list);
    snprintf(list + len, size - len, "%s%s", len ? "|" : "", name);
}

int waste_filter(const waste_event_t * raw, int n, const char * hidden, const char * today,
                 waste_item_t items[WASTE_TYPES], waste_event_t * events, int max) {
    int ne = 0, ni = 0;
    memset(items, 0, WASTE_TYPES * sizeof items[0]);
    for (int i = 0; i < n; i++) {
        if (!raw[i].label[0] || strcmp(raw[i].date, today) < 0 || waste_hidden_has(hidden, raw[i].label)) continue;
        if (ne < max) events[ne++] = raw[i];
        int k = 0;
        while (k < ni && strcmp(items[k].label, raw[i].label)) k++;
        if (k == ni && ni < WASTE_TYPES) {                     /* sorted by date: the first one is the soonest */
            memcpy(items[ni].label, raw[i].label, sizeof items[ni].label);
            memcpy(items[ni].date, raw[i].date, sizeof items[ni].date);
            ni++;
        }
    }
    return ne;
}

int waste_kinds_of(const waste_event_t * raw, int n, const char * today, waste_kind_row_t * out, int max) {
    int c = 0;
    for (int i = 0; i < n; i++) {
        if (!raw[i].label[0] || strcmp(raw[i].date, today) < 0) continue;
        int k = 0;
        while (k < c && strcmp(out[k].label, raw[i].label)) k++;
        if (k < c || c >= max) continue;
        int at = c;                                            /* by name, so the rows do not change places every week */
        while (at > 0 && strcmp(out[at - 1].label, raw[i].label) > 0) { out[at] = out[at - 1]; at--; }
        memcpy(out[at].label, raw[i].label, sizeof out[at].label);
        memcpy(out[at].date, raw[i].date, sizeof out[at].date);
        c++;
    }
    return c;
}
