/* Nival glass kit: shared drawing and window helpers for Nival's C programs.
 * Plain Xlib + cairo + pango, no toolkit. */
#pragma once
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <pango/pangocairo.h>
#include <glib.h>
#include <stdbool.h>

typedef struct {
	Display *d;
	int screen;
	Window root;
	Visual *visual;     /* 32-bit, so windows can be see-through */
	Colormap cmap;
	double dpi;
	char home[512], run[512];
} Glass;
extern Glass G;

typedef struct GWin {
	Window id;
	int x, y, w, h;
	bool mapped;
	cairo_surface_t *img;           /* the frame being drawn, reused while the size stays */
	GC gc;
	void (*draw)(struct GWin *, cairo_t *);
	void (*event)(struct GWin *, XEvent *);
	void *data;
	struct GWin *next;
} GWin;

void glass_init(void);
void glass_run(void);                              /* the main loop */
Atom A(const char *name);

GWin *gwin_new(const char *title, const char *res_name, const char *res_class, const char *type,
               bool override, long events);
void gwin_move_resize(GWin *w, int x, int y, int width, int height);
void gwin_show(GWin *w);
void gwin_hide(GWin *w);
void gwin_raise(GWin *w);
void gwin_redraw(GWin *w);                         /* draws now, off screen first: no flicker */
void gwin_input_rects(GWin *w, XRectangle *r, int n);    /* where clicks land; n = 0: nowhere */
void gwin_shape_rects(GWin *w, XRectangle *r, int n);    /* what is visible (and blurred) */
void gwin_destroy(GWin *w);

/* drawing */
void rounded(cairo_t *cr, double x, double y, double w, double h, double r);
void rim(cairo_t *cr, double x0, double y0, double x1, double y1, const double *stops, int n, double width);
PangoLayout *text(cairo_t *cr, const char *font, const char *s);
void text_size(PangoLayout *l, int *w, int *h);
cairo_surface_t *icon_load(const char *name, int size);   /* theme name or path; NULL while it is being made */
extern bool icon_waiting;
cairo_surface_t *icon_from_argb(const unsigned long *data, int w, int h, int size);
void glass_clear(cairo_t *cr);

/* X helpers */
unsigned char *prop(Window w, const char *name, Atom type, unsigned long *n, int *format);
long *prop32(Window w, const char *name, unsigned long *n);
char *window_title(Window w);
char *window_class(Window w);
bool window_has(Window w, const char *list_prop, const char *atom_name);
void client_message(Window w, const char *type, long a, long b, long c, long d, long e);
void mouse_at(int *x, int *y);

/* monitors */
typedef struct { int x, y, w, h; bool primary; } Mon;
int monitors(Mon *out, int max);
Mon monitor_at(int x, int y);                      /* the screen a point is on */
Mon monitor_of_mouse(void);

/* misc */
char *slurp(const char *path);
const char *battery_file(const char *what);   /* the laptop's battery: BAT0, BAT1, BATT... */
double now(void);
void launch_desktop(const char *path);             /* runs a .desktop file's program */
char *desktop_get(const char *path, const char *key);   /* a key from [Desktop Entry] */
void spawn(const char *const argv[]);

/* glass pop-up menus (menu.c) */
typedef struct GlassMenu GlassMenu;
GlassMenu *gmenu_new(void);
void gmenu_add(GlassMenu *m, const char *label, void (*cb)(void *), void *data, void (*free_data)(void *));
void gmenu_separator(GlassMenu *m);
GlassMenu *gmenu_submenu(GlassMenu *m, const char *label);
void gmenu_popup(GlassMenu *m, int x, int y, void (*closed)(void *), void *data);   /* frees itself when closed */
bool gmenu_open(void);
extern void (*glass_root_event)(XEvent *);
extern void (*glass_icons_changed)(void);

/* the Settings glass recipe: smoked body, soft glints, a rim lit from the top left */
void glass_panel(cairo_t *cr, double w, double h, bool urgent);
cairo_surface_t *png_fit(const char *path, int w, int h);       /* a PNG scaled to fit, or NULL */
cairo_surface_t *icon_symbolic(const char *name, int size);      /* name-symbolic in white, else name */
void gwin_opacity(GWin *w, double a);
/* time between two animation frames on the fastest screen that is on: 16 ms at 60 Hz, 7 at 144, 5 at 200 */
int frame_ms(void);
