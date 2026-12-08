#include "bb_library.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---------- paths & small helpers ---------- */
static void vocab_path(const bb_library *L, char *o, size_t n, const char *suffix) { snprintf(o, n, "%s/vocabulary.dat%s", L->root, suffix); }
static void book_path(const bb_library *L, char *o, size_t n, uint32_t id, const char *suffix) { snprintf(o, n, "%s/books/book_%03u.bbk%s", L->root, id, suffix); }
static void fsync_dir(const char *d) { int fd = open(d, O_RDONLY); if (fd >= 0) { fsync(fd); close(fd); } }

/* ---------- commit protocol ----------
 * New/changed files are written as "<name>.new" and fsync'd. Creating COMMIT is the commit
 * point: from then on, recovery rolls every *.new file forward (rename is atomic and the
 * sweep is idempotent). Without COMMIT, leftover *.new files are an abandoned operation
 * and are deleted. Old files stay valid until their individual rename. */
static int sweep_one(const char *dir, int roll, bb_status *st) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e;
    int did = 0;
    while (!did && (e = readdir(d)) != NULL) {
        size_t l = strlen(e->d_name);
        if (l < 5 || strcmp(e->d_name + l - 4, ".new") != 0) continue;
        char from[1100], to[1100];
        snprintf(from, sizeof from, "%s/%s", dir, e->d_name);
        snprintf(to, sizeof to, "%s/%.*s", dir, (int)(l - 4), e->d_name);
        if (roll) { if (rename(from, to) != 0) { *st = BB_ERR_IO; closedir(d); return 0; } }
        else unlink(from);
        did = 1;
    }
    closedir(d);
    return did;
}

static bb_status sweep(const bb_library *L, int roll) {
    char books[600];
    snprintf(books, sizeof books, "%s/books", L->root);
    bb_status st = BB_OK;
    while (sweep_one(L->root, roll, &st)) {}
    while (sweep_one(books, roll, &st)) {}
    fsync_dir(L->root); fsync_dir(books);
    return st;
}

static bb_status recover(const bb_library *L) {
    char m[600];
    snprintf(m, sizeof m, "%s/COMMIT", L->root);
    if (access(m, F_OK) == 0) {
        bb_status s = sweep(L, 1);
        if (s) return s;
        unlink(m);
        fsync_dir(L->root);
        return BB_OK;
    }
    return sweep(L, 0);
}

static bb_status commit(const bb_library *L) {
    char m[600];
    snprintf(m, sizeof m, "%s/COMMIT", L->root);
    int fd = open(m, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return BB_ERR_IO;
    fsync(fd); close(fd);
    fsync_dir(L->root);
    return recover(L);
}

/* ---------- open / close ---------- */
bb_status bb_lib_book_ids(const bb_library *L, uint32_t **ids, size_t *n) {
    char dir[600];
    snprintf(dir, sizeof dir, "%s/books", L->root);
    DIR *d = opendir(dir);
    *ids = NULL; *n = 0;
    if (!d) return errno == ENOENT ? BB_OK : BB_ERR_IO;
    size_t cap = 16;
    uint32_t *a = malloc(cap * sizeof *a);
    if (!a) { closedir(d); return BB_ERR_NOMEM; }
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        unsigned id;
        char back[64];
        if (sscanf(e->d_name, "book_%u.bbk", &id) != 1) continue;
        snprintf(back, sizeof back, "book_%03u.bbk", id);
        if (strcmp(back, e->d_name) != 0) continue;
        if (*n == cap) { cap *= 2; uint32_t *t = realloc(a, cap * sizeof *a); if (!t) { free(a); closedir(d); return BB_ERR_NOMEM; } a = t; }
        a[(*n)++] = id;
    }
    closedir(d);
    for (size_t i = 1; i < *n; i++) { /* insertion sort: libraries are small, order is what matters */
        uint32_t x = a[i]; size_t j = i;
        while (j && a[j - 1] > x) { a[j] = a[j - 1]; j--; }
        a[j] = x;
    }
    *ids = a;
    return BB_OK;
}

static bb_status load_vocab(bb_library *L) {
    char p[640];
    vocab_path(L, p, sizeof p, "");
    struct stat st;
    if (stat(p, &st) == 0) return bb_vocab_load(&L->vocab, p, L->writable);
    uint32_t *ids; size_t n;
    bb_status s = bb_lib_book_ids(L, &ids, &n);
    free(ids);
    if (s) return s;
    if (n) return BB_ERR_CORRUPT; /* books without a vocabulary */
    return bb_vocab_init(&L->vocab, L->writable);
}

