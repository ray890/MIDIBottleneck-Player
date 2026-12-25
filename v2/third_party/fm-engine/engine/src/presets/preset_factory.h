/* preset_factory.h - stock's factory DX7 bank (128 voices, VMEM 16,384 bytes: the generator's
 * FM1_FM_PROGRAMS = 128 and its recorded VMEM SHA-256 cover all 128), unpacked from
 * third_party/mvave_dx7/apache/fm_factory.inc (Apache-2.0; THIRD_PARTY.md). Own decoder. */
#ifndef PRESET_FACTORY_H
#define PRESET_FACTORY_H
#include <stdint.h>

#define PRESET_FACTORY_VOICES 128u
#define PRESET_FACTORY_BYTES  16384u  /* 128 x 128-byte VMEM voices */

/* Decodes the first cap bytes of the bank into out (cap <= 16384; 128 = voice 1 alone).
 * Returns the bytes written (cap, or fewer if the data ends first), -1 if the data is damaged. */
int32_t preset_factory_decode(uint8_t *out, uint32_t cap);   /* ctx: ANY (pure) */

/* Decodes voice v (0..127) alone into out[128] without a bank-sized buffer: the bank's copies reach
 * back up to 16,290 bytes, so each wanted byte is traced back through the copies to its literal,
 * all 128 together, one scan of the packed table per step back (at most 20 scans for this bank).
 * Returns 128, or -1 if v is out of range or the data is damaged. Uses 384 static bytes. */
int32_t preset_factory_voice(uint8_t v, uint8_t *out);      /* ctx: MAIN */

#endif /* PRESET_FACTORY_H */
