/* the parts of nival-settings */
#pragma once
#include "ui.h"

/* dialog.c: the glass stand-in for the yad dialogs that the Settings pages open */
typedef struct Dialog Dialog;
typedef void (*DialogDone)(int code, const char *out, void *data);
bool dialog_supported(int argc, char **argv);
Dialog *dialog_new(int argc, char **argv, const char *input, DialogDone done, void *data);
void dialog_free(Dialog *d);
const char *dialog_title(Dialog *d);
void dialog_size(Dialog *d, int *w, int *h);
void dialog_draw(Dialog *d, UI *u, Rect r, bool heading);
void dialog_cancel(Dialog *d);
bool dialog_wants_frames(Dialog *d);

/* monitors.c */
void monitors_open(void);
void monitors_draw(UI *u, Rect r);
void monitors_leave(void);          /* closing while a change is unconfirmed puts it back */

/* extras.c */
void display_open(void);
void display_draw(UI *u, Rect r);
void quiet_open(void);
void quiet_draw(UI *u, Rect r);
void defaults_open(void);
void defaults_draw(UI *u, Rect r);
void storage_draw(UI *u, Rect r);

/* net.c */
void net_open(int tab);
void net_draw(UI *u, Rect r);

/* mac.c */
void mac_open(void);
void mac_draw(UI *u, Rect r);

/* settings.c */
void settings_redraw(void);
void settings_close(void);

/* quick.c */
int quick_main(void);
