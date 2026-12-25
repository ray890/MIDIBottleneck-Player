/* fm_bank_tables.h: a sound set read from a file, as the FM engine's own patch records. Plain C: filled by fm_bank_file.cpp,
 * read on the sound thread by gm_hyb_rec (win-integrated/fm_gm_hyb_private.c). The engine copies a record when a note starts and keeps
 * no pointer to it, so the sound thread may change the set between two blocks. */
#ifndef MIDIBN_FM_BANK_TABLES_H
#define MIDIBN_FM_BANK_TABLES_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define FM_BANK_FILE_REC 56u              /* 16 bytes of header + 4 operators of 10 */
typedef struct {
    uint8_t  has_prog[128], has_drum[128];          /* 0 = not in the file: the default set's sound plays */
    uint8_t  prog[128][FM_BANK_FILE_REC];
    uint8_t  drum[128][FM_BANK_FILE_REC];           /* by note number */
    unsigned programs, drums;                       /* how many has_... are set */
} fm_bank_tables_t;
/* Sound thread only (as fm_altbank_select): the set that selector value 5 plays from the next note on; 0 = none. The caller keeps it alive. */
void fm_altbank_file(const fm_bank_tables_t *t);
int  fm_altbank_select(int gm, int parts);
/* (fm_preset_factory_file.c), sound thread only: the DX7 voices (128 packed bytes each) that programs 0 to n - 1 play in the place of
 * the FM-1's factory voices, from the next program change on; 0 = none. The caller keeps them alive. fm_dx7_reload: in every part now. */
void fm_dx7_file(const uint8_t *voices, unsigned n);
void fm_dx7_reload(void);
#ifdef __cplusplus
}
#endif
#endif
