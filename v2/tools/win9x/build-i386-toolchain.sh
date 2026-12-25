#!/bin/bash
# The i386 toolchain for the 386-compatible Windows 9x programs: i386-w64-mingw32 with the same sources as the
# Windows 98 toolchain (GCC 10.5.0, binutils 2.41, mingw-w64 v11.0.1, fetched by fetch-i586-toolchain-sources.sh into
# /root/build/P15-W98TC/src), the runtime compiled -march=i386. About 15 minutes; root in WSL.
# Usage: bash v2/tools/win9x/build-i386-toolchain.sh [work folder]   (prefix = <work folder>/prefix)
# The 386 has no compare-and-swap, so the C runtime's start-up lock (crtexe.c) needs the atomic library functions before
# GCC's own libraries exist: platform/win9x/w386_atomic.cpp is added to libmingwex.a between the runtime and the final
# GCC stage (stage "shim"). build-386compat.sh builds its own copy of winpthreads for every build (with w386_force.h, into its
# out folder; P21-9XONE4) and links that one; the winpthreads installed here is left as it is.
set -u
V2="$(cd "$(dirname "$0")/../.." && pwd)"
B="${1:-/root/build/P19-W98-386/tc}"; P=$B/prefix; T=i386-w64-mingw32; S=/root/build/P15-W98TC/src; J=12
export PATH=$P/bin:$PATH LC_ALL=C
mkdir -p "$B/logs" "$B/stamps" "$B/obj"; cd "$B"
stage() { n=$1; shift; [ -f "$B/stamps/$n" ] && { echo "skip $n"; return 0; }; echo "=== $n $(date +%T)"
  ( "$@" ) > "$B/logs/$n.log" 2>&1 || { echo "FAILED $n (see $B/logs/$n.log)"; tail -25 "$B/logs/$n.log"; exit 1; }; touch "$B/stamps/$n"; }
unpack() { cd "$B" && [ -d "$1" ] || tar xf "$S/$2"; }
unpack binutils-2.41 binutils-2.41.tar.xz; unpack gcc-10.5.0 gcc-10.5.0.tar.xz; unpack mingw-w64-v11.0.1 mingw-w64-v11.0.1.tar.bz2
do_binutils() { mkdir -p "$B/obj/binutils" && cd "$B/obj/binutils" && "$B/binutils-2.41/configure" --target=$T --prefix="$P" --disable-multilib --disable-nls --disable-werror --disable-gdb && make -j$J && make install; }
do_headers() { mkdir -p "$B/obj/headers" && cd "$B/obj/headers" && "$B/mingw-w64-v11.0.1/mingw-w64-headers/configure" --host=$T --prefix="$P/$T" --with-default-msvcrt=msvcrt --with-default-win32-winnt=0x0400 && make install; }
do_gcc1() { mkdir -p "$B/obj/gcc" && cd "$B/obj/gcc" && "$B/gcc-10.5.0/configure" --target=$T --prefix="$P" --disable-multilib --enable-languages=c,c++ --enable-threads=posix --disable-sjlj-exceptions --with-dwarf2 --disable-shared --enable-static --disable-nls --disable-win32-registry --disable-libsanitizer --disable-libgomp --disable-libquadmath --disable-bootstrap --with-arch=i386 --with-tune=i386 --enable-fully-dynamic-string && make -j$J all-gcc && make install-gcc; }
do_crt() { mkdir -p "$B/obj/crt" && cd "$B/obj/crt" && "$B/mingw-w64-v11.0.1/mingw-w64-crt/configure" --host=$T --prefix="$P/$T" --with-default-msvcrt=msvcrt --enable-lib32 --disable-lib64 --disable-libarm32 --disable-libarm64 CFLAGS="-O2 -march=i386 -mtune=i386" && make -j$J && make install; }
do_shim() { cd "$B" && $T-g++ -O2 -march=i386 -mtune=i386 -fno-exceptions -fno-rtti -c "$V2/platform/win9x/w386_atomic.cpp" -o w386_atomic.o && $T-ar r "$P/$T/lib/libmingwex.a" w386_atomic.o; }
do_pthr() { mkdir -p "$B/obj/pthr" && cd "$B/obj/pthr" && "$B/mingw-w64-v11.0.1/mingw-w64-libraries/winpthreads/configure" --host=$T --prefix="$P/$T" --disable-shared --enable-static CFLAGS="-O2 -march=i386 -mtune=i386" && make -j$J && make install; }
do_gcc2() { cd "$B/obj/gcc" && make -j$J && make install; }
stage binutils do_binutils; stage headers do_headers; stage gcc1 do_gcc1; stage crt do_crt; stage shim do_shim; stage pthr do_pthr; stage gcc2 do_gcc2
echo "ALL DONE $(date +%T)"; "$P/bin/$T-g++" --version | head -1
