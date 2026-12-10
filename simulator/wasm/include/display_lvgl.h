/* Simulator stand-in: the display is a frame buffer read by the page. */
#ifndef _SIM_DISPLAY_LVGL_H_
#define _SIM_DISPLAY_LVGL_H_
void lv_port_disp_init(void);
void lv_port_disp_light(void);   // the board's backlight on; nothing here
void lv_port_disp_backlight(unsigned char level);   // sim_main.c: the level the page shades the screen by
#endif
