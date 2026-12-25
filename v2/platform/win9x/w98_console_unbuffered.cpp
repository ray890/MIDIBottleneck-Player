// Windows 98 SE fork only, linked into the console test programs (build-tests-port-b-i586.sh), not into the player.
//
// Why (trial 6, 11-23, RUN-6): "midibn-tests-9x.exe > file" left only the BAT's own echo line in the file. Output sent to a file is
// fully buffered, so when the program ends abnormally (as it did on 98 at the first std::thread::join) everything still in the
// buffer is lost. With stdout and stderr unbuffered from the start, every line is in the file as soon as it is printed, and a
// crash shows how far the tests got.
#include <cstdio>

namespace {
__attribute__((constructor)) void w98_console_unbuffered()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
}
}
