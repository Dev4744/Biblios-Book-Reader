/* bb_reader.h - interactive terminal reader. Talks only to the bb_library/bb_book API:
 * it never touches Trie nodes or the binary format. */
#ifndef BB_READER_H
#define BB_READER_H
#include "bb_library.h"
int bb_reader_run(bb_library *lib, uint32_t book_id, FILE *in, FILE *out);
#endif
