/* Unit + integration tests. Build: make build/test_main && ./build/test_main */
#include "bb_library.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int checks, failures;
#define CHECK(c) do { checks++; if (!(c)) { failures++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static uint32_t rng_state = 12345;
static uint32_t rnd(void) { rng_state ^= rng_state << 13; rng_state ^= rng_state >> 17; rng_state ^= rng_state << 5; return rng_state; }

/* ---- 1-6: trie and vocabulary ---- */
static void test_trie_vocab(void) {
    bb_vocab v;
    CHECK(bb_vocab_init(&v, 1) == BB_OK);
    uint32_t id; int isnew;
    CHECK(bb_vocab_intern(&v, (const uint8_t *)"the", 3, &id, &isnew) == BB_OK && id == 0 && isnew);
    CHECK(bb_vocab_intern(&v, (const uint8_t *)"The", 3, &id, &isnew) == BB_OK && id == 1 && isnew); /* case-sensitive */
    CHECK(bb_vocab_intern(&v, (const uint8_t *)"the", 3, &id, &isnew) == BB_OK && id == 0 && !isnew); /* duplicate */
    CHECK(bb_vocab_intern(&v, (const uint8_t *)"th", 2, &id, &isnew) == BB_OK && id == 2 && isnew);   /* prefix of existing */
    CHECK(bb_vocab_intern(&v, (const uint8_t *)"them", 4, &id, &isnew) == BB_OK && id == 3);
    CHECK(bb_vocab_lookup(&v, (const uint8_t *)"th", 2, &id) && id == 2);
    CHECK(!bb_vocab_lookup(&v, (const uint8_t *)"t", 1, &id));    /* interior node is not a word */
    CHECK(!bb_vocab_lookup(&v, (const uint8_t *)"theme", 5, &id));
    size_t len; const char *w = bb_vocab_word(&v, 3, &len);
    CHECK(w && len == 4 && memcmp(w, "them", 4) == 0);
    CHECK(bb_vocab_word(&v, 99, &len) == NULL);
    CHECK(bb_vocab_intern(&v, (const uint8_t *)"", 0, &id, &isnew) == BB_ERR_ARG);
    for (uint32_t i = 0; i < 5000; i++) { char b[16]; int n = snprintf(b, sizeof b, "w%u", i); bb_vocab_intern(&v, (const uint8_t *)b, (size_t)n, &id, &isnew); }
    CHECK(v.count == 5004);
    for (uint32_t i = 0; i < 5000; i += 97) { char b[16]; int n = snprintf(b, sizeof b, "w%u", i); CHECK(bb_vocab_lookup(&v, (const uint8_t *)b, (size_t)n, &id) && id == i + 4); }
    v.freq[0] = 42; v.generation = 7;
    CHECK(bb_vocab_save(&v, "/tmp/bb_test_vocab.dat") == BB_OK);
    bb_vocab r;
    CHECK(bb_vocab_load(&r, "/tmp/bb_test_vocab.dat", 1) == BB_OK);
    CHECK(r.count == v.count && r.generation == 7 && r.freq[0] == 42);
    CHECK(bb_vocab_lookup(&r, (const uint8_t *)"w4999", 5, &id) && id == 5003);
    bb_vocab_free(&r);
    CHECK(bb_vocab_load(&r, "/tmp/bb_test_vocab.dat", 0) == BB_OK && !r.has_trie && r.count == v.count);
    bb_vocab_free(&r);
    /* corruption is detected */
    FILE *f = fopen("/tmp/bb_test_vocab.dat", "r+b");
    fseek(f, 40, SEEK_SET); int c = fgetc(f); fseek(f, 40, SEEK_SET); fputc(c ^ 0x55, f); fclose(f);
    CHECK(bb_vocab_load(&r, "/tmp/bb_test_vocab.dat", 1) == BB_ERR_CORRUPT);
    CHECK(bb_vocab_load(&r, "/tmp/bb_does_not_exist", 1) == BB_ERR_NOTFOUND);
    unlink("/tmp/bb_test_vocab.dat");
    bb_vocab_free(&v);
}

