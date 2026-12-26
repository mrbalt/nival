PKGS = cairo pangocairo glib-2.0 gio-2.0 x11 x11-xcb xcb-res xext xrandr
CFLAGS ?= -O2 -g0 -Wall -Wextra -Wno-unused-parameter
CFLAGS += $(shell pkg-config --cflags $(PKGS))
LDLIBS = $(shell pkg-config --libs $(PKGS)) -lm
OBJ = main.o glass.o menu.o dock.o notify.o switcher.o widgets.o appmenu.o
SOBJ = glass.o menu.o ui.o dialog.o monitors.o mac.o net.o extras.o settings.o quick.o

all: nival-shell nival-settings nival-tools nival-boost-app

nival-boost-app: boost.o glass.o menu.o ui.o
	$(CC) $(LDFLAGS) -o $@ boost.o glass.o menu.o ui.o $(LDLIBS)

nival-tools: apps.o glass.o menu.o ui.o
	$(CC) $(LDFLAGS) -o $@ apps.o glass.o menu.o ui.o $(LDLIBS)

nival-shell: $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)
nival-settings: $(SOBJ)
	$(CC) $(LDFLAGS) -o $@ $(SOBJ) $(LDLIBS)
%.o: %.c glass.h shell.h ui.h settings.h monitors.h
	$(CC) $(CFLAGS) -c $<
clean:
	rm -f $(OBJ) $(SOBJ) nival-shell nival-settings nival-tools nival-boost-app
