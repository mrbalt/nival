#!/bin/sh
# The memory library Nival loads into every app: mimalloc 2.5.2 (MIT), built for preloading. Run inside its unpacked source.
# Protection level 1: guard pages around its own data. Alpine's copy uses level 4 (also scrambles free lists and looks for double frees):
# measured here that makes taking and giving back memory 4 times slower and each app 4 MB bigger.
gcc -O3 -std=gnu11 -DNDEBUG -DMI_SHARED_LIB -DMI_SHARED_LIB_EXPORT -DMI_MALLOC_OVERRIDE -D_GNU_SOURCE -DMI_LIBC_MUSL=1 -DMI_SECURE=1 \
    -fPIC -fvisibility=hidden -fno-builtin-malloc -ftls-model=initial-exec -fno-plt -fno-semantic-interposition -Wno-static-in-inline \
    -Iinclude -shared -Wl,-soname,libnival-malloc.so,-O1,-z,now,-z,relro -s -o libnival-malloc.so src/static.c -lpthread