/* ---- 4-7: identifier codec at every width boundary ---- */
static void test_codec(void) {
    static const uint32_t edge[] = {0, 1, 127, 128, 129, 16511, 16512, 16513, 70000, BB_MAX_IDS - 1};
    static const int width[] = {1, 1, 1, 2, 2, 2, 3, 3, 3, 3};
    for (size_t i = 0; i < sizeof edge / sizeof *edge; i++) {
        uint8_t b[3]; uint32_t id; int w;
        CHECK(bb_id_encode(edge[i], b) == width[i]);
        CHECK(bb_id_decode(b, 3, &id, &w) == BB_OK && id == edge[i] && w == width[i]);
        CHECK(bb_id_decode(b, (size_t)width[i], &id, &w) == BB_OK);                 /* exact-length buffer */
        if (width[i] > 1) CHECK(bb_id_decode(b, (size_t)width[i] - 1, &id, &w) != BB_OK); /* truncated */
        CHECK(b[0] < 0xE0);                                                         /* never collides with control codes */
    }
    CHECK(bb_id_width(BB_MAX_IDS) == 0);
    uint8_t b[3];
    CHECK(bb_id_encode(BB_MAX_IDS, b) == 0);
    const uint8_t ctl[] = {0xE0, 0xE1, 0xE4, 0xFF};
    uint32_t id;
    for (size_t i = 0; i < sizeof ctl; i++) CHECK(bb_id_decode(&ctl[i], 1, &id, NULL) != BB_OK);
    for (uint32_t i = 0; i < BB_MAX_IDS; i++) { /* exhaustive: encode/decode is a bijection with the right widths */
        int w = bb_id_encode(i, b);
        uint32_t d; int w2;
        if (bb_id_decode(b, 3, &d, &w2) != BB_OK || d != i || w2 != w) { CHECK(0); break; }
    }
}

/* ---- 11-13: tokenizer is lossless on arbitrary bytes ---- */
static void test_tokenizer(void) {
    static const char *cases[] = {"", "a", " ", "Hello, world!\n\nThis is a new paragraph.", "don't stop\xe2\x80\x99s \xe2\x80\x9cquoted\xe2\x80\x9d",
                                  "tabs\tand\r\nCRLF\r\n", "\x01\x02\xff\xfe", "'tis 'quoted' x'y z' 'x", "caf\xc3\xa9 na\xc3\xafve", "\xe2\x80"};
    for (size_t c = 0; c < sizeof cases / sizeof *cases; c++) {
        bb_tokenizer t; bb_token k; size_t pos = 0, n = strlen(cases[c]);
        bb_tok_init(&t, (const uint8_t *)cases[c], n);
        while (bb_tok_next(&t, &k)) { CHECK(k.data == (const uint8_t *)cases[c] + pos && k.len > 0 && k.len <= (k.kind == BB_TOK_WORD ? 255u : n)); pos += k.len; }
        CHECK(pos == n);
    }
    bb_tokenizer t; bb_token k;
    bb_tok_init(&t, (const uint8_t *)"don't Don't", 11);
    CHECK(bb_tok_next(&t, &k) && k.len == 5 && k.kind == BB_TOK_WORD);
    bb_tok_next(&t, &k); bb_tok_next(&t, &k);
    CHECK(k.len == 5 && memcmp(k.data, "Don't", 5) == 0); /* capitalisation survives */
    for (int round = 0; round < 3000; round++) { /* fuzz: partition property */
        size_t n = rnd() % 600; uint8_t *b = malloc(n + 1);
        for (size_t i = 0; i < n; i++) { uint32_t r = rnd() % 10; b[i] = r < 5 ? (uint8_t)('a' + rnd() % 26) : r < 7 ? ' ' : r < 8 ? 0xE2 : r < 9 ? 0x80 + (uint8_t)(rnd() % 32) : (uint8_t)rnd(); }
        size_t pos = 0; bb_tok_init(&t, b, n);
        while (bb_tok_next(&t, &k)) { if (k.data != b + pos || k.len == 0) { CHECK(0); break; } pos += k.len; }
        CHECK(pos == n);
        free(b);
    }
}

