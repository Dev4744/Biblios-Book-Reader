#include "bb_book.h"
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/types.h>

/* ---------- encoder ---------- */
typedef struct {
    FILE *f;
    uint8_t buf[65536];
    size_t n;
    uint32_t crc;
    uint64_t payload, orig_pos, next_cp;
    uint64_t *cpo, *cpp;
    uint32_t ncp, capcp, interval;
    uint64_t words, idbytes;
    uint32_t maxid1;
} enc_t;

static bb_status enc_flush(enc_t *e) {
    if (e->n) {
        if (fwrite(e->buf, 1, e->n, e->f) != e->n) return BB_ERR_IO;
        e->crc = bb_crc32(e->crc, e->buf, e->n);
        e->n = 0;
    }
    return BB_OK;
}

/* Emit one atomic item (a word ID or one control code). A checkpoint is dropped
 * before the item whenever `interval` original bytes have passed since the last one. */
static bb_status enc_item(enc_t *e, size_t orig_len, const uint8_t *code, size_t clen) {
    if (e->ncp == 0 || e->orig_pos >= e->next_cp) {
        if (e->ncp == e->capcp) {
            uint32_t nc = e->capcp ? e->capcp * 2 : 256;
            uint64_t *a = realloc(e->cpo, (size_t)nc * sizeof *a);
            if (!a) return BB_ERR_NOMEM;
            e->cpo = a;
            uint64_t *b = realloc(e->cpp, (size_t)nc * sizeof *b);
            if (!b) return BB_ERR_NOMEM;
            e->cpp = b;
            e->capcp = nc;
        }
        e->cpo[e->ncp] = e->orig_pos;
        e->cpp[e->ncp] = e->payload;
        e->ncp++;
        e->next_cp = e->orig_pos + e->interval;
    }
    if (e->n + clen > sizeof e->buf) {
        bb_status s = enc_flush(e);
        if (s) return s;
    }
    memcpy(e->buf + e->n, code, clen);
    e->n += clen;
    e->payload += clen;
    e->orig_pos += orig_len;
    return BB_OK;
}

bb_status bb_book_encode(const char *path, uint32_t book_id, const char *title,
                         const uint8_t *src, size_t n, const bb_vocab *v,
                         uint32_t cp_interval, bb_book_info *out) {
    if (!v->has_trie || cp_interval == 0) return BB_ERR_ARG;
    size_t tl = title ? strlen(title) : 0;
    if (tl > 255) tl = 255;
    enc_t *e = calloc(1, sizeof *e);
    if (!e) return BB_ERR_NOMEM;
    e->interval = cp_interval;
    bb_status s = BB_OK;
    uint8_t hdr[BB_BOOK_HDR_SIZE] = {0};
    bb_tokenizer tz;
    bb_token tk;
    uint32_t meta_crc = 0, hcrc;
    uint8_t rec[16];
    e->f = fopen(path, "wb");
    if (!e->f) { free(e); return BB_ERR_IO; }
    if (fwrite(hdr, 1, sizeof hdr, e->f) != sizeof hdr || (tl && fwrite(title, 1, tl, e->f) != tl)) { s = BB_ERR_IO; goto fail; }

    bb_tok_init(&tz, src, n);
    while (bb_tok_next(&tz, &tk)) {
        if (tk.kind == BB_TOK_WORD) {
            uint32_t id;
            uint8_t code[3];
            if (!bb_vocab_lookup(v, tk.data, tk.len, &id)) { s = BB_ERR_CORRUPT; goto fail; }
            int w = bb_id_encode(id, code);
            s = enc_item(e, tk.len, code, (size_t)w);
            if (s) goto fail;
            e->words++;
            e->idbytes += (uint64_t)w;
            if (id + 1 > e->maxid1) e->maxid1 = id + 1;
        } else {
            const uint8_t *d = tk.data;
            size_t len = tk.len, i = 0;
            while (i < len) {
                uint8_t code[258];
                size_t clen, olen;
                if (d[i] == ' ') { code[0] = BB_CODE_SPACE; clen = 1; olen = 1; }
                else if (d[i] == '\n') { code[0] = BB_CODE_NL; clen = 1; olen = 1; }
                else if (d[i] == '\r' && i + 1 < len && d[i + 1] == '\n') { code[0] = BB_CODE_CRLF; clen = 1; olen = 2; }
                else {
                    size_t j = i + 1;
                    while (j < len && j - i < 255 && d[j] != ' ' && d[j] != '\n' &&
                           !(d[j] == '\r' && j + 1 < len && d[j + 1] == '\n')) j++;
                    olen = j - i;
                    if (olen == 1) { code[0] = BB_CODE_BYTE; code[1] = d[i]; clen = 2; }
                    else { code[0] = BB_CODE_LIT; code[1] = (uint8_t)olen; memcpy(code + 2, d + i, olen); clen = olen + 2; }
                }
                s = enc_item(e, olen, code, clen);
                if (s) goto fail;
                i += olen;
            }
        }
    }
    if ((s = enc_flush(e)) != BB_OK) goto fail;

    meta_crc = bb_crc32(0, title, tl);
    for (uint32_t i = 0; i < e->ncp; i++) {
        bb_put64(rec, e->cpo[i]); bb_put64(rec + 8, e->cpp[i]);
        if ((s = bb_fwrite_crc(e->f, &meta_crc, rec, 16)) != BB_OK) goto fail;
    }
    memcpy(hdr, "BIBK", 4);
    bb_put16(hdr + 4, BB_BOOK_VERSION);
    bb_put32(hdr + 8, book_id);
    bb_put32(hdr + 12, v->generation);
    bb_put32(hdr + 16, e->maxid1);
    bb_put32(hdr + 20, bb_crc32(0, src, n));
    bb_put64(hdr + 24, n);
    bb_put64(hdr + 32, e->words);
    bb_put64(hdr + 40, e->idbytes);
    bb_put64(hdr + 48, e->payload);
    bb_put32(hdr + 56, e->ncp);
    bb_put32(hdr + 60, e->interval);
    bb_put32(hdr + 64, (uint32_t)tl);
    bb_put32(hdr + 68, e->crc);
    bb_put32(hdr + 72, meta_crc);
    hcrc = bb_crc32(0, hdr, 76);
    bb_put32(hdr + 76, hcrc);
    if (fseek(e->f, 0, SEEK_SET) != 0 || fwrite(hdr, 1, sizeof hdr, e->f) != sizeof hdr) { s = BB_ERR_IO; goto fail; }
    if (out) {
        memset(out, 0, sizeof *out);
        out->book_id = book_id; out->vocab_gen = v->generation; out->vocab_required = e->maxid1;
        out->orig_crc = bb_get32(hdr + 20); out->orig_size = n; out->word_count = e->words;
        out->id_bytes = e->idbytes; out->payload_size = e->payload; out->cp_count = e->ncp;
        out->cp_interval = e->interval; out->title_len = (uint32_t)tl; out->payload_crc = e->crc; out->meta_crc = meta_crc;
        memcpy(out->title, title ? title : "", tl);
        out->file_size = BB_BOOK_HDR_SIZE + tl + e->payload + (uint64_t)e->ncp * 16;
    }
    s = bb_fclose_sync(e->f);
    goto done;
fail:
    fclose(e->f);
done:
    free(e->cpo); free(e->cpp); free(e);
    return s;
}

