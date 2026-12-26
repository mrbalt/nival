CFLAGS ?= -O2 -Wall -Wextra
all: nival-desk nival-hw
nival-desk: nival-desk.c
	$(CC) $(CFLAGS) -s -o $@ $< -lX11 -lXrandr -l:libXi.so.6 -Wl,--as-needed
nival-hw: nival-hw.c
	$(CC) $(CFLAGS) -s -o $@ $<
