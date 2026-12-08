#include "bb_library.h"
#include "bb_reader.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/resource.h>

static void usage(void) {
    fputs("Biblios - compact book storage with a shared vocabulary\n\n"
          "usage: biblios [-L <library dir>] <command> [args]      (default dir: $BIBLIOS_LIB or ./library)\n\n"
          "  import <file>...          add text files to the library\n"
          "  list                      list books\n"
          "  info <id>                 show a book's storage details\n"
          "  read <id>                 interactive terminal reader\n"
          "  cat <id>                  write the reconstructed text to stdout (pipe it to less)\n"
          "  range <id> <off> <len>    write original bytes [off, off+len) to stdout\n"
          "  stats                     vocabulary and total-footprint statistics\n"
          "  verify                    full integrity check of vocabulary and every book\n"
          "  reindex                   re-rank ids by library-wide frequency (rewrites all books atomically)\n"
          "  bench <id> [n]            partial-read latency and peak memory\n", stderr);
}

static const char *human(uint64_t b, char *buf) {
    if (b < 1024) snprintf(buf, 32, "%llu B", (unsigned long long)b);
    else if (b < 1048576) snprintf(buf, 32, "%.1f KiB", (double)b / 1024.0);
    else snprintf(buf, 32, "%.2f MiB", (double)b / 1048576.0);
    return buf;
}
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec * 1e-9; }
static int fail(const char *what, bb_status s) { fprintf(stderr, "biblios: %s: %s\n", what, bb_strerror(s)); return 1; }
static int parse_id(const char *a, uint32_t *id) { char *e; unsigned long v = strtoul(a, &e, 10); if (*a == '\0' || *e || v == 0 || v > 0xFFFFFFFEul) return 0; *id = (uint32_t)v; return 1; }

static int cmd_list(bb_library *L) {
    uint32_t *ids; size_t n;
    bb_status s = bb_lib_book_ids(L, &ids, &n);
    if (s) return fail("list", s);
    if (!n) puts("(library is empty - use: biblios import <file>)");
    else printf("%4s  %12s  %12s  %6s  %s\n", "ID", "ORIGINAL", "STORED", "RATIO", "TITLE");
    for (size_t i = 0; i < n; i++) {
        bb_book b;
        char a[32], c[32];
        s = bb_lib_open_book(L, ids[i], &b);
        if (s) { printf("%4u  <unreadable: %s>\n", ids[i], bb_strerror(s)); continue; }
        printf("%4u  %12s  %12s  %5.1f%%  %s\n", ids[i], human(b.info.orig_size, a), human(b.info.file_size, c),
               b.info.orig_size ? 100.0 * (double)b.info.file_size / (double)b.info.orig_size : 0.0, b.info.title);
        bb_book_close(&b);
    }
    free(ids);
    return 0;
}

static int cmd_info(bb_library *L, uint32_t id) {
    bb_book b;
    bb_status s = bb_lib_open_book(L, id, &b);
    if (s) return fail("info", s);
    const bb_book_info *i = &b.info;
    printf("Book %u: %s\n", id, i->title);
    printf("  original size      %llu bytes\n  stored file        %llu bytes (%.1f%% of original; vocabulary not included)\n",
           (unsigned long long)i->orig_size, (unsigned long long)i->file_size, i->orig_size ? 100.0 * (double)i->file_size / (double)i->orig_size : 0.0);
    printf("  word tokens        %llu\n  avg id width       %.3f bytes\n  payload            %llu bytes\n",
           (unsigned long long)i->word_count, i->word_count ? (double)i->id_bytes / (double)i->word_count : 0.0, (unsigned long long)i->payload_size);
    printf("  checkpoints        %u (every ~%u original bytes, %u bytes of table)\n", i->cp_count, i->cp_interval, i->cp_count * 16);
    printf("  vocabulary         generation %u, needs %u entries\n  crc32(original)    %08x\n", i->vocab_gen, i->vocab_required, i->orig_crc);
    bb_book_close(&b);
    return 0;
}

static int cmd_stats(bb_library *L) {
    bb_lib_stats st;
    bb_status s = bb_lib_stats_get(L, &st);
    if (s) return fail("stats", s);
    char a[32], b[32], c[32], d[32];
    uint64_t total = st.book_bytes + st.vocab_bytes;
    puts("Library statistics");
    printf("  books                    %u\n  vocabulary entries       %u  (1-byte: %u, 2-byte: %u, 3-byte: %u)\n",
           st.books, st.vocab_entries, st.tier_entries[0], st.tier_entries[1], st.tier_entries[2]);
    printf("  word occurrences         %llu\n  average id width         %.3f bytes\n", (unsigned long long)st.words, st.words ? (double)st.id_bytes / (double)st.words : 0.0);
    if (st.words) {
        uint64_t occ = st.tier_occ[0] + st.tier_occ[1] + st.tier_occ[2];
        printf("  occurrences by tier      1-byte %.1f%%, 2-byte %.1f%%, 3-byte %.1f%%\n",
               100.0 * (double)st.tier_occ[0] / (double)occ, 100.0 * (double)st.tier_occ[1] / (double)occ, 100.0 * (double)st.tier_occ[2] / (double)occ);
    }
    printf("  original text            %s\n  compressed books         %s\n  shared vocabulary        %s\n  TOTAL footprint          %s  (%.1f%% of original)\n",
           human(st.orig_bytes, a), human(st.book_bytes, b), human(st.vocab_bytes, c), human(total, d),
           st.orig_bytes ? 100.0 * (double)total / (double)st.orig_bytes : 0.0);
    return 0;
}

