# dr_flac (third-party source, unchanged)

One file, `dr_flac.h`: David Reid's single-file FLAC audio decoder. The player's SFZ instrument reader
(`v2/platform/android/synth/sfz_to_sf2.cpp`) uses it to decode `.flac` samples to 16-bit sound.

| Item | Value |
|---|---|
| Source | https://raw.githubusercontent.com/mackron/dr_libs/master/dr_flac.h (author's repository https://github.com/mackron/dr_libs) |
| Version named in the file | dr_flac v0.13.5 |
| Last commit touching the file | 09e1d68709127b32e74c0029e04198df6ee0b4b2 (2026-11-16, read through the GitHub API) |
| Downloaded | 2026-12-17 (the user's OK: "You may download the small FLAC decoder") |
| Size | 549,743 bytes |
| SHA-256 | bd569c910a7c465e481fd50af84e2871e81e2154e30ac510d98f953cc0d5a546 |
| Licence | Choice of Public Domain (Unlicense) or MIT No Attribution (MIT-0), text at the end of the file and in `LICENSE-dr_flac.txt`. We use it under the public-domain choice. |

The file is kept exactly as downloaded; compile-time options are set where it is included (`sfz_to_sf2.cpp`):
`DR_FLAC_NO_SIMD` (no SSE2/SSE4.1/NEON code and no CPUID, so the 32-bit builds for processors without SSE2 stay free of
them), `DR_FLAC_NO_STDIO` and `DR_FLAC_NO_OGG` (decoding is from memory; Ogg-wrapped FLAC is not used).