/* ---- synthetic book text with a Zipf-like word distribution ---- */
static void make_word(uint32_t idx, char *out) {
    size_t n = 0; out[n++] = (char)('a' + idx % 26);
    for (idx /= 26; idx; idx /= 26) out[n++] = (char)('a' + idx % 26);
    out[n] = (char)('a' + n % 7); n++; out[n] = 0;
}
static uint8_t *gen_text(size_t words, uint32_t seed, size_t *outlen, uint32_t wordlist) {
    rng_state = seed;
    size_t cap = words * 16 + 64, n = 0;
    uint8_t *b = malloc(cap);
    for (size_t i = 0; i < words; i++) {
        double u = (double)(rnd() % 100000) / 100000.0;
        uint32_t idx = (uint32_t)(u * u * u * wordlist);
        char w[32]; make_word(idx, w);
        if (rnd() % 12 == 0) w[0] = (char)(w[0] - 32);
        n += (size_t)snprintf((char *)b + n, 32, "%s", w);
        uint32_t r = rnd() % 40;
        const char *sep = r < 24 ? " " : r < 28 ? ", " : r < 31 ? ". " : r < 33 ? "\n" : r < 34 ? "\n\n" : r < 35 ? "\r\n" : r < 36 ? "\xe2\x80\x94" : r < 37 ? "\t" : r < 38 ? " \xe2\x80\x9c" : "  ";
        memcpy(b + n, sep, strlen(sep)); n += strlen(sep);
    }
    *outlen = n;
    return b;
}

static int read_all_equal(bb_library *L, uint32_t id, const uint8_t *orig, size_t n) {
    bb_book b;
    if (bb_lib_open_book(L, id, &b) != BB_OK) return 0;
    uint8_t *out = malloc(n + 16);
    size_t got = 0;
    bb_status s = bb_lib_read(L, &b, 0, n + 16, out, &got);
    int ok = s == BB_OK && got == n && memcmp(out, orig, n) == 0;
    free(out); bb_book_close(&b);
    return ok;
}

