#include "bb_vocab.h"
#include <stdlib.h>
#include <string.h>

#define VOCAB_HDR 24
#define VOCAB_VERSION 1

bb_status bb_vocab_init(bb_vocab *v, int with_trie) {
    memset(v, 0, sizeof *v);
    v->generation = 1;
    if (with_trie) {
        bb_status s = bb_trie_init(&v->trie);
        if (s) return s;
        v->has_trie = 1;
    }
    return BB_OK;
}

void bb_vocab_free(bb_vocab *v) {
    bb_trie_free(&v->trie);
    free(v->pool); free(v->offsets); free(v->freq);
    memset(v, 0, sizeof *v);
}

static bb_status grow_ids(bb_vocab *v) {
    if (v->count < v->cap) return BB_OK;
    uint32_t nc = v->cap ? v->cap * 2 : 1024;
    uint32_t *o = realloc(v->offsets, (size_t)nc * sizeof *o);
    if (!o) return BB_ERR_NOMEM;
    v->offsets = o;
    uint64_t *f = realloc(v->freq, (size_t)nc * sizeof *f);
    if (!f) return BB_ERR_NOMEM;
    v->freq = f;
    v->cap = nc;
    return BB_OK;
}

static bb_status grow_pool(bb_vocab *v, size_t extra) {
    if (v->pool_len + extra > UINT32_MAX) return BB_ERR_FULL;
    if (v->pool_len + extra <= v->pool_cap) return BB_OK;
    size_t nc = v->pool_cap ? v->pool_cap : 4096;
    while (nc < v->pool_len + extra) nc *= 2;
    char *p = realloc(v->pool, nc);
    if (!p) return BB_ERR_NOMEM;
    v->pool = p;
    v->pool_cap = nc;
    return BB_OK;
}

int bb_vocab_lookup(const bb_vocab *v, const uint8_t *w, size_t len, uint32_t *id) {
    return v->has_trie && bb_trie_find(&v->trie, w, len, id);
}

bb_status bb_vocab_intern(bb_vocab *v, const uint8_t *w, size_t len, uint32_t *id, int *is_new) {
    if (!v->has_trie || len == 0 || len > BB_MAX_WORD_LEN) return BB_ERR_ARG;
    uint32_t val;
    int ins = 0;
    if (v->count >= BB_MAX_IDS) { /* full: only already-known words are acceptable */
        if (!bb_trie_find(&v->trie, w, len, &val)) return BB_ERR_FULL;
        *id = val;
        if (is_new) *is_new = 0;
        return BB_OK;
    }
    bb_status s = grow_ids(v);
    if (s) return s;
    s = grow_pool(v, len + 1);
    if (s) return s;
    s = bb_trie_get_or_insert(&v->trie, w, len, v->count, &val, &ins);
    if (s) return s;
    if (ins) {
        v->offsets[v->count] = (uint32_t)v->pool_len;
        memcpy(v->pool + v->pool_len, w, len);
        v->pool[v->pool_len + len] = '\0';
        v->pool_len += len + 1;
        v->freq[v->count] = 0;
        v->count++;
    }
    *id = val;
    if (is_new) *is_new = ins;
    return BB_OK;
}

const char *bb_vocab_word(const bb_vocab *v, uint32_t id, size_t *len) {
    if (id >= v->count) return NULL;
    const char *w = v->pool + v->offsets[id];
    if (len) *len = strlen(w);
    return w;
}

size_t bb_vocab_mem_bytes(const bb_vocab *v) {
    return v->pool_cap + (size_t)v->cap * (sizeof *v->offsets + sizeof *v->freq) + (v->has_trie ? bb_trie_bytes(&v->trie) : 0);
}

/* File: "BIBV" u16 version u16 flags u32 generation u32 count u64 pool_len |
 *       pool (NUL-terminated words in id order) | count * u64 freq | u32 crc32(all preceding bytes) */
