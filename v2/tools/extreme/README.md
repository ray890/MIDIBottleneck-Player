# Tools for extreme songs (Windows x64)

Songs are read in place (mapped read-only), never copied or changed. No sound device and no recording input is opened.

- **midibn-song-look** `SONG.mid`: totals, the densest 1 ms to 15 s by messages and by note starts, most notes held at once. `SONG.mid FROM_S SECONDS`: what that section is made of (kinds of messages, notes stacked on one key, loudness, note lengths).
- **midibn-real-play** `SONG.mid FROM_S SECONDS sonivox|fm OUT.csv [voices=N] [auto=0|1] [keys=N] [late=MS] [relief=0|1] [when=0..4] [evbuf=N] [skip=S] [profile=0|1] [merge=0|1|2]`: the player's own engine plays the section in real time into the real built-in synth with a pretend sound device. It prints what became of the note starts, how late it was, the missing sound, and where each thread's time goes; OUT.csv has a line for every 0.1 s. Settings not named keep the synth's starting values. `merge` is an experiment that is not in the player.
- **table.js** `RESULT.txt ...`: one line per run, the sound thread's time sorted into kinds of work.
- **make_known.js** `OUT.mid`: a small made song with known numbers, to try midibn-song-look.

Build (at most 2 compilers; about a minute and 200 MB):

    cmake -S v2/tools/extreme -B <folder> -A x64
    cmake --build <folder> --config Release --target midibn-real-play -- -m:2

Try first: `midibn-real-play known 0 6 sonivox OUT.csv skip=1` (200 note starts a second, none lost), the same with `voices=10` (starts = refused + took a voice), and a file that does not exist (RESULT: ERROR). Timings need a quiet PC (`v2/tools/prio/quiet-check.ps1`).

A thing to know: FM's "note starts that reached the synth" is half of the messages it took, not a count of starts.