static int sink_stdout(const uint8_t *d, size_t n, void *ctx) { (void)ctx; return fwrite(d, 1, n, stdout) != n; }

static int cmd_bench(bb_library *L, uint32_t id, int n) {
    bb_book b;
    bb_status s = bb_lib_open_book(L, id, &b);
    if (s) return fail("bench", s);
    uint64_t size = b.info.orig_size, x = 88172645463325252ull;
    uint8_t buf[2048];
    double total = 0, worst = 0;
    for (int i = 0; i < n && size; i++) {
        x ^= x << 13; x ^= x >> 7; x ^= x << 17;
        size_t got;
        double t0 = now();
        s = bb_lib_read(L, &b, x % size, sizeof buf, buf, &got);
        double dt = now() - t0;
        if (s) { bb_book_close(&b); return fail("bench", s); }
        total += dt; if (dt > worst) worst = dt;
    }
    struct rusage ru;
    getrusage(RUSAGE_SELF, &ru);
    printf("%d random reads of 2 KiB from book %u (%llu bytes): avg %.1f us, worst %.1f us\n", n, id, (unsigned long long)size, total / n * 1e6, worst * 1e6);
    printf("peak resident memory of this process: %ld KiB (includes the loaded vocabulary)\n", ru.ru_maxrss);
    bb_book_close(&b);
    return 0;
}

int main(int argc, char **argv) {
    const char *root = getenv("BIBLIOS_LIB");
    if (!root) root = "library";
    int i = 1;
    if (i + 1 < argc && strcmp(argv[i], "-L") == 0) { root = argv[i + 1]; i += 2; }
    if (i >= argc) { usage(); return 2; }
    const char *cmd = argv[i++];
    int nargs = argc - i;
    uint32_t id = 0;
    bb_library L;
    bb_status s;
    int rc = 0;

    if (strcmp(cmd, "import") == 0) {
        if (nargs < 1) { usage(); return 2; }
        s = bb_lib_open(&L, root, BB_LIB_CREATE | BB_LIB_WRITE);
        if (s) return fail("open library", s);
        for (; i < argc; i++) {
            bb_import_result r;
            char a[32], b[32];
            double t0 = now();
            s = bb_lib_import(&L, argv[i], &r);
            if (s) { fprintf(stderr, "biblios: import %s: %s\n", argv[i], bb_strerror(s)); rc = 1; continue; }
            printf("imported %s as book %u in %.2fs: %llu words (%llu new), %s -> %s, avg id width %.2f bytes\n", argv[i], r.book_id, now() - t0,
                   (unsigned long long)r.words, (unsigned long long)r.new_words, human(r.orig_size, a), human(r.stored_size, b),
                   r.words ? (double)r.id_bytes / (double)r.words : 0.0);
        }
        bb_lib_close(&L);
        return rc;
    }
    if (strcmp(cmd, "reindex") == 0) {
        s = bb_lib_open(&L, root, BB_LIB_WRITE);
        if (s) return fail("open library", s);
        bb_reindex_result r;
        double t0 = now();
        s = bb_lib_reindex(&L, &r);
        if (s) rc = fail("reindex (library unchanged)", s);
        else printf("reindexed %u book(s) in %.2fs: id bytes %llu -> %llu (avg width %.3f -> %.3f)\n", r.books, now() - t0,
                    (unsigned long long)r.before_bytes, (unsigned long long)r.after_bytes,
                    r.words ? (double)r.before_bytes / (double)r.words : 0.0, r.words ? (double)r.after_bytes / (double)r.words : 0.0);
        bb_lib_close(&L);
        return rc;
    }

    int needs_id = !strcmp(cmd, "info") || !strcmp(cmd, "read") || !strcmp(cmd, "cat") || !strcmp(cmd, "range") || !strcmp(cmd, "bench");
    if (!needs_id && strcmp(cmd, "list") && strcmp(cmd, "stats") && strcmp(cmd, "verify")) { usage(); return 2; }
    if (needs_id) {
        if (nargs < 1 || !parse_id(argv[i], &id)) { usage(); return 2; }
        i++;
    }
    s = bb_lib_open(&L, root, 0);
    if (s) return fail("open library", s);

    if (!strcmp(cmd, "list")) rc = cmd_list(&L);
    else if (!strcmp(cmd, "stats")) rc = cmd_stats(&L);
    else if (!strcmp(cmd, "info")) rc = cmd_info(&L, id);
    else if (!strcmp(cmd, "verify")) {
        unsigned bad;
        s = bb_lib_verify(&L, stdout, &bad);
        if (s) { printf("%u problem(s) found\n", bad); rc = 1; } else puts("library is consistent");
    } else if (!strcmp(cmd, "read")) rc = bb_reader_run(&L, id, stdin, stdout);
    else if (!strcmp(cmd, "bench")) rc = cmd_bench(&L, id, nargs > 1 ? atoi(argv[i]) : 1000);
    else { /* cat, range */
        bb_book b;
        s = bb_lib_open_book(&L, id, &b);
        if (s) rc = fail("open book", s);
        else {
            if (!strcmp(cmd, "cat")) s = bb_lib_dump(&L, &b, stdout);
            else {
                if (nargs < 3) { usage(); rc = 2; }
                else s = bb_book_walk(&b, &L.vocab, strtoull(argv[i], NULL, 10), strtoull(argv[i], NULL, 10) + strtoull(argv[i + 1], NULL, 10), sink_stdout, NULL);
            }
            if (s) rc = fail("read", s);
            bb_book_close(&b);
        }
    }
    bb_lib_close(&L);
    return rc;
}
