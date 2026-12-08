#include "bb_reader.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define WIN 65536u

typedef struct {
    bb_library *lib;
    bb_book book;
    size_t width, height;
    uint64_t *hist;
    size_t nhist, caphist;
    uint8_t *win;
    FILE *out;
} rd_t;

/* Split off one display line: ends at '\n', or word-wraps at `width` characters. */
static void take_line(const uint8_t *b, size_t n, size_t width, size_t *line_len, size_t *consumed) {
    size_t i = 0, chars = 0, last_space = (size_t)-1;
    while (i < n) {
        uint8_t c = b[i];
        if (c == '\n') { *line_len = i; *consumed = i + 1; return; }
        if ((c & 0xC0) != 0x80) { /* count UTF-8 characters, not bytes */
            if (chars == width) {
                if (c == ' ') { *line_len = i; *consumed = i + 1; return; }
                if (last_space != (size_t)-1) { *line_len = last_space; *consumed = last_space + 1; return; }
                *line_len = i; *consumed = i; return;
            }
            chars++;
        }
        if (c == ' ') last_space = i;
        i++;
    }
    *line_len = n; *consumed = n;
}

static void put_safe(FILE *out, const uint8_t *p, size_t n) { /* never forward terminal escapes from book text */
    while (n && p[n - 1] == '\r') n--;
    for (size_t i = 0; i < n; i++) fputc((p[i] < 0x20 && p[i] != '\t') || p[i] == 0x7F ? '.' : p[i], out);
}

static bb_status fetch(rd_t *r, uint64_t off, size_t len, size_t *got) { return bb_lib_read(r->lib, &r->book, off, len, r->win, got); }

static bb_status show_page(rd_t *r, uint64_t pos, uint64_t *consumed) {
    size_t got;
    bb_status s = fetch(r, pos, WIN, &got);
    if (s) return s;
    size_t off = 0;
    for (size_t rows = 0; rows < r->height && off < got; rows++) {
        size_t ll, cs;
        take_line(r->win + off, got - off, r->width, &ll, &cs);
        put_safe(r->out, r->win + off, ll);
        fputc('\n', r->out);
        off += cs;
    }
    *consumed = off;
    return BB_OK;
}

static bb_status line_start(rd_t *r, uint64_t off, uint64_t *start) { /* back up to the start of the line holding `off` */
    uint64_t from = off > 2048 ? off - 2048 : 0;
    size_t got;
    bb_status s = fetch(r, from, (size_t)(off - from), &got);
    if (s) return s;
    *start = from;
    for (size_t i = got; i > 0; i--)
        if (r->win[i - 1] == '\n') { *start = from + i; break; }
    return BB_OK;
}

static int ci_match(const uint8_t *a, const char *p, size_t m) {
    for (size_t i = 0; i < m; i++) if (tolower(a[i]) != tolower((unsigned char)p[i])) return 0;
    return 1;
}

static bb_status search(rd_t *r, uint64_t from, const char *pat, int *found, uint64_t *at) {
    size_t m = strlen(pat);
    uint64_t size = r->book.info.orig_size, pos = from;
    *found = 0;
    while (m && pos < size) {
        size_t got;
        bb_status s = fetch(r, pos, WIN, &got);
        if (s) return s;
        for (size_t i = 0; i + m <= got; i++)
            if (ci_match(r->win + i, pat, m)) { *found = 1; *at = pos + i; return BB_OK; }
        if (got < WIN || got < m) break;
        pos += got - (m - 1); /* overlap so matches spanning window edges are seen */
    }
    return BB_OK;
}

static void push(rd_t *r, uint64_t p) {
    if (r->nhist == r->caphist) {
        size_t nc = r->caphist ? r->caphist * 2 : 64;
        uint64_t *h = realloc(r->hist, nc * sizeof *h);
        if (!h) return;
        r->hist = h; r->caphist = nc;
    }
    r->hist[r->nhist++] = p;
}

static void help(FILE *o) {
    fputs("  [Enter]/n next page   p previous page   t top\n"
          "  g <byte offset>   g <N>%   jump        /text  search forward (case-insensitive)\n"
          "  i info   h help   q quit\n", o);
}