bb_status bb_vocab_save(const bb_vocab *v, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return BB_ERR_IO;
    uint32_t crc = 0;
    uint8_t h[VOCAB_HDR] = {0};
    memcpy(h, "BIBV", 4);
    bb_put16(h + 4, VOCAB_VERSION);
    bb_put32(h + 8, v->generation);
    bb_put32(h + 12, v->count);
    bb_put64(h + 16, v->pool_len);
    bb_status s = bb_fwrite_crc(f, &crc, h, sizeof h);
    if (!s) s = bb_fwrite_crc(f, &crc, v->pool, v->pool_len);
    uint8_t chunk[8 * 512];
    for (uint32_t i = 0; !s && i < v->count;) {
        size_t k = 0;
        while (k < 512 && i < v->count) { bb_put64(chunk + 8 * k, v->freq[i]); k++; i++; }
        s = bb_fwrite_crc(f, &crc, chunk, 8 * k);
    }
    if (!s) { uint8_t c[4]; bb_put32(c, crc); s = bb_fwrite_crc(f, NULL, c, 4); }
    bb_status c = bb_fclose_sync(f);
    return s ? s : c;
}

bb_status bb_vocab_load(bb_vocab *v, const char *path, int with_trie) {
    memset(v, 0, sizeof *v);
    uint8_t *buf; size_t len;
    bb_status s = bb_read_file(path, &buf, &len);
    if (s) return s;
    s = BB_ERR_FORMAT;
    if (len < VOCAB_HDR + 4 || memcmp(buf, "BIBV", 4) != 0 || bb_get16(buf + 4) != VOCAB_VERSION) goto out;
    s = BB_ERR_CORRUPT;
    if (bb_crc32(0, buf, len - 4) != bb_get32(buf + len - 4)) goto out;
    uint32_t gen = bb_get32(buf + 8), count = bb_get32(buf + 12);
    uint64_t pool_len = bb_get64(buf + 16);
    if (count > BB_MAX_IDS || pool_len > len || VOCAB_HDR + pool_len + (uint64_t)count * 8 + 4 != len) goto out;
    s = bb_vocab_init(v, with_trie);
    if (s) goto out;
    v->generation = gen;
    size_t cap = count ? count : 1;
    v->pool = malloc(pool_len ? pool_len : 1);
    v->offsets = malloc(cap * sizeof *v->offsets);
    v->freq = malloc(cap * sizeof *v->freq);
    if (!v->pool || !v->offsets || !v->freq) { s = BB_ERR_NOMEM; goto fail; }
    memcpy(v->pool, buf + VOCAB_HDR, pool_len);
    v->pool_len = pool_len; v->pool_cap = pool_len ? pool_len : 1; v->cap = (uint32_t)cap;
    const uint8_t *fr = buf + VOCAB_HDR + pool_len;
    size_t pos = 0;
    for (uint32_t i = 0; i < count; i++) {
        const char *w = v->pool + pos;
        const char *z = memchr(w, 0, pool_len - pos);
        if (!z || z == w || (size_t)(z - w) > BB_MAX_WORD_LEN) { s = BB_ERR_CORRUPT; goto fail; }
        v->offsets[i] = (uint32_t)pos;
        v->freq[i] = bb_get64(fr + 8 * (size_t)i);
        if (with_trie) {
            uint32_t val; int ins;
            s = bb_trie_get_or_insert(&v->trie, (const uint8_t *)w, (size_t)(z - w), i, &val, &ins);
            if (s) goto fail;
            if (!ins) { s = BB_ERR_CORRUPT; goto fail; } /* duplicate word */
        }
        pos += (size_t)(z - w) + 1;
    }
    if (pos != pool_len) { s = BB_ERR_CORRUPT; goto fail; }
    v->count = count;
    free(buf);
    return BB_OK;
fail:
    bb_vocab_free(v);
out:
    free(buf);
    return s;
}
