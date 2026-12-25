mingw-w64 licence texts (P21-9XREL, 12-14)

The MIDIBottleneck Player 9x programs are built with the project's own i586 and i386 mingw-w64 toolchains
(v2/tools/win9x/build-i586-toolchain.sh, build-i386-toolchain.sh; mingw-w64 v11.0.1) and link the mingw-w64 runtime and its
winpthreads library statically. Both libraries ask that their notices travel with programs built from them, so the 9x release
package puts these two files in its licences folder (v2/tools/win9x/build-release-9x.ps1).

  COPYING.MinGW-w64-runtime.txt   from mingw-w64-v11.0.1/COPYING.MinGW-w64-runtime/
  COPYING.winpthreads.txt         from mingw-w64-v11.0.1/mingw-w64-libraries/winpthreads/COPYING

Both are copied unchanged from the mingw-w64-v11.0.1 source archive the toolchain was built from. GCC's own runtime libraries
(libgcc, libstdc++) are under the GCC Runtime Library Exception, which asks for no notice.