int bb_reader_run(bb_library *lib, uint32_t book_id, FILE *in, FILE *out) {
    rd_t r;
    memset(&r, 0, sizeof r);
    r.lib = lib; r.out = out; r.width = 80; r.height = 22;
    const char *c = getenv("COLUMNS"), *l = getenv("LINES");
    if (c && atoi(c) >= 20) r.width = (size_t)(atoi(c) > 200 ? 200 : atoi(c)) - 1;
    if (l && atoi(l) >= 6) r.height = (size_t)(atoi(l) > 100 ? 100 : atoi(l)) - 3;
    bb_status s = bb_lib_open_book(lib, book_id, &r.book);
    if (s) { fprintf(out, "cannot open book %u: %s\n", book_id, bb_strerror(s)); return 1; }
    r.win = malloc(WIN);
    if (!r.win) { bb_book_close(&r.book); return 1; }
    uint64_t size = r.book.info.orig_size, pos = 0, used = 0;
    int redraw = 1, rc = 0;
    char line[512];
    for (;;) {
        if (redraw) {
            fprintf(out, "\n=== %s  [book %u]  offset %llu / %llu (%d%%) ===\n", r.book.info.title, book_id,
                    (unsigned long long)pos, (unsigned long long)size, size ? (int)(pos * 100 / size) : 100);
            s = show_page(&r, pos, &used);
            if (s) { fprintf(out, "read error: %s\n", bb_strerror(s)); rc = 1; break; }
            if (pos + used >= size) fputs("--- end of book ---\n", out);
            redraw = 0;
        }
        fputs("[n]ext [p]rev [g]oto [/]search [i]nfo [h]elp [q]uit > ", out);
        fflush(out);
        if (!fgets(line, sizeof line, in)) break;
        line[strcspn(line, "\r\n")] = '\0';
        char *cmd = line;
        while (*cmd == ' ') cmd++;
        if (*cmd == '\0' || strcmp(cmd, "n") == 0) {
            if (pos + used >= size) { fputs("already at the end\n", out); continue; }
            push(&r, pos); pos += used; redraw = 1;
        } else if (strcmp(cmd, "p") == 0) {
            if (!r.nhist) { fputs("already at the top\n", out); continue; }
            pos = r.hist[--r.nhist]; redraw = 1;
        } else if (strcmp(cmd, "t") == 0) {
            pos = 0; r.nhist = 0; redraw = 1;
        } else if (cmd[0] == 'g' && (cmd[1] == ' ' || cmd[1] == '\0')) {
            char *end;
            unsigned long long v = strtoull(cmd + 1, &end, 10);
            if (end == cmd + 1) { fputs("usage: g <byte offset> | g <N>%\n", out); continue; }
            uint64_t target = *end == '%' ? (v > 100 ? size : (uint64_t)((double)size * (double)v / 100.0)) : v;
            if (target >= size) target = size ? size - 1 : 0;
            if (line_start(&r, target, &target)) target = 0;
            push(&r, pos); pos = target; redraw = 1;
        } else if (cmd[0] == '/') {
            int found; uint64_t at;
            if (!cmd[1]) { fputs("usage: /text\n", out); continue; }
            s = search(&r, pos + (used ? used : 0), cmd + 1, &found, &at);
            if (s) { fprintf(out, "search error: %s\n", bb_strerror(s)); continue; }
            if (!found) { fputs("not found (searched from the end of this page)\n", out); continue; }
            if (line_start(&r, at, &at)) at = 0;
            push(&r, pos); pos = at; redraw = 1;
        } else if (strcmp(cmd, "i") == 0) {
            fprintf(out, "title: %s\nsize: %llu bytes, %llu words, avg id width %.2f bytes\n", r.book.info.title,
                    (unsigned long long)size, (unsigned long long)r.book.info.word_count,
                    r.book.info.word_count ? (double)r.book.info.id_bytes / (double)r.book.info.word_count : 0.0);
        } else if (strcmp(cmd, "h") == 0 || strcmp(cmd, "?") == 0) {
            help(out);
        } else if (strcmp(cmd, "q") == 0) {
            break;
        } else {
            fputs("unknown command (h for help)\n", out);
        }
    }
    free(r.hist); free(r.win);
    bb_book_close(&r.book);
    return rc;
}
