/* bb_library.h - the library on disk: shared vocabulary + books, crash-safe commits.
 *
 *   <root>/vocabulary.dat        global vocabulary (see bb_vocab.h)
 *   <root>/books/book_NNN.bbk    one compressed book each (see bb_book.h)
 *   <root>/COMMIT                exists only while a commit is being rolled forward
 *   <root>/.lock                 flock(2) target: shared for readers, exclusive for writers
 */
#ifndef BB_LIBRARY_H
#define BB_LIBRARY_H
#include "bb_book.h"

#define BB_LIB_CREATE 1u
#define BB_LIB_WRITE 2u

typedef struct {
    char root[512];
    bb_vocab vocab;
    int lock_fd;
    int writable;
} bb_library;

typedef struct { uint32_t book_id; uint64_t orig_size, stored_size, words, new_words, id_bytes; } bb_import_result;
typedef struct {
    uint32_t books, vocab_entries;
    uint64_t orig_bytes, book_bytes, vocab_bytes, words, id_bytes;
    uint32_t tier_entries[3];
    uint64_t tier_occ[3];
} bb_lib_stats;
typedef struct { uint32_t books; uint64_t words, before_bytes, after_bytes; } bb_reindex_result;

bb_status bb_lib_open(bb_library *L, const char *root, unsigned flags);
void bb_lib_close(bb_library *L);
bb_status bb_lib_import(bb_library *L, const char *file, bb_import_result *r);
bb_status bb_lib_import_buffer(bb_library *L, const char *title, const uint8_t *src, size_t n, bb_import_result *r);
bb_status bb_lib_book_ids(const bb_library *L, uint32_t **ids, size_t *n); /* sorted; caller frees */
bb_status bb_lib_open_book(const bb_library *L, uint32_t id, bb_book *b);
bb_status bb_lib_read(const bb_library *L, bb_book *b, uint64_t off, size_t len, uint8_t *out, size_t *got);
bb_status bb_lib_dump(const bb_library *L, bb_book *b, FILE *out);
bb_status bb_lib_stats_get(const bb_library *L, bb_lib_stats *st);
bb_status bb_lib_verify(const bb_library *L, FILE *report, unsigned *failures);
bb_status bb_lib_reindex(bb_library *L, bb_reindex_result *r);
#endif
