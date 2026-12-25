// the SSE2 copy of event_store.cpp for the XP build's Analysis copy (see sse2_bridge.h). /arch:SSE2, no /GL.
#define MIDIBN_SSE2_COPY 1
#define midibn midibn_sse2
#include "../event_store.cpp"
