#!/bin/sh
# Alpine's SQLite 3.54.1 with the same features, but it sorts up to 8 MB in memory before it writes temporary files to the drive.
#   sh build.sh FOLDER_WITH_sqlite3.c     (official source: sqlite.org, sqlite-amalgamation-3540100.zip)
cd "$(dirname "$0")" && gcc -O2 $(cat options) -DHAVE_USLEEP -DHAVE_FDATASYNC -DHAVE_PREAD -DHAVE_PWRITE -DHAVE_MALLOC_USABLE_SIZE -DSQLITE_SORTER_PMASZ=2048 \
    -fno-plt -fno-semantic-interposition -fPIC -shared -s -Wl,-soname,libsqlite3.so.0 -Wl,-Bsymbolic -Wl,-z,now -Wl,-z,relro -o libsqlite3.so.3.54.1 "$1/sqlite3.c" -lm -lz