bb_status bb_lib_open(bb_library *L, const char *root, unsigned flags) {
    memset(L, 0, sizeof *L);
    L->lock_fd = -1;
    if (strlen(root) >= sizeof L->root) return BB_ERR_ARG;
    strcpy(L->root, root);
    L->writable = (flags & BB_LIB_WRITE) != 0;
    struct stat st;
    char p[640];
    if (stat(root, &st) != 0) {
        if (!(flags & BB_LIB_CREATE)) return BB_ERR_NOTFOUND;
        if (mkdir(root, 0777) != 0 && errno != EEXIST) return BB_ERR_IO;
    }
    if (flags & BB_LIB_CREATE) {
        snprintf(p, sizeof p, "%s/books", root);
        if (mkdir(p, 0777) != 0 && errno != EEXIST) return BB_ERR_IO;
    }
    snprintf(p, sizeof p, "%s/.lock", root);
    L->lock_fd = open(p, O_RDWR | O_CREAT, 0666);
    if (L->lock_fd < 0) return BB_ERR_IO;
    if (flock(L->lock_fd, L->writable ? LOCK_EX : LOCK_SH) != 0) { close(L->lock_fd); L->lock_fd = -1; return BB_ERR_IO; }
    bb_status s = recover(L);
    if (!s) s = load_vocab(L);
    if (s) bb_lib_close(L);
    return s;
}

void bb_lib_close(bb_library *L) {
    bb_vocab_free(&L->vocab);
    if (L->lock_fd >= 0) { flock(L->lock_fd, LOCK_UN); close(L->lock_fd); }
    L->lock_fd = -1;
}

static bb_status reload_vocab(bb_library *L) { bb_vocab_free(&L->vocab); return load_vocab(L); }

/* Discard staged files of a failed operation, unless the commit point was already passed
 * (then the next open rolls the operation forward instead). */
static void abandon(const bb_library *L) {
    char m[600];
    snprintf(m, sizeof m, "%s/COMMIT", L->root);
    if (access(m, F_OK) != 0) sweep(L, 0);
}

/* ---------- import ---------- */
struct sf { uint64_t f; uint32_t lid; };
static int cmp_sf(const void *a, const void *b) {
    const struct sf *x = a, *y = b;
    if (x->f != y->f) return x->f > y->f ? -1 : 1;   /* most frequent first */
    return x->lid < y->lid ? -1 : (x->lid > y->lid); /* ties: first appearance */
}

