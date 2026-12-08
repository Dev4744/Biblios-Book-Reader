#include "bb_tokenizer.h"

static int ascii_alnum(uint8_t c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
static int mb_punct(const uint8_t *b, size_t n, size_t i) { return i + 2 < n && b[i] == 0xE2 && b[i + 1] == 0x80; }
static int word_at(const uint8_t *b, size_t n, size_t i) {
    uint8_t c = b[i];
    if (ascii_alnum(c)) return 1;
    return c >= 0x80 && !mb_punct(b, n, i);
}
static size_t apos_at(const uint8_t *b, size_t n, size_t i) {
    if (b[i] == 0x27) return 1;
    if (i + 2 < n && b[i] == 0xE2 && b[i + 1] == 0x80 && b[i + 2] == 0x99) return 3;
    return 0;
}

void bb_tok_init(bb_tokenizer *t, const uint8_t *buf, size_t len) { t->buf = buf; t->len = len; t->pos = 0; }

int bb_tok_next(bb_tokenizer *t, bb_token *tok) {
    if (t->pos >= t->len) return 0;
    const uint8_t *b = t->buf;
    size_t n = t->len, i = t->pos, j = i;
    if (word_at(b, n, i)) {
        while (j < n && j - i < BB_MAX_WORD_LEN) {
            if (word_at(b, n, j)) { j++; continue; }
            size_t a = apos_at(b, n, j);
            if (a && j + a < n && word_at(b, n, j + a) && (j + a + 1 - i) <= BB_MAX_WORD_LEN) { j += a; continue; }
            break;
        }
        tok->kind = BB_TOK_WORD;
    } else {
        while (j < n && !word_at(b, n, j)) j++;
        tok->kind = BB_TOK_SEP;
    }
    tok->data = b + i;
    tok->len = j - i;
    t->pos = j;
    return 1;
}
