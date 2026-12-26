all: libnival-fast.so nival-applearn
libnival-fast.so: fast.c
	$(CC) -O2 -fPIC -shared -ffreestanding -fno-builtin -fvisibility=hidden -fno-plt -Wall -Wno-misleading-indentation -nostdlib -Wl,-O1,--hash-style=gnu,-z,now,--build-id=none -s -o $@ fast.c -lgcc
nival-applearn: applearn.c
	$(CC) -O2 -Wall -Wextra -Wno-format-truncation -s -o $@ applearn.c
check: libnival-fast.so
	$(CC) -O2 -fno-builtin -w -o test test.c && ./test ./libnival-fast.so
	$(CC) -O2 -w -o sorttest sorttest.c && ./sorttest ./libnival-fast.so
clean:
	rm -f libnival-fast.so nival-applearn test sorttest
