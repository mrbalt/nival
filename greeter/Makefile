P = cairo pangocairo gio-2.0 gio-unix-2.0 x11 xrandr
nival-greeter-bin: nival-greeter.c
	$(CC) -O2 -Wall -Wextra $(shell pkg-config --cflags $(P)) -s -o $@ $< $(shell pkg-config --libs $(P)) -lm -l:liblightdm-gobject-1.so.0
