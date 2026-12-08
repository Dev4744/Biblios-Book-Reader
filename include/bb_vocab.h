/* bb_vocab.h - the global vocabulary: word <-> id, plus per-word frequency.
 *
 *   word -> id : Trie (optional; read-only openers skip building it)
 *   id -> word : offsets[] into one NUL-terminated string pool (4 bytes + word per entry)
 *
 * IDs are assigned sequentially and NEVER change except through an explicit reindex. */
#ifndef BB_VOCAB_H
#define BB_VOCAB_H
#include "bb_codec.h"
#include "bb_trie.h"
#include "bb_tokenizer.h"

typedef struct {
    bb_trie trie;
    int has_trie;
    char *pool;            /* words, each followed by '\0', in id order */
    size_t pool_len, pool_cap;
    uint32_t *offsets;     /* id -> offset into pool */
    uint64_t *freq;        /* id -> total occurrences across the library */
    uint32_t count, cap;
    uint32_t generation;   /* bumped by reindex; every book records the generation it was encoded with */
} bb_vocab;

bb_status bb_vocab_init(bb_vocab *v, int with_trie);
void bb_vocab_free(bb_vocab *v);
bb_status bb_vocab_intern(bb_vocab *v, const uint8_t *w, size_t len, uint32_t *id, int *is_new);
int bb_vocab_lookup(const bb_vocab *v, const uint8_t *w, size_t len, uint32_t *id);
/* Pointer is invalidated by the next intern. */
const char *bb_vocab_word(const bb_vocab *v, uint32_t id, size_t *len);
bb_status bb_vocab_save(const bb_vocab *v, const char *path);
bb_status bb_vocab_load(bb_vocab *v, const char *path, int with_trie);
size_t bb_vocab_mem_bytes(const bb_vocab *v);
#endif
