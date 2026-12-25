/* see hole_look.c */
#ifndef HOLE_LOOK_H
#define HOLE_LOOK_H
#ifdef __cplusplus
extern "C" {
#endif
typedef struct { int held, release, muting, waiting, fresh, limiter, behind; long long gain_sum; unsigned started, stolen, refused; } HoleLook;   /* waiting: a cut voice whose new note starts in the next block; limiter: 65536 = no reduction */
void hole_look(void* eas, HoleLook* out);
#ifdef __cplusplus
}
#endif
#endif
