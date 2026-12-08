/* bb_codec.h - variable-width word-ID codec and the payload control codes.
 *
 * Lead byte        meaning
 *   0x00..0x7F     1-byte ID   : id = b0                                  (128 ids)
 *   0x80..0xBF     2-byte ID   : id = 128   + ((b0&0x3F)<<8  | b1)        (16384 ids)
 *   0xC0..0xDF     3-byte ID   : id = 16512 + ((b0&0x1F)<<16 | b1<<8 | b2) (2097152 ids)
 *   0xE0           LIT  : next byte n (1..255), then n literal bytes
 *   0xE1           one ' '          0xE2  one '\n'
 *   0xE3           BYTE : one literal byte follows
 *   0xE4           "\r\n"
 *   0xE5..0xFF     reserved (decoder rejects)
 * The lead byte alone determines the token length, so decoding is unambiguous. */
#ifndef BB_CODEC_H
#define BB_CODEC_H
#include "bb_common.h"

#define BB_ID_TIER1 128u
#define BB_ID_TIER2 16384u
#define BB_ID_TIER3 2097152u
#define BB_MAX_IDS (BB_ID_TIER1 + BB_ID_TIER2 + BB_ID_TIER3)

#define BB_CODE_LIT   0xE0
#define BB_CODE_SPACE 0xE1
#define BB_CODE_NL    0xE2
#define BB_CODE_BYTE  0xE3
#define BB_CODE_CRLF  0xE4

int bb_id_width(uint32_t id);                 /* 1..3, or 0 if id >= BB_MAX_IDS */
int bb_id_encode(uint32_t id, uint8_t out[3]);/* returns width (0 on invalid id) */
int bb_code_width(uint8_t lead);              /* 1..3 for ID lead bytes, 0 for control/reserved */
bb_status bb_id_decode(const uint8_t *p, size_t avail, uint32_t *id, int *width);
#endif
