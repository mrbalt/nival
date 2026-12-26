/* A small immediate-mode UI on top of the glass kit: each frame the program draws its controls and
 * asks whether they were clicked or changed. Looks follow the Settings style sheet. */
#pragma once
#include "glass.h"

typedef struct { double x, y, w, h; } Rect;

typedef struct UI {
	GWin *win;
	cairo_t *cr;
	int mx, my;                 /* mouse, window coordinates */
	bool down;                  /* button 1 held */
	bool pressed, released;     /* this frame */
	int wheel;                  /* +1 down, -1 up, this frame */
	char *active;               /* control the press started on */
	char *focus;                /* text box with the keyboard */
	bool hit_any;               /* the press landed on a control */
	char typed[64];
	KeySym key;
	unsigned key_state;
	GHashTable *anim;           /* id -> double*, eased hover amounts */
	bool again;                 /* something is still moving: draw another frame */
	double accent[3];
	double last;
	XIC ic;
	double oy;                  /* how far the current scroll area is scrolled */
	bool in_scroll;
	double saved_my;
} UI;

void ui_init(UI *u, GWin *w);
bool ui_event(UI *u, XEvent *e);      /* true: the window should be drawn again */
void ui_begin(UI *u, cairo_t *cr);
void ui_end(UI *u);                   /* call after drawing; clears this frame's clicks and keys */
void ui_read_accent(UI *u);

bool ui_inside(UI *u, Rect r);
double ui_ease(UI *u, const char *id, double goal, double speed);

/* drawing */
int ui_text(UI *u, const char *s, const char *font, double x, double y, double alpha, int width, bool shadow);
int ui_text_height(UI *u, const char *s, const char *font, int width);
int ui_text_width(UI *u, const char *s, const char *font);
void ui_glass_surface(UI *u, Rect r, double radius, double hover, bool on, double press, bool disabled);

/* controls; flags below */
enum { UI_ON = 1, UI_ROUND = 2, UI_DISABLED = 4, UI_BOLD = 8 };
bool ui_hit(UI *u, const char *id, Rect r);                   /* a click on something you draw yourself */
bool ui_button(UI *u, const char *id, Rect r, const char *label, int flags);
bool ui_slider(UI *u, const char *id, Rect r, double *value, double lo, double hi);
bool ui_entry(UI *u, const char *id, Rect r, GString *text, const char *placeholder, bool *enter);
bool ui_entry_secret(UI *u, const char *id, Rect r, GString *text, const char *placeholder, bool *enter);
void ui_icon(UI *u, cairo_surface_t *s, double cx, double cy, double size);
cairo_surface_t *ui_symbolic(const char *name, int size);     /* kept; do not destroy */
void ui_icons_forget(void);                                   /* more icons are ready: load again */

void ui_start_move(UI *u, XEvent *press);     /* drag the window from an empty spot */

bool ui_switch(UI *u, const char *id, double x, double y, bool *value);        /* 46 x 24 */
bool ui_check(UI *u, const char *id, Rect r, const char *label, bool *value);
/* a drop-down: draws the current choice; choosing calls pick(index, data) */
void ui_combo(UI *u, const char *id, Rect r, const char *current, char **items, int n,
              void (*pick)(int, void *), void *data);
void ui_scroll_begin(UI *u, Rect view, double *scroll);
void ui_scroll_end(UI *u, Rect view, double content_h, double *scroll);
