// The FM synthesizer's part of the Licences screen (project decision of 11-30: FM is public). Sources of the texts:
// v2/third_party/fm-engine/README.md (licence table), LICENSES/THIRD_PARTY.md, LICENSE-M-VAVE-FM1-Open.md, engine-gen/CREDITS-DMXOPL.md
// (the DMXOPL MIT text, unchanged) and engine-gen/hyb_banks_apogee.c (the Apogee notice). Included by synth_page.cpp only, in builds with
// the FM output. GTK copy of win32/licence_fm_text.inc (S7): no "FM-1" wording outside the factory bank title.
static const char kFmIntro[] =
    "Built-in synth (FM)\n"
    "The output \"Built-in synth (FM)\" plays MIDI with the FM synthesizer of this program (Copyright (C) 2026 Ray890, "
    "GNU General Public License, version 3 only). It contains ports of M-VAVE's FM1 Open (Copyright (c) 2026 M-VAVE), which come from "
    "Google's music-synthesizer-for-android and Dexed (Copyright 2012, 2013 Google Inc.; Copyright 2016-2025 Pascal Gauthier): those parts "
    "are under the Apache License, Version 2.0, or under the GNU General Public License, version 3 only, with M-VAVE's linking permission "
    "(the permission only adds rights; the files are used here under GPL version 3). The FM-1 factory DX7 voices are M-VAVE's, Apache "
    "License, Version 2.0. Because some parts are GPL version 3 only, a program built with the FM synthesizer is distributed under GPL "
    "version 3. The source code is published with the program.\n\n"
    "FM sound sets:\n"
    "- Sonivox native FM sounds: converted from Sonivox's FM sound bank, Copyright (c) 2005 Sonic Network, Inc., Apache License, Version 2.0 "
    "(see the Sonivox notice above).\n"
    "- DMXOPL: DMXOPL3 by Sneakernets (https://github.com/sneakernets/DMXOPL), MIT License; adapted: 14 instruments replaced, converted to "
    "hybrid patch records. The licence text follows.\n"
    "- Apogee Sound System: the General MIDI timbre bank of the Apogee Sound System (GMTIMBRE.C, "
    "https://github.com/jimdose/Apogee_Sound_System), Copyright (C) 1994-1995 Apogee Software, Ltd., licensed under the GNU General Public "
    "License, version 2 or (at your option) any later version; used here under version 3. Converted to hybrid patch records.\n\n"
    "---- DMXOPL: MIT License ----\n\n";
static const char kDmxoplLicence[] = R"LIC(MIT License

Copyright (c) 2017

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
)LIC";
