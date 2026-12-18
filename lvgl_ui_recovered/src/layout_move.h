#ifndef LAYOUT_MOVE_H
#define LAYOUT_MOVE_H

/* layout_move: where can a tile (or dim block) go, for the layout editors (no LVGL, host-testable).
 *
 * Moving does not use dragging. The editor shows
 *   - a STEP for every direction the tile can move one cell (left, right, up, down), and
 *   - a JUMP for every free region the tile cannot walk to (other tiles are in the way): one target
 *     per region, the top-left most place where the tile fits. Once there, the tile can walk on.
 * `others` are the rectangles of every other visible tile on the same page. */

typedef struct { int col, row, w, h; } lm_rect_t;

enum { LM_RIGHT = 0, LM_LEFT, LM_BOTTOM, LM_TOP };

typedef struct { int dir; int col, row; } lm_step_t;   /* dir: LM_xxx for a step, -1 for a jump */

/* 1 when a w x h tile at (col,row) is on the grid and overlaps none of the others. */
int lm_valid(const lm_rect_t * others, int n, int col, int row, int w, int h);

/* The steps `self` can make: fills out[0..3], returns the count. */
int lm_steps(const lm_rect_t * others, int n, const lm_rect_t * self, lm_step_t out[4]);

/* The jumps for the regions `self` cannot walk to: fills out[0..max-1], returns the count. */
int lm_jumps(const lm_rect_t * others, int n, const lm_rect_t * self, lm_step_t * out, int max);

#endif /* LAYOUT_MOVE_H */
