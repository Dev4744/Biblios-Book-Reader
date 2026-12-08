/* bb_trie.h - byte-keyed trie, first-child/next-sibling layout in one arena.
 * 16 bytes per node, 32-bit indices (no pointers => realloc-safe, cache friendly). */
#ifndef BB_TRIE_H
#define BB_TRIE_H
#include "bb_common.h"
#define BB_TRIE_NONE 0xFFFFFFFFu

typedef struct {
    uint32_t first_child;
    uint32_t next_sibling;
    uint32_t value;      /* BB_TRIE_NONE => not a terminal node */
    uint8_t ch;
} bb_trie_node;

typedef struct {
    bb_trie_node *nodes; /* nodes[0] is the root */
    uint32_t count, cap;
} bb_trie;

bb_status bb_trie_init(bb_trie *t);
void bb_trie_free(bb_trie *t);
int bb_trie_find(const bb_trie *t, const uint8_t *key, size_t len, uint32_t *value);
/* Single descent: returns the existing value, or stores `candidate` if the key is new. */
bb_status bb_trie_get_or_insert(bb_trie *t, const uint8_t *key, size_t len,
                                uint32_t candidate, uint32_t *value, int *inserted);
size_t bb_trie_bytes(const bb_trie *t);
#endif
