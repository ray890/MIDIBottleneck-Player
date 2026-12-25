Sonivox EAS (Android's own software synthesizer) - vendored subset
====================================================================

What it is   The wavetable MIDI synthesizer of the Android Open Source Project (the code behind Android's MIDI file
             playback), with its built-in sound set (lib_src/wt_22khz.c). Used by the Android player as the
             "Built-in synth (Sonivox)" output (v2/platform/android/synth, v2/android/README-dev.md).
Licence      Apache License 2.0. NOTICE is the notice file as distributed ("Copyright (c) 2004-2006 Sonic Network Inc.").
             LICENSE-Apache-2.0.txt is the licence text (taken from the Apache-2.0 text in the Gradle distribution of the
             build kit; the Sonivox archive itself carries only the short NOTICE). The APK also carries both as an asset:
             v2/android/core/src/main/assets/sonivox-NOTICE.txt.
Origin       https://android.googlesource.com/platform/external/sonivox (branch main), directory arm-wt-22k.
Archive      SHA-256 E164D65B8E4D730C70A4D896FED8D199F5B25D07E2091C91A3546DAC71BA1F25 (the source archive downloaded
             by the main session, approved by the user on 2026-10-24).
Date         2026-10-24.

Files kept (byte for byte as downloaded, except the 23 files listed at the start of Local changes)
  lib_src/   49 files: the synthesizer core (eas_public.c, eas_midi.c, eas_voicemgt.c, eas_wtsynth.c, eas_wtengine.c,
             eas_mixer.c, eas_pan.c, eas_reverb.c, eas_math.c, eas_dlssynth.c, eas_mdls.c, eas_smf.c, ...), the
             data tables, their headers, and wt_22khz.c (the 22.05 kHz wavetable sound set, about 2.8 MB of source).
  host_src/  13 files: eas.h (public API) and the host layer (eas_config.c, eas_hostmm.c, eas_report.c, headers).
  NOTICE     as distributed.
Files left out of the download (not needed to play a raw MIDI stream): jet.c / jet_data.h (JET interactive music),
  eas_xmf*, eas_ota*, eas_imelody*, eas_rtttl*, eas_tcdata* (other ringtone/file parsers), the ARM assembly
  (ARM-E_*.s, ARM_synth_constants_gnu.inc), the makefiles (*.mak), the prebuilt bin/ and lib/ folders, the jetcreator
  and misc folders. Nothing from bin/ or lib/ (prebuilt binaries) is used.

Local changes to the vendored files: 23 files, changes 1 to 23 and the ones described after them (Apache 2.0 section 4(b)).
The changed files: host_src/eas_hostmm.c; in lib_src: eas_audioconst.h, eas_data.h, eas_dlssynth.c, eas_dlssynth.h, eas_mdls.c,
eas_mdls.h, eas_mixbuf.c, eas_mixer.c, eas_mixer.h, eas_public.c, eas_reverb.c, eas_reverbdata.h, eas_sndlib.h, eas_synth.h,
eas_synth_protos.h, eas_vm_protos.h, eas_voicemgt.c, eas_wt_IPC_frame.h, eas_wtengine.c, eas_wtengine.h, eas_wtsynth.c, eas_wtsynth.h.
Added by this project: lib_src/eas_rate.h, eas_monopath.h. Each change is marked in the code ("MIDIBN", or the task's name "P21-...")
and listed below; the changes inside eas_voicemgt.c are also listed in its file header, items 1 to 8.
  lib_src/eas_voicemgt.c  (1) Voice scans stop at S_VOICE_MGR.voiceEnd (every voice from that index on is free) instead of at
  lib_src/eas_synth.h     MAX_SYNTH_VOICES (65535 in this build): note on, note off, stealing, polyphony limiting, key groups,
                          the age update and the render loop. Same audio (the voices skipped are free), but the time per MIDI
                          event follows the voices in use, not the build maximum. voiceEnd is a new field of S_VOICE_MGR
                          (eas_synth.h), raised when a voice starts and lowered at the end of each render. Added 2026-10-25
                          (prompt 013, step 3.3).
  (2) in lib_src/eas_voicemgt.c:
  lib_src/eas_voicemgt.c  VMProgramChange: after the exact-bank DLS lookup fails, a second DLS lookup in the default bank
                          (0x79xx melodic / 0x78xx rhythm; VMFindDLSDefaultBank, about 15 lines) before the built-in sounds, so a MIDI
                          file that sends Bank Select MSB 0 still gets the loaded DLS instrument. Added 2026-10-25 (prompt 013).
  Added 2026-10-30 (prompt 014), each marked "MIDIBN local modification":
  (3) lib_src/eas_voicemgt.c, eas_synth.h: live counters (notes stolen, notes that could not start, program changes whose
                          instrument was missing in the DLS bank / bank / everywhere): fields midibn* of S_VOICE_MGR, incremented in
                          VMStartVoice and VMProgramChange. They only count; the audio is unchanged.
  (4) lib_src/eas_mixer.c, eas_mixer.h, eas_data.h: an optional output limiter at the final 32-bit to 16-bit step
                          (called from EAS_MixEnginePost only when midibnLimiterOn is set, which the player's MIDIBN_SetLimiter does;
                          off = the original SynthMasterGain path, bit-identical, tested). REWORKED 2026-11-01 (prompt 015):
                          with the limiter on it is the LAST stage (MIDIBN_FinishMixLimited: master volume, reverb, the
                          finer part of the volume (midibnFineGain), then the limiter; nothing after it), it looks ahead inside the
                          128-frame block so it never lets a sample over its ceiling (32766), and the reverb's wet signal is added to
                          the 32-bit mix (change 6) instead of being summed with the 16-bit output and saturated.
  (6) lib_src/eas_reverb.c, eas_reverbdata.h: MIDIBN_ReverbIsActive / MIDIBN_ReverbAddWet and the field midibnAddTo of
                          S_REVERB_OBJECT: the same reverb, but its wet signal is ADDED to a 32-bit buffer (no saturation) for the
                          limiter above. Used only with the limiter on; ReverbProcess (limiter off) is unchanged. Added 2026-11-01
                          (prompt 015). NOTE for the Windows build: the new code says EAS_I32, never "long", because
                          the Windows build patches EAS_I32 to 64 bits (synths/win-integrated/private-synths.cmake).
  Added 2026-10-30 (prompt 014), marked "MIDIBN local modification", audio bit-identical (tested against the output of
  the library as it was before, test_voice_bookkeeping_matches_original):
  (5) lib_src/eas_voicemgt.c, eas_synth.h: faster voice bookkeeping. S_VOICE_MGR gets midibnAge[] (the note ages, formerly
                          S_SYNTH_VOICE.age, now contiguous so the "older notes get younger" update runs over memory in a row and
                          the compiler can vectorize it), and per-(channel, key) doubly linked lists of the voices playing or about
                          to play that key (midibnKeyHead/Next/Prev/Of), so note off (VMStopNote) and the same-note polyphony limit
                          (VMCheckPolyphonyLimiting) visit the few voices of one key instead of every voice. VMFreeVoice no longer
                          calls VMUpdateAllNotesAge (the original called it after InitVoice had reset the age to 0, where it can
                          change nothing). VMStealVoice has a shorter loop for the case of one virtual synth with SP-MIDI off.
                          The player's sonivox_midi_stream.c reads the age from the new array.
  Added 2026-11-17 (prompt 019), marked "MIDIBN local modification":
  (7) lib_src/eas_voicemgt.c, eas_synth.h: note-offs that wait for their note to start, with the sustain pedal. A note-off that
                          comes in the same audio block as its note-on, or while its note waits in a stolen voice, is held back
                          until the note has started (VMDeferredStopNote). The original then lost it if the sustain pedal was down
                          by that time, so the note kept sounding for good. Now the message order decides: if the note-off came
                          while the pedal was down, the note ends when the pedal goes up; if it came before the pedal went down,
                          the note is released at once and the pedal's normal "catch" rule applies. New in eas_synth.h: the voice
                          flag VOICE_FLAG_MIDIBN_OFF_DURING_PEDAL (set in VMStopNote on a stolen voice whose note-off came while the
                          pedal was down; kept by VMRetargetStolenVoice; cleared when that pedal goes up, in VMStolenVoice and by a
                          deferred mute) and the counter S_VOICE_MGR.midibnPedalDeferredOffs (held-back note-offs that met the
                          pedal; read by MIDIBN_PedalDeferredNoteOffs in ../../../platform/android/synth/sonivox_midi_stream.c; it
                          only counts). Compiling with -DMIDIBN_ORIGINAL_DEFERRED_PEDAL_OFF restores the original behaviour; that
                          switch is for measuring only and is never set in a product build.
  (8) lib_src/eas_voicemgt.c: Reset All Controllers (controller 121, VMControlChange) now releases the notes waiting for the
                          sustain pedal before it turns the pedal off, as the sustain pedal controller (64) does; the original
                          left them sounding until a later note-off of the same key, a pedal down and up, all notes off or stop.
  Added 2026-11-18 (prompt 019), marked "MIDIBN local modification":
  (9) lib_src/eas_voicemgt.c, eas_synth.h: "Let notes fade out" for all notes off and all sound off (controllers 123 and 120,
                          VMAllNotesOff). The original mutes the channel's voices (each fades out over one 128-frame block, 5.8 ms);
                          that stays the default. New field S_VOICE_MGR.midibnNotesOffFade (eas_synth.h, 0 after VMInitialize);
                          when the player's MIDIBN_SetNotesOffFade (../../../platform/android/synth/sonivox_midi_stream.c) sets it,
                          each sounding voice of the channel enters its own release instead, as at a note-off (a note that has not
                          made a sample yet is let go after its first block; a note still waiting in a stolen voice is cancelled
                          as before). Field 0 = the original behaviour, unchanged.
  Added 2026-11-19 (prompt 019), marked "MIDIBN local modification":
  (10) lib_src/eas_voicemgt.c, eas_synth.h: the count of voices in use per voice pool (S_SYNTH.poolCount) and the voices allowed per
                          pool (poolAlloc) are 16 bits wide instead of 8. With the 8-bit count, exactly 256 (or 512, 768 ...) voices
                          sounding read as 0, so the next note skipped the key-group check and the "at most two voices of one key"
                          rule, and the voice limit could be exceeded. The size does not change anything else; below 256 voices the
                          behaviour is unchanged.
  Added 2026-11-20 (prompt 019), marked "MIDIBN local modification":
  (11) lib_src/eas_voicemgt.c, eas_synth.h: "Voices per key". The same-key limit in VMCheckPolyphonyLimiting (a new note on a key that
                          already has two voices takes over the oldest; the fixed DEFAULT_CHANNEL_POLYPHONY_LIMIT, 2) is now the new
                          field S_VOICE_MGR.midibnSameKeyLimit (eas_synth.h; set to 2 in VMInitialize; 0 = no limit). The player sets it
                          with MIDIBN_SetSameKeyLimit (../../../platform/android/synth/sonivox_midi_stream.c). At 2 the behaviour is
                          the original, unchanged. A note-off still releases every voice of the key at any limit.
  Added 2026-12-17 (prompt 019), marked "MIDIBN local modification (12 ...)":
  (12) lib_src/eas_mdls.c: the DLS reader's safety limits are raised so a General MIDI SF2 soundfont, converted to a DLS bank in
                          memory by ../../../platform/android/synth/sf2_to_dls.cpp, fits: DLS_MAX_WAVE_COUNT 1024 -> 16383,
                          DLS_MAX_ART_COUNT 2048 -> 16383, DLS_MAX_REGION_COUNT 2048 -> 16383 (REGION_INDEX_MASK in eas_sndlib.h
                          has 14 bits), DLS_MAX_INST_COUNT 256 -> 4096, MAX_DLS_WAVE_SIZE 1 MB -> 16 MB. Only the limits change;
                          every other check of the reader is as before, and a bank inside the old limits loads the same.
  Added 2026-12-17 (prompt 019), marked "MIDIBN local modification (13 ...)" and "(13)":
  (13) lib_src/eas_mdls.c: the DLS reader's nested list loops (Parse_wave; Parse_ins, Parse_lrgn, Parse_rgn and Parse_lart through
                          the sizes they are given) ended 4 bytes past each list, because a LIST size counts its 4-byte form type.
                          The loop then read one chunk header beyond the list: harmless when another chunk follows (it is not
                          one the loop looks for), but a DLS file whose wave pool is its last chunk was refused (EAS_EOF), as
                          every bank from sf2_to_dls.cpp was before it added an INFO list at the end. The ends are now exact
                          (size - 4, as the top-level lins and wvpl already were). Files that loaded before load the same.
  Added 2026-11-27 (a speed change chosen by the project's owner), marked "MIDIBN local modification" in the source;
  this entry was missing until 2026-12-17:
  (14) lib_src/eas_synth.h, eas_voicemgt.c, eas_wtsynth.c, eas_dlssynth.c: "Faster release fade". New field
                          S_VOICE_MGR.midibnFastRelease (0 after VMInitialize = the original). At 1, WT_UpdateVoice (eas_wtsynth.c)
                          and DLS_UpdateVoice (eas_dlssynth.c) apply a released voice's release step 3 more times per block (4
                          times faster in all; the voice is muted when it reaches 0), so released notes free their voice sooner.
                          Set by MIDIBN_SetFastRelease (../../../platform/android/synth/sonivox_midi_stream.c).
  Added 2026-12-03 (Trial 20), marked "MIDIBN local modification, Trial 20 measurement variant only"; this entry was
  missing until 2026-12-17:
  (15) lib_src/eas_wtsynth.c, eas_wtengine.c: three code blocks compiled only when a measurement build defines them, never in a
                          product build: MIDIBN_SONIVOX_FOREIGN_RATE_BANK (eas_wtsynth.c: the built-in 22,050 Hz bank played at
                          another output rate, a tuning correction in cents), MIDIBN_SONIVOX_QUIET_CUT (eas_wtsynth.c: a released
                          voice ends below a gain threshold) and MIDIBN_SONIVOX_NEAREST (eas_wtengine.c: nearest sample instead
                          of interpolation). Without those defines the files compile as the original.
  Added 2026-12-17 (prompt 019), marked "MIDIBN local modification (16 ...)", taken from pedrolcl/sonivox
  (https://github.com/pedrolcl/sonivox, Apache License 2.0, commits e23c05d and 643968c by rsp4jack and SmithGoll; 22ead45's net
  change was already in this copy):
  (16) lib_src/eas_mdls.c: Parse_data (16-bit) writes a looped wave's guard sample (a copy of the loop start, read by the
                          interpolator after the loop end) at index loopStart + loopLength, as the 8-bit path does; the original
                          wrote it at half that index and skipped it, through a wrong test of the pool offset, for waves near
                          the end of the pool. DLSParser sizes the bank's header as S_DLS (was S_EAS, a few bytes too many).
  Added 2026-12-17 (prompt 019), marked "MIDIBN local modification (17 ...)", from pedrolcl/sonivox aef3c2d
  (rsp4jack, Apache License 2.0), the parts that apply to this copy's envelope code:
  (17) lib_src/eas_dlssynth.c: DLS_UpdateEnvelope: an attack or decay so long that its step rounds to 0 takes a step of 1 (the
                          note would otherwise never rise, or never fall to its sustain level), and a hold that rounds to 0
                          updates goes straight on to the decay. Not taken: b231972 (it corrects a decay formula pedrolcl's own
                          643154e introduced; this copy still has the original rate form) and 55a36bc (it clears a per-voice
                          buffer pedrolcl's version has; here every voice adds into the one shared mix buffer, so clearing it
                          would erase the other voices).
  Added 2026-12-17 (prompt 019), marked "MIDIBN local modification (18 ...)":
  (18) lib_src/eas_mdls.c: Parse_wsmp reads a sample's gain (its attenuation, a signed 32-bit DLS value) into an unsigned
                          temporary and sign-extends it from 32 bits. EAS_HWGetDWord stores through an EAS_U32 pointer; where
                          EAS_U32 is 64 bits (the Windows x64 build's patched eas_types.h, Linux x64 and 64-bit Android, where
                          long is 64 bits) a negative gain arrived as a large positive number and the "positive gain" test set
                          it to 0 dB, so every sample's attenuation was ignored on 64-bit builds (Windows' gm.dls has one on
                          1,831 of its 1,993 samples; every converted SF2 sound with an initialAttenuation). 32-bit builds were
                          right; their output is unchanged, and 64-bit output now matches theirs.
  Added 2026-12-17 (prompt 019), marked "MIDIBN local modification (19 ...)" and "(19)":
  (19) lib_src/eas_sndlib.h, eas_synth.h, eas_synth_protos.h, eas_vm_protos.h, eas_voicemgt.c, eas_wtsynth.c, eas_dlssynth.c/.h,
                          eas_mdls.c: a region index is 32 bits (was 16) with its two flags at the top (FLAG_RGN_IDX_FM_SYNTH
                          0x80000000, FLAG_RGN_IDX_DLS_SYNTH 0x40000000, REGION_INDEX_MASK 0x3fffffff; were 0x8000, 0x4000,
                          0x3fff), so a loaded bank may hold more than 16,383 regions; S_DLS.numDLSRegions is 32 bits. The
                          built-in bank's index tables (S_BANK) stay 16-bit (plain indexes, no flags). S_SYNTH_VOICE stays 16
                          bytes: regionIndex is its first 32-bit word ("unsigned int", since EAS_U32 is 64 bits on 64-bit
                          Windows, Linux and Android), gain moved after the unused age field (the steal scan
                          reads gain from the second word), and a stolen voice's next region is S_VOICE_MGR.midibnNextRegion[v]
                          (was S_SYNTH_VOICE.nextRegionIndex). The DLS reader's limits (change 12) are now 65535 waves, 65534
                          articulations (16-bit indexes) and 1,048,575 regions (our choice: the region pool size stays far
                          inside EAS_I32). Output is unchanged for every bank that loaded before.
  Added 2026-12-17 (prompt 019), marked "MIDIBN local modification (20)":
  (20) lib_src/eas_mdls.c/.h, eas_sndlib.h, eas_synth.h, eas_voicemgt.c: SFZ round robin and random selection. Parse_rgn reads
                          our private region chunk "mbsz" (written only by our SF2-to-DLS converter for SFZ instruments: a
                          flags word, sequence length | position << 8, random low, random high) into new S_DLS_REGION fields
                          (midibnFlags, midibnSeqLength, midibnSeqPosition, midibnSeqCounter, midibnRandLow, midibnRandHigh).
                          At note-on a region marked MIDIBN_RGN_SELECT plays only when its own counter is at its position (the
                          counter advances at every note that reaches the region and wraps at the length) and the note's
                          random number (0-65534, from S_VOICE_MGR.midibnRandSeed, which starts at 0 so renders repeat) is
                          inside [low, high). The counter lives in the loaded collection, so every channel and stream that
                          uses it shares it. Banks without the chunk play as before.
  Added 2026-12-17 (prompt 019), marked "MIDIBN local modification (21)":
  (21) lib_src/eas_mdls.c, eas_sndlib.h, eas_synth.h, eas_voicemgt.c: SFZ release triggers. The "mbsz" flags word's bits 1 and 2
                          mark a region trigger=release (MIDIBN_RGN_RELEASE) or trigger=release_key (MIDIBN_RGN_RELEASE_KEY);
                          S_DLS.midibnHasRelease is set when any region has one. Such a region never plays at note-on.
                          VMStartNote keeps the note-on velocity per (channel, key) in S_SYNTH.midibnNoteVel; after VMStopNote
                          has released the key's own voices, MIDIBNReleaseTrigger starts the current program's matching release
                          regions at that velocity (release_key: at the note-off; release: at the note-off when the sustain
                          pedal is up, else when the pedal goes up or controllers are reset), with round robin / random
                          selection as change 20. A key with no note-on starts nothing; all notes off, all sound off, mute
                          all and release all forget held keys. The voices get VOICE_FLAG_MIDIBN_RELEASE_TRIGGER (0x20; kept
                          through voice stealing): later note-offs leave them alone, so a non-looped one plays to its end; a
                          looped one gets its note-off after its first frame. VMStartVoice records the voice it took in
                          S_VOICE_MGR.midibnLastVoice. rt_decay is not played. Banks without the flags play as before.
  Changed 2026-12-22 (prompt 019), marked "MIDIBN local modification":
  (22) host_src/eas_hostmm.c: on Android only, EAS_HWMalloc takes blocks of 1 MB and more (a sound bank) straight from the system
                          (mmap) and EAS_HWFree gives them straight back (munmap), so the memory of a released soundfont is free
                          for the next one at once. The giving back is done by one helper thread, never by the audio thread;
                          MIDIBN_HWGiveBack waits for it. If mmap or the thread is refused, malloc as before. The same file has an
                          older addition for tests only (MIDIBN_FILL_NEW_MEMORY: new memory filled with a given byte).
  Added 2026-12-22 (prompt 021), marked "MIDIBN local modification (23)":
  (23) lib_src/eas_mdls.c: damaged DLS files. Chunk lengths are limited to the file; the chunks and connections read, and the memory for
                          the sounds, are limited in proportion to the file, above what any file without overlapping parts can
                          reach; the total size cannot wrap round in 32 bits; a sound that the pool table names several times is
                          read and kept once (it was stored again for each name); half a 16-bit sample at a sound's end is left
                          out; an instrument without regions gets one that no note matches (it played the next instrument's), and
                          the last region of every list is marked; a sample rate of 0 gives no tuning; conditional chunks
                          ("cdl ") are read to their end, so files that have them load (every one was refused); a file without
                          any articulation loads with the default one (it was refused); the duplicate file handle is closed on every way out of Parse_ptbl.
  Added 2026-12-23 (prompt 021), marked "MIDIBN local modification (24)":
  (24) lib_src/eas_mdls.c: loops at a sound's edges. One sample is kept before every sound and holds the last sample of a loop that starts
                          on the sound's first one (the mixer read what lay before it: a click at every turn of the loop); a loop that
                          stands only in a region and ends with the sound's data is accepted (the whole bank was refused).
  Added 2026-12-23 (prompt 021), marked "MIDIBN local modification":
  (25) lib_src/eas_wtengine.c: WT_NoiseGenerator takes the heard bits from the low 32 bits of its state. Where EAS_U32 is 64 bits (Windows
                          x64, Linux x64, 64-bit Android) higher bits came in and the noise was at full scale instead of 12 dB lower:
                          General MIDI's Seashore, Helicopter and Gunshot, the only built-in sounds that use it, were 10 to 13 dB too
                          loud. 32-bit builds are unchanged, and 64-bit builds now give the same samples as they do.
  (26) lib_src/eas_wtsynth.c, eas_wtengine.c/.h: the float filter with its cutoff at or above 0.495 of the output rate (10,915 Hz at
                          22,050 Hz) lets the sound through at the filter's level (frame.k = MIDIBN_SV_FILTER_PASS). It ran with its poles on
                          the edge of stability there, and as it feeds whole numbers back, the rounding built up to a tone at half the
                          output rate, up to full level. Below that cutoff the output is unchanged. Test for both:
                          ../../../platform/android/synth/tests/engine_sound_test.c (run by engine_sound_run.js).
  Added 2026-12-23 (prompt 021), marked "MIDIBN local modification" or "":
  (27) lib_src/eas_voicemgt.c, eas_synth.h (midibnNoteStart): VMCheckKeyGroup no longer ends the voices the same note-on has just started. A
                          soundfont sound of several layers in one exclusive class (a stereo hi-hat) lost all but its last layer. Not
                          under steal rule 1 "Sonivox original". The built-in bank has one region per note: unchanged.
  (28) lib_src/eas_voicemgt.c: VMStolenVoice clears VOICE_FLAG_MIDIBN_RELEASE_TRIGGER (of (21)). A note that took over the voice of an SFZ
                          release sound kept the mark, so its note-off was passed over and it never ended. Test for both:
                          ../../../platform/android/synth/tests/engine_sound_test.c (run by engine_sound_run.js).
  Added 2026-12-23 (prompt 021), marked "MIDIBN local modification (29)":
  (29) lib_src/eas_mdls.c: a release so long that its step rounds to 0 (over about 190 s at 22,050 Hz, 131 s at 16,000 Hz) takes a
                          step of 1, like attack and decay in (17); the same for the shutdown time and the second envelope's
                          release. Before, such a note never ended after its key was released. Test: midibn-loop-edge-tests.
  Added 2026-12-23 (prompt 021), marked "MIDIBN local modification":
  (30) lib_src/eas_mdls.c: Parse_data reads 16-bit samples straight to their place, not 32 bytes at a time through a small buffer.
                          The loaded sounds are the same; large banks load faster.
  Added 2026-12-24 (prompt 021), marked "MIDIBN local modification (31)" and "(32)":
  (31) lib_src/eas_reverb.c: ReverbSetParam empties the reverb when it is switched on or its wet level leaves 0. While the reverb is off its
                          delay line stands still, so the music from before it was switched off sounded once more.
  (32) lib_src/eas_reverb.c: ReverbSetParam loads a new room at once, not in the next block, so that the wet level set after it stands.
                          The room's own wet level (70 to 85 percent) sounded for one block before: a click at a low reverb amount.
                          With the reverb's settings left alone the output is unchanged. Test for both:
                          ../../../platform/android/synth/tests/engine_sound_test.c (run by engine_sound_run.js).
  Also changed, together with the files above, and not in the list by name: lib_src/eas_mdls.h, eas_dlssynth.h, eas_wtsynth.h,
  eas_audioconst.h, eas_rate.h, eas_monopath.h (each marked "MIDIBN" at the place), eas_public.c (the rate rows and the player's own calls) and eas_mixbuf.c (the length of its one buffer).
  Every file not named in this part is unchanged byte for byte.

Files that are NOT Sonivox (written for this player, here only because the build needs them)
  stubs/log/log.h                   stand-in for Android's platform header <log/log.h> (ALOGE, ALOGW, android_errorWriteLog)
  stubs/cutils/log.h                stand-in for <cutils/log.h> (includes the one above)
  stubs/media/MediaPlayerInterface.h empty stand-in; eas_hostmm.c includes it and uses nothing from it
  ../../../platform/android/synth/sonivox_midi_stream.c
                                    the open-source release DECLARES EAS_OpenMIDIStream / EAS_WriteMIDIStream /
                                    EAS_CloseMIDIStream (eas.h) but does not contain them (only the vendor's prebuilt
                                    libraries do; Android itself only plays MIDI files). The player implements the
                                    three functions on Sonivox's internal MIDI parser, the way eas_smf.c feeds it.
                                    It also holds the player's MIDIBN_* helpers (voice limit, counters, DLS banks,
                                    volume and limiter, overload relief, and MIDIBN_SetNotesOffFade for change 9, MIDIBN_SetSameKeyLimit for change 11).
                                    Changed 2026-11-19 (prompt 019): MIDIBN_SetStreamPolyphony (lowering the
                                    voice limit while voices sound) picks the voices to mute in a few passes over the voices
                                    instead of one full pass per muted voice, which grew with the square of the voices. The
                                    same voices are muted (tested: the audio afterwards is bit for bit the same). It reads only
                                    the library's own fields (voiceState, channel, midibnAge of change 5); no vendored file
                                    changed. The Windows x64 build compiles this file from here, not from its patched copy.

Build (v2/android/native/CMakeLists.txt, target midibn_sonivox): the settings of the platform's libsonivoxwithoutjet
(arm-wt-22k/Android.bp): -DEAS_WT_SYNTH -D_SAMPLE_RATE_22050 -DNUM_OUTPUT_CHANNELS=2 -DMAX_SYNTH_VOICES=64
-D_16_BIT_SAMPLES -D_FILTER_ENABLED -DDLS_SYNTHESIZER -D_REVERB_ENABLED -DUNIFIED_DEBUG_MESSAGES, -O2. Differences from the
platform build: -DMAX_SYNTH_VOICES=65535 (16384 until 2026-11-19, 4096 until 2026-11-18; Windows and Linux use 65535 too; the player still opens
the synth at 64 voices); no JET and no XMF/OTA/iMelody/RTTTL parsers; plain C sample kernels on every ABI (no ARM assembly,
no -DNATIVE_EAS_KERNEL); Sonivox's own warnings silenced (-w) for these files only; no -Werror. The files in this
folder are data: nothing here is run by the build except compiling the .c files listed above.
.gitattributes in this folder turns line-ending conversion off, so the files stay as downloaded.

Added 2026-12-17: an optional floating-point low-pass filter, ported from pedrolcl/sonivox
(https://github.com/pedrolcl/sonivox, file arm-wt-22k/lib_src/eas_filter_float.c, author rsp4jack, commits 54c19a4, b67408d
and b102fc1; Apache License 2.0, the same licence and NOTICE as the files above). Changed files: lib_src/eas_wt_IPC_frame.h
(float coefficients; MIDIBN_SV_FLOAT_FILTER_BUILT), eas_wtengine.h (float filter state, switch midibn_sv_float_filter),
eas_wtengine.c (WT_VoiceFilterFloat), eas_wtsynth.c (WT_SetFilterCoeffsFloat; WT_UpdateFilter uses it when switched on),
eas_dlssynth.c (DLS_UpdateFilter uses it when switched on); each place is marked "". Our changes to pedrolcl's code:
resonance taken as Sonivox's table index (0.75 dB per step); the filter is bypassed at or above half the output rate with no
resonance; the per-sample function is static; (2026-12-17) each voice reuses its last coefficients while the
cutoff and resonance are unchanged. The switch starts at 1 (the float filter; 0 = Sonivox's original fixed-point filter;
changed from 0 by an earlier change). The float
filter is not compiled where MIDIBN_SONIVOX_NO_FILTER (the Windows 98 lean build) or MIDIBN_SONIVOX_FIXED_FILTER_ONLY is set,
so machines without a floating-point unit keep the fixed-point path.
