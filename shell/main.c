/* nival-shell: Nival's always-running desktop pieces in one small C program:
 * the dock, notifications, the Alt+Tab switcher and the desktop widgets. */
#include "glass.h"
#include "shell.h"
#include <glib-unix.h>
#include <locale.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static gboolean forward(gpointer u) { switcher_step(1); return G_SOURCE_CONTINUE; }
static gboolean back(gpointer u) { switcher_step(-1); return G_SOURCE_CONTINUE; }

static bool has(const char *name) {
	char p[700];
	snprintf(p, sizeof p, "%s/.config/modern/%s", G.home, name);
	return access(p, F_OK) == 0;
}

/* the old panel and notification program step aside (the desktop may start them after this one) */
static gboolean retire_old(gpointer u) {
	if (getenv("NIVAL_SHELL_TEST")) return G_SOURCE_REMOVE;     /* testing: leave the real desktop alone */
	const char *tint[] = {"pkill", "-x", "tint2", NULL};
	spawn(tint);
	const char *helpers[] = {"pkill", "-f", "(/usr/lib/nival/bin/dock-(fit|hide|drag|preview)|\\.local/bin/nival-drag-(watch|anim))$", NULL};
	spawn(helpers);
	if (!has("old-notify")) {
		const char *dunst[] = {"pkill", "-x", "dunst", NULL};
		spawn(dunst);
	}
	return G_SOURCE_REMOVE;
}

static char *self_name = "nival-dock";

/* a crash must not leave the desktop without a dock: start again (a few times), then fall back to the old one */
static void crashed(int sig) {
	const char *n = getenv("NIVAL_SHELL_RESPAWNS");
	int tries = n ? atoi(n) : 0;
	char buf[16];
	snprintf(buf, sizeof buf, "%d", tries + 1);
	setenv("NIVAL_SHELL_RESPAWNS", buf, 1);
	if (tries < 3) {
		char *argv[] = {self_name, NULL};
		execv("/proc/self/exe", argv);
	}
	char old[600];
	snprintf(old, sizeof old, "%s/.local/bin/nival-dock.py", getenv("HOME") ? getenv("HOME") : "");
	char *argv[] = {"python3", old, NULL};
	execvp("python3", argv);
	_exit(128 + sig);
}

int main(int argc, char **argv) {
	if (argc > 0) self_name = argv[0];
	sigset_t none;                      /* a restart after a crash inherits the blocked crash signal */
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	signal(SIGSEGV, crashed);
	signal(SIGBUS, crashed);
	signal(SIGABRT, crashed);
	signal(SIGFPE, crashed);
	setlocale(LC_ALL, "");
	XSetLocaleModifiers("");
	glass_init();
	g_unix_signal_add(SIGUSR1, forward, NULL);      /* Alt+Tab */
	g_unix_signal_add(SIGUSR2, back, NULL);         /* Alt+Shift+Tab */
	unsetenv("NIVAL_SETTINGS_SOCK");
	retire_old(NULL);
	g_timeout_add_seconds(2, retire_old, NULL);
	g_timeout_add_seconds(6, retire_old, NULL);
	g_timeout_add_seconds(15, retire_old, NULL);
	glass_root_event = dock_root_event;
	dock_start();
	appmenu_start();
	switcher_start();
	if (!has("old-notify")) notify_start();
	if (!has("no-widgets")) widgets_start();
	glass_run();
	return 0;
}
