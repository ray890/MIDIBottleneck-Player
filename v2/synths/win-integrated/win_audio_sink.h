// The audio output of the Windows synths. The synth code names only AudioSink; all outputs have the same interface.
//  - x64 and x86 builds (Windows 7 and later): WASAPI shared mode.
//  - XP builds: ChosenSink, which picks WASAPI on Windows 7 and later and waveOut on XP and Vista when the synth is made (,
//    project decision).
//  - 9x build: waveOut only (no SSE, Windows 95 and later).
#pragma once
#if defined(MIDIBN_XP_BUILD) && !defined(MIDIBN_WIN98_BUILD)
#include "chosen_sink.h"
namespace midibn { namespace synths { typedef ChosenSink AudioSink; } }
#define MIDIBN_HAVE_WASAPI_SINK 1
#define MIDIBN_HAVE_WAVEOUT_SINK 1
#elif defined(MIDIBN_XP_BUILD)
#include "waveout_sink.h"
namespace midibn { namespace synths { typedef WaveOutSink AudioSink; } }
#define MIDIBN_HAVE_WAVEOUT_SINK 1
#else
#include "wasapi_sink.h"
namespace midibn { namespace synths { typedef WasapiSink AudioSink; } }
#define MIDIBN_HAVE_WASAPI_SINK 1
#endif