/* ---------- reader ---------- */
void bb_book_close(bb_book *b) {
    if (b->f) fclose(b->f);
    free(b->cp_orig); free(b->cp_pay);
    memset(b, 0, sizeof *b);
}

bb_status bb_book_open(bb_book *b, const char *path) {
    memset(b, 0, sizeof *b);
    b->f = fopen(path, "rb");
    if (!b->f) return errno == ENOENT ? BB_ERR_NOTFOUND : BB_ERR_IO;
    bb_status s = BB_ERR_FORMAT;
    uint8_t h[BB_BOOK_HDR_SIZE];
    uint8_t *cps = NULL;
    bb_book_info *i = &b->info;
    off_t sz;
    uint32_t mcrc;
    if (fread(h, 1, sizeof h, b->f) != sizeof h || memcmp(h, "BIBK", 4) != 0 || bb_get16(h + 4) != BB_BOOK_VERSION) goto fail;
    s = BB_ERR_CORRUPT;
    if (bb_crc32(0, h, 76) != bb_get32(h + 76)) goto fail;
    i->book_id = bb_get32(h + 8); i->vocab_gen = bb_get32(h + 12); i->vocab_required = bb_get32(h + 16);
    i->orig_crc = bb_get32(h + 20); i->orig_size = bb_get64(h + 24); i->word_count = bb_get64(h + 32);
    i->id_bytes = bb_get64(h + 40); i->payload_size = bb_get64(h + 48); i->cp_count = bb_get32(h + 56);
    i->cp_interval = bb_get32(h + 60); i->title_len = bb_get32(h + 64); i->payload_crc = bb_get32(h + 68);
    i->meta_crc = bb_get32(h + 72);
    if (fseeko(b->f, 0, SEEK_END) != 0 || (sz = ftello(b->f)) < 0) { s = BB_ERR_IO; goto fail; }
    i->file_size = (uint64_t)sz;
    if (i->title_len > 255 || i->payload_size > i->file_size || i->cp_count > i->file_size / 16) goto fail;
    if (BB_BOOK_HDR_SIZE + (uint64_t)i->title_len + i->payload_size + (uint64_t)i->cp_count * 16 != i->file_size) goto fail; /* truncated / padded */
    if (fseeko(b->f, BB_BOOK_HDR_SIZE, SEEK_SET) != 0 || fread(i->title, 1, i->title_len, b->f) != i->title_len) { s = BB_ERR_IO; goto fail; }
    i->title[i->title_len] = '\0';
    mcrc = bb_crc32(0, i->title, i->title_len);
    size_t nc = i->cp_count;
    cps = malloc(nc * 16 + 1);
    b->cp_orig = malloc((nc + 1) * sizeof *b->cp_orig);
    b->cp_pay = malloc((nc + 1) * sizeof *b->cp_pay);
    if (!cps || !b->cp_orig || !b->cp_pay) { s = BB_ERR_NOMEM; goto fail; }
    if (fseeko(b->f, (off_t)(BB_BOOK_HDR_SIZE + i->title_len + i->payload_size), SEEK_SET) != 0 ||
        fread(cps, 16, nc, b->f) != nc) { s = BB_ERR_IO; goto fail; }
    mcrc = bb_crc32(mcrc, cps, nc * 16);
    if (mcrc != i->meta_crc) goto fail;
    for (size_t k = 0; k < nc; k++) {
        b->cp_orig[k] = bb_get64(cps + 16 * k);
        b->cp_pay[k] = bb_get64(cps + 16 * k + 8);
        if (b->cp_orig[k] > i->orig_size || b->cp_pay[k] > i->payload_size) goto fail;
        if (k && (b->cp_orig[k] <= b->cp_orig[k - 1] || b->cp_pay[k] <= b->cp_pay[k - 1])) goto fail;
    }
    if (nc && (b->cp_orig[0] != 0 || b->cp_pay[0] != 0)) goto fail;
    if (!nc && i->orig_size) goto fail;
    free(cps);
    return BB_OK;
fail:
    free(cps);
    bb_book_close(b);
    return s;
}