bb_status bb_lib_import_buffer(bb_library *L, const char *title, const uint8_t *src, size_t n, bb_import_result *r) {
    if (!L->writable) return BB_ERR_ARG;
    if (n == 0) return BB_ERR_EMPTY;
    bb_vocab local;
    bb_status s = bb_vocab_init(&local, 1);
    if (s) return s;
    struct sf *order = NULL;
    uint64_t words = 0;
    uint32_t book_id = 1, *ids = NULL;
    size_t nids = 0;
    bb_book_info info;
    char pb[640], pv[640], safe[256];
    bb_tokenizer tz;
    bb_token tk;

    /* Pass 1: count words. Known words bump the shared frequency; unknown ones are staged. */
    bb_tok_init(&tz, src, n);
    while (bb_tok_next(&tz, &tk)) {
        if (tk.kind != BB_TOK_WORD) continue;
        uint32_t id;
        words++;
        if (bb_vocab_lookup(&L->vocab, tk.data, tk.len, &id)) { L->vocab.freq[id]++; continue; }
        s = bb_vocab_intern(&local, tk.data, tk.len, &id, NULL);
        if (s) goto done;
        local.freq[id]++;
    }
    if ((uint64_t)L->vocab.count + local.count > BB_MAX_IDS) { s = BB_ERR_FULL; goto done; }

    /* New words get the next free ids, most frequent first, so a fresh library puts the
     * commonest words in the 1-byte tier. Existing ids are never touched. */
    if (local.count) {
        order = malloc((size_t)local.count * sizeof *order);
        if (!order) { s = BB_ERR_NOMEM; goto done; }
        for (uint32_t i = 0; i < local.count; i++) { order[i].f = local.freq[i]; order[i].lid = i; }
        qsort(order, local.count, sizeof *order, cmp_sf);
        for (uint32_t i = 0; i < local.count; i++) {
            size_t wl;
            const char *w = bb_vocab_word(&local, order[i].lid, &wl);
            uint32_t gid;
            s = bb_vocab_intern(&L->vocab, (const uint8_t *)w, wl, &gid, NULL);
            if (s) goto done;
            L->vocab.freq[gid] = order[i].f;
        }
    }

    s = bb_lib_book_ids(L, &ids, &nids);
    if (s) goto done;
    if (nids) book_id = ids[nids - 1] + 1;
    size_t k = 0;
    for (; title && title[k] && k < 255; k++) safe[k] = (unsigned char)title[k] < 0x20 ? '?' : title[k];
    safe[k] = '\0';

    book_path(L, pb, sizeof pb, book_id, ".new");
    s = bb_book_encode(pb, book_id, safe, src, n, &L->vocab, BB_DEFAULT_CP_INTERVAL, &info);
    if (s) goto done;
    vocab_path(L, pv, sizeof pv, ".new");
    s = bb_vocab_save(&L->vocab, pv);
    if (s) goto done;
    s = commit(L);
    if (s) goto done;
    if (r) {
        r->book_id = book_id; r->orig_size = n; r->stored_size = info.file_size;
        r->words = words; r->new_words = local.count; r->id_bytes = info.id_bytes;
    }
done:
    if (s) { abandon(L); reload_vocab(L); } /* abandon staged files, drop in-memory changes */
    free(order); free(ids);
    bb_vocab_free(&local);
    return s;
}

bb_status bb_lib_import(bb_library *L, const char *file, bb_import_result *r) {
    uint8_t *buf; size_t n;
    bb_status s = bb_read_file(file, &buf, &n);
    if (s) return s;
    const char *base = strrchr(file, '/');
    s = bb_lib_import_buffer(L, base ? base + 1 : file, buf, n, r);
    free(buf);
    return s;
}

/* ---------- reading ---------- */
bb_status bb_lib_open_book(const bb_library *L, uint32_t id, bb_book *b) {
    char p[640];
    book_path(L, p, sizeof p, id, "");
    return bb_book_open(b, p);
}

bb_status bb_lib_read(const bb_library *L, bb_book *b, uint64_t off, size_t len, uint8_t *out, size_t *got) {
    return bb_book_read_range(b, &L->vocab, off, len, out, got);
}

static int file_sink(const uint8_t *d, size_t n, void *ctx) { return fwrite(d, 1, n, (FILE *)ctx) != n; }
bb_status bb_lib_dump(const bb_library *L, bb_book *b, FILE *out) {
    bb_status s = bb_book_walk(b, &L->vocab, 0, UINT64_MAX, file_sink, out);
    return s ? s : (ferror(out) ? BB_ERR_IO : BB_OK);
}

/* ---------- stats / verify ---------- */
bb_status bb_lib_stats_get(const bb_library *L, bb_lib_stats *st) {
    memset(st, 0, sizeof *st);
    uint32_t *ids; size_t n;
    bb_status s = bb_lib_book_ids(L, &ids, &n);
    if (s) return s;
    for (size_t i = 0; i < n; i++) {
        bb_book b;
        s = bb_lib_open_book(L, ids[i], &b);
        if (s) { free(ids); return s; }
        st->books++;
        st->orig_bytes += b.info.orig_size; st->book_bytes += b.info.file_size;
        st->words += b.info.word_count; st->id_bytes += b.info.id_bytes;
        bb_book_close(&b);
    }
    free(ids);
    struct stat sb;
    char p[640];
    vocab_path(L, p, sizeof p, "");
    if (stat(p, &sb) == 0) st->vocab_bytes = (uint64_t)sb.st_size;
    st->vocab_entries = L->vocab.count;
    for (uint32_t i = 0; i < L->vocab.count; i++) {
        int t = i < BB_ID_TIER1 ? 0 : (i < BB_ID_TIER1 + BB_ID_TIER2 ? 1 : 2);
        st->tier_entries[t]++;
        st->tier_occ[t] += L->vocab.freq[i];
    }
    return BB_OK;
}

