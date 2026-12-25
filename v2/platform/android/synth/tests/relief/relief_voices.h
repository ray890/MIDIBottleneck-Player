/* a look at Sonivox's own voices, for relief_tests.cpp (test only). */
#ifndef RELIEF_VOICES_H
#define RELIEF_VOICES_H
#ifdef __cplusplus
extern "C" {
#endif
enum { RV_OTHER = 0, RV_RELEASE = 1, RV_MUTING = 2, RV_FREE = 3 };
typedef struct { int state, gain, channel, note; } ReliefVoice;   /* channel: 0 to 15 */
int relief_voices(void* eas, ReliefVoice* out, int room);   /* how many voice places were written (free ones too) */
int relief_counted(void* eas);   /* the voices Sonivox's own books count: the sum of |count| over the pools; 0 when nothing sounds */
int relief_sp_midi_on(void* eas);   /* 1 while an SP-MIDI message is in force in any of Sonivox's synths */
void relief_set_stolen(void* eas, unsigned value);   /* sets the 32-bit count of notes that took over a voice */
#ifdef __cplusplus
}
#endif
#endif
