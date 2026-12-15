/* the parts of nival-shell */
#pragma once
#include <X11/Xlib.h>
#include <glib.h>
#include <stdbool.h>
#include <cairo/cairo.h>
void dock_start(void);
void dock_root_event(XEvent *e);
const long *dock_recent(int *n);
GArray *dock_windows(void);                    /* longs: the windows the dock shows */
cairo_surface_t *dock_icon(Window w);          /* the dock's icon for an open window, or NULL */
void notify_start(void);
void notify_icons_changed(void);
void switcher_start(void);
void switcher_step(int direction);
void widgets_start(void);
void widgets_place(void);
void appmenu_start(void);
void appmenu_toggle(void);
void appmenu_open(void);
void appmenu_close(void);
bool appmenu_is_open(void);
void appmenu_icons_changed(void);
