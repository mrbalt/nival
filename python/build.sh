cd "$1"   # folder with the unpacked Python source
cd "$1" || exit 1
export CFLAGS_NODIST="-O3 -march=x86-64-v3 -fno-semantic-interposition -fno-plt -DTHREAD_STACK_SIZE=0x200000" LDFLAGS_NODIST="-Wl,-z,stack-size=0x200000 -Wl,-z,now"
./configure --build=x86_64-alpine-linux-musl --host=x86_64-alpine-linux-musl --prefix=/usr --enable-ipv6 --enable-loadable-sqlite-extensions --enable-optimizations --with-lto --with-computed-gotos --with-system-expat --with-system-libmpdec --without-ensurepip > ../conf.log 2>&1 || { echo configure failed; exit 1; }
nice -n 5 make -j10 > ../make.log 2>&1; echo "make $?"; ls -l python
