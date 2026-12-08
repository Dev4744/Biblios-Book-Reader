/* bb_tokenizer.h - lossless splitting of text into WORD and SEP tokens.
 * Tokens partition the input exactly: concatenating them yields the original bytes.
 * Word bytes: ASCII letters/digits, any byte >= 0x80 (UTF-8) except General Punctuation
 * (E2 80 xx, e.g. curly quotes, dashes, ellipsis). An apostrophe (' or U+2019) between
 * two word characters stays inside the word. Case is preserved ("The" != "the"). */
#ifndef BB_TOKENIZER_H
#define BB_TOKENIZER_H
#include "bb_common.h"
#define BB_MAX_WORD_LEN 255

typedef enum { BB_TOK_WORD, BB_TOK_SEP } bb_token_kind;
typedef struct { bb_token_kind kind; const uint8_t *data; size_t len; } bb_token;
typedef struct { const uint8_t *buf; size_t len, pos; } bb_tokenizer;

void bb_tok_init(bb_tokenizer *t, const uint8_t *buf, size_t len);
int bb_tok_next(bb_tokenizer *t, bb_token *tok); /* 0 at end of input */
#endif
