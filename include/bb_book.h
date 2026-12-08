/* bb_book.h - compressed book file: encoder, random-access decoder, verifier.
 *
 * File layout (all integers little-endian), format version 1:
 *   [0..80)    header  "BIBK" u16 ver u16 flags u32 book_id u32 vocab_gen u32 vocab_required
 *                      u32 orig_crc u64 orig_size u64 word_count u64 id_bytes u64 payload_size
 *                      u32 cp_count u32 cp_interval u32 title_len u32 payload_crc u32 meta_crc
 *                      u32 header_crc (crc of bytes 0..75)
 *   title      title_len bytes
 *   payload    codec stream (see bb_codec.h)
 *   checkpoints cp_count * { u64 orig_offset, u64 payload_offset }  (sorted, first is 0/0)
 * meta_crc covers title + checkpoint table; payload_crc covers the payload. */
#ifndef BB_BOOK_H
#define BB_BOOK_H
#include "bb_common.h"
#include "bb_vocab.h"

#define BB_BOOK_HDR_SIZE 80
#define BB_BOOK_VERSION 1
#define BB_DEFAULT_CP_INTERVAL 4096u

typedef struct {
    uint32_t book_id, vocab_gen, vocab_required, orig_crc;
    uint64_t orig_size, word_count, id_bytes, payload_size;
    uint32_t cp_count, cp_interval, title_len, payload_crc, meta_crc;
    char title[256];
    uint64_t file_size;
} bb_book_info;

typedef struct {
    FILE *f;
    bb_book_info info;
    uint64_t *cp_orig, *cp_pay;
    uint8_t buf[8192];
    size_t buf_pos, buf_len;
    uint64_t fetched;      /* payload bytes pulled from disk so far */
    uint32_t run_crc;
    int crc_on;
} bb_book;

typedef int (*bb_sink_fn)(const uint8_t *data, size_t len, void *ctx); /* nonzero => stop */

/* Encode src into a new book file. Every word must already be in `v`. */
bb_status bb_book_encode(const char *path, uint32_t book_id, const char *title,
                         const uint8_t *src, size_t n, const bb_vocab *v,
                         uint32_t cp_interval, bb_book_info *out);
bb_status bb_book_open(bb_book *b, const char *path);
void bb_book_close(bb_book *b);
/* Stream original bytes [start, end) to sink. Memory use is independent of book size. */
bb_status bb_book_walk(bb_book *b, const bb_vocab *v, uint64_t start, uint64_t end, bb_sink_fn sink, void *ctx);
bb_status bb_book_read_range(bb_book *b, const bb_vocab *v, uint64_t off, size_t len, uint8_t *out, size_t *got);
/* Full decode + checksum + checkpoint + vocabulary-consistency check. */
bb_status bb_book_verify(bb_book *b, const bb_vocab *v, char *msg, size_t msgsz);
#endif
