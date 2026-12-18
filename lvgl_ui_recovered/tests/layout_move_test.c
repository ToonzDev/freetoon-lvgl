/* layout_move_test: where a tile can go in the layout editors (layout_move.c).
 * The scenarios are the ones of the mockups (le7): space to walk, one place further on, boxed in with free
 * places elsewhere, completely full, two separate free regions, free places that are too small. */
#include "../src/layout_move.h"
#include "../src/layout.h"
#include <stdio.h>
#include <string.h>

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

typedef struct { const char * name; int col, row, w, h; } T;

/* Build `others` from the tiles except tile `sel`. */
static int others_of(const T * t, int n, int sel, lm_rect_t * o) {
    int k = 0;
    for (int i = 0; i < n; i++) if (i != sel) o[k++] = (lm_rect_t){ t[i].col, t[i].row, t[i].w, t[i].h };
    return k;
}
static void run(const char * name, const T * t, int n, int sel, const char * want_steps, int nj, const int (*wj)[2]) {
    lm_rect_t o[40]; lm_step_t st[4], js[16];
    int no = others_of(t, n, sel, o);
    lm_rect_t self = { t[sel].col, t[sel].row, t[sel].w, t[sel].h };
    int ns = lm_steps(o, no, &self, st);
    char got[8] = "";
    for (int i = 0; i < ns; i++) strcat(got, st[i].dir == LM_RIGHT ? "r" : st[i].dir == LM_LEFT ? "l" : st[i].dir == LM_BOTTOM ? "b" : "t");
    CHECK(!strcmp(got, want_steps), "%s: steps '%s', want '%s'", name, got, want_steps);
    for (int i = 0; i < ns; i++) {   /* every step is a cell away and valid */
        int dc = st[i].col - self.col, dr = st[i].row - self.row;
        CHECK((dc * dc + dr * dr) == 1, "%s: step %d is not one cell away", name, i);
        CHECK(lm_valid(o, no, st[i].col, st[i].row, self.w, self.h), "%s: step %d is not a valid place", name, i);
    }
    int j = lm_jumps(o, no, &self, js, 16);
    CHECK(j == nj, "%s: %d jumps, want %d", name, j, nj);
    for (int i = 0; i < j && i < nj; i++) {
        CHECK(js[i].dir == -1, "%s: jump %d has dir %d", name, i, js[i].dir);
        CHECK(js[i].col == wj[i][0] && js[i].row == wj[i][1], "%s: jump %d at %d,%d, want %d,%d", name, i, js[i].col, js[i].row, wj[i][0], wj[i][1]);
        CHECK(lm_valid(o, no, js[i].col, js[i].row, self.w, self.h), "%s: jump %d is not a valid place", name, i);
    }
}

int main(void) {
    /* 1: room to walk everywhere: four steps, no jump */
    { T t[] = { {"A",0,0,4,2}, {"B",8,0,4,2}, {"Weer",4,3,3,2}, {"C",0,6,4,2}, {"D",8,6,4,2} };
      run("1 room to walk", t, 5, 2, "rlbt", 0, NULL); }
    /* 2: the home screen of the mockups: right and down; the free corner at the bottom right is a jump */
    { T t[] = { {"Klok",0,0,4,3}, {"Energie",4,0,4,3}, {"Thermostaat",8,0,4,4}, {"Weer",0,3,3,2}, {"Afval",4,3,4,2},
                {"Agenda",0,6,5,2}, {"Buienradar",5,6,3,2}, {"Gas",8,4,4,2} };
      static const int w[][2] = { {8,6} };
      run("2 one place further on", t, 8, 3, "rb", 1, w); }
    /* 3: boxed in: no step; one jump per free region (four corners) */
    { T t[] = { {"Boven",4,0,3,3}, {"Links",0,3,4,2}, {"Rechts",7,3,5,2}, {"Weer",4,3,3,2}, {"Onder",4,5,3,3}, {"Rand",0,5,4,1} };
      static const int w[][2] = { {0,0}, {7,0}, {7,5}, {0,6} };
      run("3 boxed in", t, 6, 3, "", 4, w); }
    /* 4: completely full */
    { T t[] = { {"Boven",0,0,12,3}, {"Links",0,3,4,2}, {"Rechts",7,3,5,2}, {"Weer",4,3,3,2}, {"O1",0,5,4,3}, {"O2",4,5,3,3}, {"O3",7,5,5,3} };
      run("4 full", t, 7, 3, "", 0, NULL); }
    /* 5: two separate free regions */
    { T t[] = { {"Weer",0,0,3,2}, {"Muur",3,0,1,8}, {"Onder",0,2,3,1}, {"Boven",4,0,8,3} };
      static const int w[][2] = { {0,3}, {4,3} };
      run("5 two regions", t, 4, 0, "", 2, w); }
    /* 6: the free places are too small for this tile */
    { T t[] = { {"TL",0,0,4,3}, {"TR",7,0,5,3}, {"Boven",4,0,3,3}, {"Links",0,3,4,2}, {"Rechts",7,3,5,2}, {"Weer",4,3,3,2},
                {"Onder",4,5,3,3}, {"A",0,5,4,1}, {"B",0,7,3,1}, {"C",8,5,4,2}, {"D",8,7,2,1} };
      run("6 too small", t, 11, 5, "", 0, NULL); }
    /* a 1x1 tile alone: four steps in the middle, two in a corner, never a jump */
    { T t[] = { {"x",5,4,1,1} };  run("7 1x1 middle", t, 1, 0, "rlbt", 0, NULL); }
    { T t[] = { {"x",0,0,1,1} };  run("8 1x1 corner", t, 1, 0, "rb", 0, NULL); }
    { T t[] = { {"x",11,7,1,1} }; run("9 1x1 other corner", t, 1, 0, "lt", 0, NULL); }
    /* a tile as big as the grid cannot move */
    { T t[] = { {"x",0,0,12,8} }; run("10 whole grid", t, 1, 0, "", 0, NULL); }
    /* a full-width tile can only move up and down */
    { T t[] = { {"x",0,3,12,2} }; run("11 full width", t, 1, 0, "bt", 0, NULL); }
    /* diagonal is no step: a 1x1 tile at 0,0 with both neighbours taken is cut off from the rest */
    { T t[] = { {"x",0,0,1,1}, {"a",1,0,1,1}, {"b",0,1,1,1} };
      static const int w[][2] = { {2,0} };
      run("12 diagonal", t, 3, 0, "", 1, w); }
    /* a place next to the tile that is blocked only by the tile itself stays a step (the tile does not block itself) */
    { T t[] = { {"x",2,2,3,3} };  run("13 own place does not block", t, 1, 0, "rlbt", 0, NULL); }
    /* lm_valid edges */
    { lm_rect_t o[1] = { {4,3,2,2} };
      CHECK(lm_valid(o, 1, 0, 0, 4, 3), "valid next to a tile");
      CHECK(!lm_valid(o, 1, 3, 2, 2, 2), "overlap at the corner is invalid");
      CHECK(!lm_valid(o, 1, 11, 0, 2, 1), "outside on the right is invalid");
      CHECK(!lm_valid(o, 1, 0, 7, 1, 2), "outside at the bottom is invalid");
      CHECK(!lm_valid(o, 1, -1, 0, 1, 1), "negative column is invalid");
      CHECK(lm_valid(o, 1, 11, 7, 1, 1), "the last cell is valid"); }

    printf("layout_move_test: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