static int rd_byte(bb_book *b) { /* -1 = end of payload, -2 = I/O error */
    if (b->buf_pos == b->buf_len) {
        uint64_t remain = b->info.payload_size - b->fetched;
        if (!remain) return -1;
        size_t want = remain < sizeof b->buf ? (size_t)remain : sizeof b->buf;
        size_t got = fread(b->buf, 1, want, b->f);
        if (got == 0) return -2;
        if (b->crc_on) b->run_crc = bb_crc32(b->run_crc, b->buf, got);
        b->buf_len = got; b->buf_pos = 0; b->fetched += got;
    }
    return b->buf[b->buf_pos++];
}

static bb_status seek_payload(bb_book *b, uint64_t p) {
    if (fseeko(b->f, (off_t)(BB_BOOK_HDR_SIZE + b->info.title_len + p), SEEK_SET) != 0) return BB_ERR_IO;
    b->fetched = p; b->buf_pos = b->buf_len = 0;
    return BB_OK;
}

typedef struct { const uint8_t *data; size_t len; int is_word, width; } tok_t;

static bb_status next_token(bb_book *b, const bb_vocab *v, uint8_t *tmp, tok_t *t) {
    static const uint8_t sp = ' ', nl = '\n', crlf[2] = {'\r', '\n'};
    int c = rd_byte(b);
    if (c == -1) return BB_ERR_NOTFOUND; /* clean end of payload */
    if (c < 0) return BB_ERR_IO;
    t->is_word = 0; t->width = 0;
    if (c < 0xE0) {
        uint8_t raw[3] = {(uint8_t)c, 0, 0};
        int w = bb_code_width(raw[0]);
        for (int k = 1; k < w; k++) {
            int x = rd_byte(b);
            if (x < 0) return x == -1 ? BB_ERR_CORRUPT : BB_ERR_IO;
            raw[k] = (uint8_t)x;
        }
        uint32_t id;
        if (bb_id_decode(raw, (size_t)w, &id, NULL) != BB_OK || id >= v->count) return BB_ERR_CORRUPT;
        t->data = (const uint8_t *)bb_vocab_word(v, id, &t->len);
        t->is_word = 1; t->width = w;
        return BB_OK;
    }
    switch (c) {
    case BB_CODE_SPACE: t->data = &sp; t->len = 1; return BB_OK;
    case BB_CODE_NL: t->data = &nl; t->len = 1; return BB_OK;
    case BB_CODE_CRLF: t->data = crlf; t->len = 2; return BB_OK;
    case BB_CODE_BYTE: {
        int x = rd_byte(b);
        if (x < 0) return x == -1 ? BB_ERR_CORRUPT : BB_ERR_IO;
        tmp[0] = (uint8_t)x; t->data = tmp; t->len = 1;
        return BB_OK;
    }
    case BB_CODE_LIT: {
        int n = rd_byte(b);
        if (n == -2) return BB_ERR_IO;
        if (n <= 0) return BB_ERR_CORRUPT;
        for (int k = 0; k < n; k++) {
            int x = rd_byte(b);
            if (x < 0) return x == -1 ? BB_ERR_CORRUPT : BB_ERR_IO;
            tmp[k] = (uint8_t)x;
        }
        t->data = tmp; t->len = (size_t)n;
        return BB_OK;
    }
    default: return BB_ERR_CORRUPT; /* reserved code */
    }
}

