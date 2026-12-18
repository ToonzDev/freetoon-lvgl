/* layout_move.c: see layout_move.h. */
#include "layout_move.h"
#include "layout.h"     /* LAYOUT_COLS, LAYOUT_ROWS */
#include <string.h>

int lm_valid(const lm_rect_t * o, int n, int col, int row, int w, int h) {
    if (col < 0 || row < 0 || col + w > LAYOUT_COLS || row + h > LAYOUT_ROWS) return 0;
    for (int i = 0; i < n; i++)
        if (col < o[i].col + o[i].w && o[i].col < col + w && row < o[i].row + o[i].h && o[i].row < row + h) return 0;
    return 1;
}

static const int DC[4] = { 1, -1, 0, 0 };    /* LM_RIGHT, LM_LEFT, LM_BOTTOM, LM_TOP */
static const int DR[4] = { 0, 0, 1, -1 };

int lm_steps(const lm_rect_t * o, int n, const lm_rect_t * s, lm_step_t out[4]) {
    int k = 0;
    for (int d = 0; d < 4; d++)
        if (lm_valid(o, n, s->col + DC[d], s->row + DR[d], s->w, s->h)) {
            out[k].dir = d; out[k].col = s->col + DC[d]; out[k].row = s->row + DR[d]; k++;
        }
    return k;
}

int lm_jumps(const lm_rect_t * o, int n, const lm_rect_t * s, lm_step_t * out, int max) {
    /* Label every place the tile fits with the region it belongs to (places that are one step apart are
     * one region), flood fill from the places in row-major order. The region of the tile itself is
     * skipped; of every other region the first place in row-major order is a jump. */
    static signed char reg[LAYOUT_ROWS][LAYOUT_COLS];
    memset(reg, 0, sizeof reg);                         /* 0 = not looked at, -1 = tile does not fit here */
    static signed char qc[LAYOUT_ROWS * LAYOUT_COLS], qr[LAYOUT_ROWS * LAYOUT_COLS];
    int fit[LAYOUT_ROWS][LAYOUT_COLS];
    for (int r = 0; r < LAYOUT_ROWS; r++)
        for (int c = 0; c < LAYOUT_COLS; c++) fit[r][c] = lm_valid(o, n, c, r, s->w, s->h);
    int next = 1, k = 0, own = 0;
    if (s->col >= 0 && s->col < LAYOUT_COLS && s->row >= 0 && s->row < LAYOUT_ROWS && fit[s->row][s->col]) {
        own = next++;                                   /* flood fill from the tile's own place first */
        int h = 0, t = 0;
        qc[t] = (signed char)s->col; qr[t++] = (signed char)s->row; reg[s->row][s->col] = (signed char)own;
        while (h < t) {
            int c = qc[h], r = qr[h++];
            for (int d = 0; d < 4; d++) {
                int nc = c + DC[d], nr = r + DR[d];
                if (nc < 0 || nr < 0 || nc >= LAYOUT_COLS || nr >= LAYOUT_ROWS || !fit[nr][nc] || reg[nr][nc]) continue;
                reg[nr][nc] = (signed char)own; qc[t] = (signed char)nc; qr[t++] = (signed char)nr;
            }
        }
    }
    for (int r = 0; r < LAYOUT_ROWS; r++)
        for (int c = 0; c < LAYOUT_COLS; c++) {
            if (!fit[r][c] || reg[r][c]) continue;
            int id = next++, h = 0, t = 0;
            qc[t] = (signed char)c; qr[t++] = (signed char)r; reg[r][c] = (signed char)id;
            while (h < t) {
                int cc = qc[h], rr = qr[h++];
                for (int d = 0; d < 4; d++) {
                    int nc = cc + DC[d], nr = rr + DR[d];
                    if (nc < 0 || nr < 0 || nc >= LAYOUT_COLS || nr >= LAYOUT_ROWS || !fit[nr][nc] || reg[nr][nc]) continue;
                    reg[nr][nc] = (signed char)id; qc[t] = (signed char)nc; qr[t++] = (signed char)nr;
                }
            }
            if (k < max) { out[k].dir = -1; out[k].col = c; out[k].row = r; k++; }   /* first place of the region */
        }
    (void)own;
    return k;
}