static void test_library(void) {
    char dir[] = "/tmp/biblios_test_XXXXXX", root[600], cmd[1500];
    CHECK(mkdtemp(dir) != NULL);
    snprintf(root, sizeof root, "%s/lib", dir);
    size_t na, nb, nc;
    uint8_t *A = gen_text(30000, 1, &na, 3000), *B = gen_text(20000, 2, &nb, 3000), *C = gen_text(8000, 3, &nc, 9000);
    bb_library L;
    bb_import_result r1, r2, r3;
    CHECK(bb_lib_open(&L, root, 0) == BB_ERR_NOTFOUND);
    CHECK(bb_lib_open(&L, root, BB_LIB_CREATE | BB_LIB_WRITE) == BB_OK);
    CHECK(bb_lib_import_buffer(&L, "empty", (const uint8_t *)"", 0, &r1) == BB_ERR_EMPTY);
    CHECK(bb_lib_import_buffer(&L, "A", A, na, &r1) == BB_OK && r1.book_id == 1);

    /* ids follow first-import frequency order; hot words land in the 1-byte tier */
    int sorted = 1;
    for (uint32_t i = 1; i < L.vocab.count; i++) if (L.vocab.freq[i] > L.vocab.freq[i - 1]) sorted = 0;
    CHECK(sorted);
    CHECK(L.vocab.count > 128);
    CHECK(r1.id_bytes < r1.words * 2); /* average width well under 2 bytes */
    uint32_t snapshot = L.vocab.count;
    char (*saved)[40] = malloc(snapshot * sizeof *saved);
    for (uint32_t i = 0; i < snapshot; i++) { size_t l; const char *w = bb_vocab_word(&L.vocab, i, &l); memcpy(saved[i], w, l + 1); }

    CHECK(bb_lib_import_buffer(&L, "B", B, nb, &r2) == BB_OK && r2.book_id == 2);
    CHECK(bb_lib_import_buffer(&L, "C", C, nc, &r3) == BB_OK && r3.book_id == 3);
    CHECK(r2.new_words < r2.words / 4);  /* vocabulary was shared, not duplicated */
    for (uint32_t i = 0; i < snapshot; i++) { /* identifier stability across later imports */
        uint32_t id; CHECK(bb_vocab_lookup(&L.vocab, (const uint8_t *)saved[i], strlen(saved[i]), &id) && id == i);
    }
    free(saved);
    CHECK(read_all_equal(&L, 1, A, na) && read_all_equal(&L, 2, B, nb) && read_all_equal(&L, 3, C, nc)); /* byte-for-byte */
    bb_lib_close(&L);

    /* restart: reopen read-only (no trie), verify, random partial reads */
    CHECK(bb_lib_open(&L, root, 0) == BB_OK && !L.vocab.has_trie);
    unsigned bad; FILE *rep = tmpfile();
    CHECK(bb_lib_verify(&L, rep, &bad) == BB_OK && bad == 0);
    fclose(rep);
    CHECK(read_all_equal(&L, 1, A, na));
    bb_book b; CHECK(bb_lib_open_book(&L, 1, &b) == BB_OK);
    uint8_t buf[9000];
    for (int i = 0; i < 2000; i++) {
        uint64_t off = rnd() % (na + 100); size_t len = rnd() % sizeof buf, got = 99999;
        CHECK(bb_lib_read(&L, &b, off, len, buf, &got) == BB_OK);
        size_t want = off >= na ? 0 : (len < na - off ? len : na - off);
        CHECK(got == want && (want == 0 || memcmp(buf, A + off, want) == 0));
    }
    bb_book_close(&b);
    bb_lib_close(&L);

    /* abandoned import: stray .new files are discarded, library untouched */
    snprintf(cmd, sizeof cmd, "%s/books/book_004.bbk.new", root);
    FILE *f = fopen(cmd, "wb"); fputs("junk", f); fclose(f);
    snprintf(cmd, sizeof cmd, "%s/vocabulary.dat.new", root);
    f = fopen(cmd, "wb"); fputs("junk", f); fclose(f);
    CHECK(bb_lib_open(&L, root, BB_LIB_WRITE) == BB_OK);
    snprintf(cmd, sizeof cmd, "%s/books/book_004.bbk.new", root);
    CHECK(access(cmd, F_OK) != 0);
    CHECK(read_all_equal(&L, 2, B, nb));

    /* interrupted commit (marker present): staged files are rolled forward on next open */
    {
        char pv[700], pn[700];
        bb_vocab_save(&L.vocab, "/tmp/bb_staged_vocab");
        snprintf(pv, sizeof pv, "%s/vocabulary.dat.new", root);
        snprintf(cmd, sizeof cmd, "cp /tmp/bb_staged_vocab %s && touch %s/COMMIT", pv, root);
        CHECK(system(cmd) == 0);
        bb_lib_close(&L);
        CHECK(bb_lib_open(&L, root, 0) == BB_OK);
        snprintf(pn, sizeof pn, "%s/COMMIT", root);
        CHECK(access(pn, F_OK) != 0 && access(pv, F_OK) != 0);
        unlink("/tmp/bb_staged_vocab");
        bb_lib_close(&L);
        CHECK(bb_lib_open(&L, root, BB_LIB_WRITE) == BB_OK);
    }

    /* reindex: explicit, all-or-nothing; text identical afterwards, ids no worse */
    bb_reindex_result rr;
    CHECK(bb_lib_reindex(&L, &rr) == BB_OK && rr.books == 3 && rr.after_bytes <= rr.before_bytes);
    CHECK(read_all_equal(&L, 1, A, na) && read_all_equal(&L, 2, B, nb) && read_all_equal(&L, 3, C, nc));
    sorted = 1;
    for (uint32_t i = 1; i < L.vocab.count; i++) if (L.vocab.freq[i] > L.vocab.freq[i - 1]) sorted = 0;
    CHECK(sorted && L.vocab.generation == 2);
    bb_lib_close(&L);
    CHECK(bb_lib_open(&L, root, 0) == BB_OK);
    rep = tmpfile(); CHECK(bb_lib_verify(&L, rep, &bad) == BB_OK && bad == 0); fclose(rep);
    bb_lib_close(&L);

    /* corruption in a payload byte is caught by verify (and the other books stay fine) */
    snprintf(cmd, sizeof cmd, "%s/books/book_002.bbk", root);
    f = fopen(cmd, "r+b"); fseek(f, 200, SEEK_SET); int ch = fgetc(f); fseek(f, 200, SEEK_SET); fputc(ch ^ 0x10, f); fclose(f);
    CHECK(bb_lib_open(&L, root, 0) == BB_OK);
    rep = tmpfile(); CHECK(bb_lib_verify(&L, rep, &bad) == BB_ERR_CORRUPT && bad == 1); fclose(rep);
    CHECK(read_all_equal(&L, 1, A, na));
    bb_lib_close(&L);
    /* truncated book file is rejected on open */
    snprintf(cmd, sizeof cmd, "truncate -s -7 %s/books/book_003.bbk", root);
    CHECK(system(cmd) == 0);
    CHECK(bb_lib_open(&L, root, 0) == BB_OK);
    CHECK(bb_lib_open_book(&L, 3, &b) == BB_ERR_CORRUPT);
    bb_lib_close(&L);
    /* books without a vocabulary are inconsistent */
    snprintf(cmd, sizeof cmd, "rm %s/vocabulary.dat", root); CHECK(system(cmd) == 0);
    CHECK(bb_lib_open(&L, root, 0) == BB_ERR_CORRUPT);

    snprintf(cmd, sizeof cmd, "rm -rf %s", dir); CHECK(system(cmd) == 0);
    free(A); free(B); free(C);
}