bb_status bb_book_walk(bb_book *b, const bb_vocab *v, uint64_t start, uint64_t end, bb_sink_fn sink, void *ctx) {
    if (b->info.vocab_required > v->count || b->info.vocab_gen != v->generation) return BB_ERR_CORRUPT;
    if (start >= b->info.orig_size || start >= end) return BB_OK;
    size_t lo = 0, hi = b->info.cp_count; /* last checkpoint with cp_orig <= start */
    while (hi - lo > 1) {
        size_t mid = lo + (hi - lo) / 2;
        if (b->cp_orig[mid] <= start) lo = mid; else hi = mid;
    }
    b->crc_on = 0;
    bb_status s = seek_payload(b, b->cp_pay[lo]);
    if (s) return s;
    uint64_t cur = b->cp_orig[lo];
    uint8_t tmp[256];
    tok_t t;
    while (cur < end) {
        s = next_token(b, v, tmp, &t);
        if (s == BB_ERR_NOTFOUND) break;
        if (s) return s;
        uint64_t tend = cur + t.len;
        if (tend > start) {
            uint64_t a = start > cur ? start - cur : 0;
            uint64_t z = end < tend ? end - cur : t.len;
            if (sink(t.data + a, (size_t)(z - a), ctx)) return BB_OK;
        }
        cur = tend;
    }
    return BB_OK;
}

typedef struct { uint8_t *out; size_t pos; } copy_ctx;
static int copy_sink(const uint8_t *d, size_t n, void *ctx) {
    copy_ctx *c = ctx;
    memcpy(c->out + c->pos, d, n);
    c->pos += n;
    return 0;
}

bb_status bb_book_read_range(bb_book *b, const bb_vocab *v, uint64_t off, size_t len, uint8_t *out, size_t *got) {
    copy_ctx c = {out, 0};
    uint64_t end = (uint64_t)len > UINT64_MAX - off ? UINT64_MAX : off + len;
    bb_status s = bb_book_walk(b, v, off, end, copy_sink, &c);
    *got = c.pos;
    return s;
}

bb_status bb_book_verify(bb_book *b, const bb_vocab *v, char *msg, size_t msgsz) {
#define FAIL(...) do { snprintf(msg, msgsz, __VA_ARGS__); return BB_ERR_CORRUPT; } while (0)
    const bb_book_info *i = &b->info;
    if (i->vocab_required > v->count) FAIL("book needs %u vocabulary entries but library has %u", i->vocab_required, v->count);
    if (i->vocab_gen != v->generation) FAIL("book encoded with vocabulary generation %u, library is at %u", i->vocab_gen, v->generation);
    bb_status s = seek_payload(b, 0);
    if (s) return s;
    b->crc_on = 1; b->run_crc = 0;
    uint8_t tmp[256];
    tok_t t;
    uint64_t cur = 0, words = 0, idb = 0;
    uint32_t tcrc = 0;
    size_t cp = 0;
    for (;;) {
        uint64_t ppos = b->fetched - (b->buf_len - b->buf_pos);
        if (cp < i->cp_count && cur >= b->cp_orig[cp]) {
            if (cur != b->cp_orig[cp] || ppos != b->cp_pay[cp]) FAIL("checkpoint %zu does not match stream position", cp);
            cp++;
        }
        s = next_token(b, v, tmp, &t);
        if (s == BB_ERR_NOTFOUND) break;
        if (s == BB_ERR_CORRUPT) FAIL("undecodable payload near original offset %llu", (unsigned long long)cur);
        if (s) return s;
        if (t.is_word) { words++; idb += (uint64_t)t.width; }
        tcrc = bb_crc32(tcrc, t.data, t.len);
        cur += t.len;
    }
    b->crc_on = 0;
    if (cp != i->cp_count) FAIL("checkpoint table references data past the end of the stream");
    if (b->run_crc != i->payload_crc) FAIL("payload checksum mismatch");
    if (cur != i->orig_size) FAIL("decoded %llu bytes, header says %llu", (unsigned long long)cur, (unsigned long long)i->orig_size);
    if (tcrc != i->orig_crc) FAIL("reconstructed text checksum mismatch");
    if (words != i->word_count || idb != i->id_bytes) FAIL("word statistics mismatch");
    return BB_OK;
#undef FAIL
}
