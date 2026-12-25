# midiproc: a MIDI driver in a helper process, measured offline

An experiment for a study (the report is `internal design notes`). It is not part of the player or its build, and **it opens no MIDI device or driver**: the "driver" is a made-up output that counts messages, checks their order and, on order, crashes or hangs.

- `midiproc-send`: stands for the player. Sends directly, or through shared memory to the helper; starts, watches, ends and restarts the helper.
- `midiproc-helper`: stands for the process that would hold the driver. It ends when the sender ends, and by itself after a time limit.
- `midiproc_shared.h`: the shared memory layout and the made-up output.
- `run.js`: the three known cases (`known`) and the measurements (`speed`: the paths at each rate; `slow`: a driver that cannot keep up; `faults`: crashes and hangs).

Build (Windows, Visual Studio 2022), from the repository root:

```
cmake -S v2/tools/midiproc -B <folder>/build-x64 -G "Visual Studio 17 2022" -A x64
cmake --build <folder>/build-x64 --config Release
cmake -S v2/tools/midiproc -B <folder>/build-Win32 -G "Visual Studio 17 2022" -A Win32
cmake --build <folder>/build-Win32 --config Release
node v2/tools/midiproc/run.js <folder>/build-x64/Release <folder>/build-Win32/Release <results.jsonl> known
node v2/tools/midiproc/run.js <folder>/build-x64/Release <folder>/build-Win32/Release <results.jsonl> speed
node v2/tools/midiproc/run.js <folder>/build-x64/Release <folder>/build-Win32/Release <results.jsonl> slow
node v2/tools/midiproc/run.js <folder>/build-x64/Release <folder>/build-Win32/Release <results.jsonl> faults
```

Both programs run below normal priority, and each run lasts at most 20 seconds of sending. The folders given to `run.js` must have no spaces.

`results/` holds the raw data of 12-22: `speed`, `slow-driver` and `faults` are the report's figures; the two `-full-load` files are the same runs while the PC was 98 to 100 % busy (`speed-full-load` has one false "stopped answering", which the runner now marks NOT EXPECTED).