bb_status bb_lib_verify(const bb_library *L, FILE *rep, unsigned *failures) {
    uint32_t *ids; size_t n;
    *failures = 0;
    bb_status s = bb_lib_book_ids(L, &ids, &n);
    if (s) return s;
    fprintf(rep, "vocabulary: %u entries, generation %u, checksum OK\n", L->vocab.count, L->vocab.generation);
    for (size_t i = 0; i < n; i++) {
        bb_book b;
        char msg[200] = "";
        bb_status r = bb_lib_open_book(L, ids[i], &b);
        if (r == BB_OK) {
            r = bb_book_verify(&b, &L->vocab, msg, sizeof msg);
            bb_book_close(&b);
        }
        if (r == BB_OK) fprintf(rep, "book %03u: OK\n", ids[i]);
        else { (*failures)++; fprintf(rep, "book %03u: FAILED - %s%s%s\n", ids[i], bb_strerror(r), msg[0] ? ": " : "", msg); }
    }
    free(ids);
    return *failures ? BB_ERR_CORRUPT : BB_OK;
}

/* ---------- reindex ----------
 * Explicit, all-or-nothing re-ranking of ids by library-wide frequency. Every book is
 * decoded with the old vocabulary, checked against its stored CRC, re-encoded against the
 * new one and staged as .new; only then does the commit marker make the switch. */
typedef struct { uint8_t *buf; size_t pos; } mem_ctx;
static int mem_sink(const uint8_t *d, size_t n, void *ctx) { mem_ctx *m = ctx; memcpy(m->buf + m->pos, d, n); m->pos += n; return 0; }

bb_status bb_lib_reindex(bb_library *L, bb_reindex_result *r) {
    if (!L->writable) return BB_ERR_ARG;
    memset(r, 0, sizeof *r);
    uint32_t *ids = NULL; size_t nids;
    bb_status s = bb_lib_book_ids(L, &ids, &nids);
    if (s) return s;
    struct sf *order = malloc(((size_t)L->vocab.count + 1) * sizeof *order);
    bb_vocab nv;
    bb_vocab_init(&nv, 1);
    if (!order) { free(ids); bb_vocab_free(&nv); return BB_ERR_NOMEM; }
    for (uint32_t i = 0; i < L->vocab.count; i++) { order[i].f = L->vocab.freq[i]; order[i].lid = i; }
    qsort(order, L->vocab.count, sizeof *order, cmp_sf);
    for (uint32_t i = 0; i < L->vocab.count && !s; i++) {
        size_t wl; uint32_t gid;
        const char *w = bb_vocab_word(&L->vocab, order[i].lid, &wl);
        s = bb_vocab_intern(&nv, (const uint8_t *)w, wl, &gid, NULL);
        if (!s) nv.freq[gid] = order[i].f;
    }
    nv.generation = L->vocab.generation + 1;
    for (size_t i = 0; i < nids && !s; i++) {
        bb_book b;
        s = bb_lib_open_book(L, ids[i], &b);
        if (s) break;
        uint8_t *text = malloc(b.info.orig_size ? (size_t)b.info.orig_size : 1);
        if (!text) { bb_book_close(&b); s = BB_ERR_NOMEM; break; }
        mem_ctx m = {text, 0};
        s = bb_book_walk(&b, &L->vocab, 0, UINT64_MAX, mem_sink, &m);
        if (!s && (m.pos != b.info.orig_size || bb_crc32(0, text, m.pos) != b.info.orig_crc)) s = BB_ERR_CORRUPT;
        if (!s) {
            char p[640];
            bb_book_info ni;
            book_path(L, p, sizeof p, ids[i], ".new");
            s = bb_book_encode(p, ids[i], b.info.title, text, m.pos, &nv, b.info.cp_interval, &ni);
            r->books++; r->words += ni.word_count; r->before_bytes += b.info.id_bytes; r->after_bytes += ni.id_bytes;
        }
        free(text);
        bb_book_close(&b);
    }
    if (!s) {
        char pv[640];
        vocab_path(L, pv, sizeof pv, ".new");
        s = bb_vocab_save(&nv, pv);
    }
    if (!s) s = commit(L);
    if (s) { abandon(L); bb_vocab_free(&nv); }
    else { bb_vocab_free(&L->vocab); L->vocab = nv; }
    free(order); free(ids);
    return s;
}