/* Binary-ish and boundary inputs round-trip too (NULs, control bytes, 300-char words, huge separator runs). */
static void test_edge_inputs(void) {
    char dir[] = "/tmp/biblios_edge_XXXXXX", root[600], cmd[1500];
    CHECK(mkdtemp(dir) != NULL);
    snprintf(root, sizeof root, "%s/lib", dir);
    bb_library L;
    CHECK(bb_lib_open(&L, root, BB_LIB_CREATE | BB_LIB_WRITE) == BB_OK);
    size_t n = 0, cap = 20000;
    uint8_t *b = malloc(cap);
    for (int i = 0; i < 300; i++) b[n++] = 'x';                       /* word longer than 255 */
    for (int i = 0; i < 2000; i++) b[n++] = ' ';                      /* long separator run */
    for (int i = 0; i < 700; i++) b[n++] = (uint8_t)(i % 7 ? '.' : '\n');
    b[n++] = 0; b[n++] = 1; b[n++] = 0xFF; b[n++] = '\r'; b[n++] = 'a'; b[n++] = '\r'; b[n++] = '\n'; b[n++] = '\r';
    for (int i = 0; i < 5000; i++) b[n++] = (uint8_t)rnd();           /* random bytes */
    bb_import_result r;
    CHECK(bb_lib_import_buffer(&L, "edge\x1b[31m", b, n, &r) == BB_OK);
    CHECK(read_all_equal(&L, r.book_id, b, n));
    bb_book bk; CHECK(bb_lib_open_book(&L, 1, &bk) == BB_OK);
    CHECK(strchr(bk.info.title, 0x1b) == NULL); /* control characters are stripped from titles */
    bb_book_close(&bk);
    bb_lib_close(&L);
    free(b);
    snprintf(cmd, sizeof cmd, "rm -rf %s", dir); CHECK(system(cmd) == 0);
}

int main(void) {
    test_trie_vocab();
    test_codec();
    test_tokenizer();
    test_library();
    test_edge_inputs();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
