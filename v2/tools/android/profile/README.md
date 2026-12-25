Phone profile of the Android player (rebuilt from the 11-19 method, internal design notes).

    node profile.js <serial> <song path on the phone> <output folder> [--outputs=A|B] [--seek=0..1]
    node make-test-midi.js <out.mid> [events per second]     (rehearsal song, our own made-up data)

Run from Git Bash with MSYS_NO_PATHCONV=1 so the phone path is not rewritten. Needs debug builds of the player (and of the
Synth app for that output), Node, and the Android SDK/NDK in D:\Android. --seek is the position of the seek bar (0 start,
1 end) from which each 18 s play starts; a song that ends first is left to end (the summary says so). --profile (default 22 s) starts 1.5 s before Play.

Per output it restarts the player with that output chosen, opens the song, resets the statistics, plays, pauses, then reads
the Live tab, every thread's processor time (/proc stat, or schedstat where the kernel has it) and a simpleperf profile
(pushed from the NDK; removed afterwards). Settings files are saved to <output folder>/saved and put back at the end.
Results: summary.txt, and per output _live.xml, _thr.txt, _report.txt, _logcat.txt, _player.perf.data.
Function names come from the libraries of the build in v2/android/core/build (build the installed apk from this checkout).
An output the phone does not offer is reported NOT RUN. Never presses power, sleep or volume keys.

Comparing an old and a new build:

    ab.sh <serial> <song on the phone> <folder with base/ and new/ packages> <output folder> <round> "<outputs, | between>" [seconds of play]
    node ab-sum.js <output folder>

ab.sh makes one round: it installs the old packages, profiles, installs the new ones, profiles (even rounds: new first). After each
install it opens the player once, answers Play Protect's upload question with "Don't send", and measures once more when an output
did not run (the first try is kept as try1-<run>). Make at
least three rounds (1, 2, 3) into the same output folder. ab-sum.js then lists each thread's processor seconds, old and new, as median
(lowest to highest); "clear" means no new run lies inside the range of the old runs. The packages must be debug builds of the same
kind. The sent count is read when the tool pauses, so with the default 18 s it depends on how far the song came; to compare
counts, give a play time at least as long as the song (21 for the 20 s rehearsal song): it then ends by itself and every message counts.
