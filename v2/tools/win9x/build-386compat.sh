#!/bin/bash
# builds the 386-compatible Windows 9x programs (the player, its lean twin and the console tests) with the i386
# toolchain (build-i386-toolchain.sh), reusing build-port-b-i586.sh and build-tests-port-b-i586.sh unchanged.
# Usage (WSL, root): bash v2/tools/win9x/build-386compat.sh <outdir> <build-id text>
# Environment: W386_PREFIX = the i386 toolchain prefix (default /root/build/P19-W98-386/tc-prefix).
# How: a stand-in prefix whose i586-w64-mingw32-* programs call the i386 ones with -march=i386 (instead of i486/i586),
# -fno-inline-atomics and the forced header platform/win9x/w386_force.h on every compile, and w386_atomic.o on every link,
# so every atomic operation goes through w386_atomic.cpp (386: one lock; 486 or later: the usual instructions, chosen at
# start). winpthreads is built the same way for every build into <outdir>/winpthreads/inst and linked from there (P21-9XONE4;
# the toolchain's own copy is never changed). <outdir> must be under /root/build/<job>/ (the script deletes <outdir>/winpthreads).
set -u
D="$(cd "$(dirname "$0")" && pwd)"; V2="$(cd "$D/../.." && pwd)"
OUT="${1:-/root/build/P19-W98-386/out}"; BUILD_ID="${2:-386-compatible}"
P="${W386_PREFIX:-/root/build/P19-W98-386/tc-prefix}"; T=i386-w64-mingw32
[ -x "$P/bin/$T-g++" ] || { echo "no i386 toolchain at $P (run build-i386-toolchain.sh)"; exit 1; }
case "$OUT" in /root/build/?*/?*) ;; *) echo "refusing out folder $OUT (expected under /root/build/<job>/)"; exit 2;; esac
mkdir -p "$OUT"
FORCE="$V2/platform/win9x/w386_force.h"
# the winpthreads configure step takes "-include $FORCE" unquoted inside CFLAGS, so a repository path with a space
# made it fail ("cannot compute suffix of object files"). The header has no includes: use a copy under <outdir>.
case "$FORCE" in *" "*) cp "$FORCE" "$OUT/w386_force.h" && FORCE="$OUT/w386_force.h";; esac
# 1. winpthreads built with the forced header, for every build, into this build's own folder ($OUT/winpthreads/inst), and linked
#    from there (-L in the link stand-in below), so its locks get the 486 instructions behind the way test (w386_force.h, C part;
#    its try-lock compare-and-swap against the lock/unlock XCHG, mutex.c 119-238) and the 386 way still takes the one lock.
#    P21-9XONE4: before, it was built once into the toolchain's own prefix with the first header (stamp-winpthreads-w386), so its
#    locks always called w386_atomic.cpp; that copy stays as it is (older commits and other builds link against it).
S=/root/build/P15-W98TC/src/mingw-w64-v11.0.1.tar.bz2; W="$OUT/winpthreads"; PT="$W/inst"
rm -rf "$W"; mkdir -p "$W" && tar xjf "$S" -C "$W" mingw-w64-v11.0.1/mingw-w64-libraries/winpthreads || exit 1
( cd "$W" && mkdir obj && cd obj && PATH="$P/bin:$PATH" ../mingw-w64-v11.0.1/mingw-w64-libraries/winpthreads/configure --host=$T \
    --prefix="$PT" --disable-shared --enable-static CFLAGS="-O2 -march=i386 -mtune=pentium -fno-inline-atomics -include $FORCE" \
  && PATH="$P/bin:$PATH" make -j8 && PATH="$P/bin:$PATH" make install ) > "$OUT/winpthreads.log" 2>&1 || { echo "WINPTHREADS FAILED"; tail -15 "$OUT/winpthreads.log"; exit 1; }
[ -f "$PT/lib/libwinpthread.a" ] && [ -f "$PT/lib/libpthread.a" ] || { echo "WINPTHREADS NOT INSTALLED in $PT/lib"; exit 1; }
echo "winpthreads built with the forced header into $PT"
# 2. the atomics object
"$P/bin/$T-g++" -std=c++17 -O2 -march=i386 -mtune=pentium -fno-exceptions -fno-rtti -c "$V2/platform/win9x/w386_atomic.cpp" -o "$OUT/w386_atomic.o" || exit 1
# 3. the stand-in prefix
F="$OUT/prefix386"; mkdir -p "$F/bin"
for tool in strip windres ar gcc-ar objdump nm; do printf '#!/bin/bash\nexec "%s" "$@"\n' "$P/bin/$T-$tool" > "$F/bin/i586-w64-mingw32-$tool"; done
for tool in g++ gcc; do cat > "$F/bin/i586-w64-mingw32-$tool" <<EOF
#!/bin/bash
args=(); comp=0; plain=0
for a in "\$@"; do
  case "\$a" in -march=i486|-march=i586) a=-march=i386;; -c) comp=1;; */w386_atomic.cpp|*/w98_atomic64.cpp) plain=1;; esac
  args+=("\$a")
done
if [ \$comp = 1 ]; then
  [ \$plain = 1 ] && exec "$P/bin/$T-$tool" "\${args[@]}"
  exec "$P/bin/$T-$tool" -fno-inline-atomics -include "$FORCE" "\${args[@]}"
fi
exec "$P/bin/$T-$tool" -L"$PT/lib" "\${args[@]}" "$OUT/w386_atomic.o"
EOF
done
chmod +x "$F/bin/"*
# 4. the player (and lean twin), then the console tests
W98_PREFIX="$F" bash "$D/build-port-b-i586.sh" "$OUT/player" "$BUILD_ID" > "$OUT/player.log" 2>&1; e1=$?
echo "player build exit $e1"; tail -4 "$OUT/player.log"
W98_PREFIX="$F" bash "$D/build-tests-port-b-i586.sh" "$OUT/tests" > "$OUT/tests.log" 2>&1; e2=$?
echo "tests build exit $e2"; tail -4 "$OUT/tests.log"; ls "$OUT/tests/bin" 2>/dev/null
[ $e1 = 0 ] && [ $e2 = 0 ]
