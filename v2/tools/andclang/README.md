# The Android compiler's late "none" (clang 18) and how we catch it

**What goes wrong.** Take a function with two ways in: one makes an object, the other makes none. Each way then makes its own call that can throw, and both calls share the code that follows and the clean-up after a throw. The clean-up must know whether there is an object to release. The NDK's clang (18.0.4, NDK r27d) can write "none" for the second way only *after* the call. If that call throws, the clean-up releases whatever the register held before. The C++ source is correct.

**How it was met.** A damaged .rmi file (`v2/harness/fixtures/err-riff-size-too-large.rmi`) crashed the native test program on an arm64 phone. The old song reader had the fault in three functions (`load_impl`, `preflight_impl`, and `count_by_time` inside `load_partial`).

## The cause

The compiler step "PHI elimination" (`phi-node-elimination`) turns "this value depends on the way we came" into plain copies. If two places need the same choice of values, it makes one copy for both. The place after the call and the clean-up need theirs at different moments, though: after the call, and before it. The shared copy goes after the call.

- The input to that step is right (`%5` is listed for the clean-up block); its output is wrong.
- `small-case.ll` shows it on arm64 at `-O2`; at `-O0` it does not occur.
- `small-case-two-values.ll` shows it on arm64, armeabi-v7a, x86 and x86_64. arm64 is hit more easily because there "none" is a copy of the zero register, which a later step leaves behind the call; on the others a later step usually moves it back.
- With the old song reader, only arm64 was hit (`-O2`, `-O3`, `-Os`; not `-O1`; the other three processors tried at `-O3` only).

## What protects us

`v2/android/native/CMakeLists.txt` and `v2/android/selftest/src/main/cpp/CMakeLists.txt` pass `-mllvm -verify-machineinstrs`. The compiler then checks its own machine code after every step, on every processor, and stops the build if a value is used that was not set on every way. It does not change the code: on arm64 and x86_64 every object file of the app library is the same, byte for byte, with and without it.

On armeabi-v7a the check trips over the debugger's notes about local variables ("Non-terminator instruction after the first terminator", `DBG_VALUE`), a false alarm. There the build files ask for line numbers only (`-gline-tables-only`). That does change the machine code a little: about 0.2 % smaller for `midi_loader.cpp`, other registers in places, the same meaning. It equals the code without any debug information.

## If the build stops with "Bad machine code"

1. The lines below the message name the function. Only the first bad function of a file is reported, so build again after each repair.
2. Rewrite it so that the two ways do not share the code after the call: give each way its own call of a common function, as `load_impl` in `v2/core/src/midi_loader.cpp` does.
3. If that is not practical, give that one file `-mllvm -no-phi-elim-live-out-early-exit -mllvm -phi-elim-split-all-critical-edges`. Both are needed. Together they keep the step from sharing a copy; both small cases then come out right on all four processors. They are not used everywhere because they can change the code of every function.

Do not take the check out.

## Checking finished libraries

`node v2/tools/andclang/ehcheck.js <file.so | program>...` reads finished arm64 libraries and programs, for example from an app package. It lists each call after which a register or stack place is set that the call's clean-up reads. Correct code can look like this too, so a person reads every hit; the ones read and found correct are in `ehcheck-read.txt` with the reason. It does not see values kept in memory that is reached through another register than `sp`, and it does not read armeabi-v7a or x86_64 files; the compiler's check covers those.

Known cases: `small-case.ll` built as a library must give a hit; built with the two switches above it must be clean; a missing file must give ERROR (exit 2).

## With a new NDK

Compile `small-case.ll` and `small-case-two-values.ll` with the new clang: `clang -O2 -c small-case.ll -mllvm -verify-machineinstrs`. No message means the fault is gone in that version; the check may stay on.
