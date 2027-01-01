/* toon2_touch.c: the Toon 2 touchscreen for LVGL (main.c and bootpick.c). The Toon 1 has toon1_touch.c.
 * Every press and release is reported, also when they arrive together, as a click over VNC does: see touch_tap.h (#178). */
#ifndef TOON1
#include "lvgl/lvgl.h"
#include "display.h"
#include "touch_tap.h"
#include "tile_slots.h"

extern int  evdev_fd;                /* lv_drivers/indev/evdev.c: evdev_set_file() opens it */
extern void ui_mark_activity(void);  /* ui_stack.c: any press resets the idle timer, and wakes a dimmed Toon */
extern int  ui_is_dimmed(void);

void toon2_touch_read(lv_indev_drv_t * drv, lv_indev_data_t * data) {
    static touch_tap_t t;
    if (touch_tap_read(evdev_fd, &t) && drv->read_timer) lv_timer_ready(drv->read_timer);   /* the rest on the next pass */
    data->point.x = t.x < 0 ? 0 : t.x >= DISP_HOR ? DISP_HOR - 1 : t.x;
    data->point.y = t.y < 0 ? 0 : t.y >= DISP_VER ? DISP_VER - 1 : t.y;
    data->state   = t.down ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL;
    static int was_pressed = 0;
    if (touch_tap_activity(&t, ui_is_dimmed())) ui_mark_activity();
    if (t.down && !was_pressed)      /* only the press itself, as toon1_touch.c */
        tile_slots_rot_touch_at(data->point.x, data->point.y);   /* a tile must not change under the finger */
    was_pressed = t.down;
}
#endif
