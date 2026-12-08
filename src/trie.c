#include "bb_trie.h"
#include <stdlib.h>
#include <string.h>

#define NONE BB_TRIE_NONE

static bb_status new_node(bb_trie *t, uint8_t ch, uint32_t *out) {
    if (t->count == t->cap) {
        uint32_t nc = t->cap ? t->cap * 2 : 1024;
        if (nc <= t->cap || nc == NONE) return BB_ERR_NOMEM;
        bb_trie_node *p = realloc(t->nodes, (size_t)nc * sizeof *p);
        if (!p) return BB_ERR_NOMEM;
        t->nodes = p;
        t->cap = nc;
    }
    bb_trie_node *n = &t->nodes[t->count];
    n->first_child = NONE; n->next_sibling = NONE; n->value = NONE; n->ch = ch;
    *out = t->count++;
    return BB_OK;
}

bb_status bb_trie_init(bb_trie *t) {
    memset(t, 0, sizeof *t);
    uint32_t root;
    return new_node(t, 0, &root);
}

void bb_trie_free(bb_trie *t) { free(t->nodes); memset(t, 0, sizeof *t); }

int bb_trie_find(const bb_trie *t, const uint8_t *key, size_t len, uint32_t *value) {
    if (!t->nodes || len == 0) return 0;
    uint32_t n = 0;
    for (size_t i = 0; i < len; i++) {
        uint32_t k = t->nodes[n].first_child;
        while (k != NONE && t->nodes[k].ch != key[i]) k = t->nodes[k].next_sibling;
        if (k == NONE) return 0;
        n = k;
    }
    if (t->nodes[n].value == NONE) return 0;
    if (value) *value = t->nodes[n].value;
    return 1;
}

bb_status bb_trie_get_or_insert(bb_trie *t, const uint8_t *key, size_t len,
                                uint32_t candidate, uint32_t *value, int *inserted) {
    if (len == 0 || candidate == NONE || !t->nodes) return BB_ERR_ARG;
    uint32_t n = 0;
    for (size_t i = 0; i < len; i++) {
        uint32_t k = t->nodes[n].first_child;
        while (k != NONE && t->nodes[k].ch != key[i]) k = t->nodes[k].next_sibling;
        if (k == NONE) {
            bb_status s = new_node(t, key[i], &k);
            if (s) return s;
            t->nodes[k].next_sibling = t->nodes[n].first_child; /* push at head, O(1) */
            t->nodes[n].first_child = k;
        }
        n = k;
    }
    *inserted = (t->nodes[n].value == NONE);
    if (*inserted) t->nodes[n].value = candidate;
    *value = t->nodes[n].value;
    return BB_OK;
}

size_t bb_trie_bytes(const bb_trie *t) { return (size_t)t->cap * sizeof(bb_trie_node); }
