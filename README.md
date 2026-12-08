# Biblios

Biblios is a small book reader and storage tool written in C. It stores a collection of text books in a compact binary format and reads them back without decompressing a whole book.

## How it works

Every distinct word in the library is stored once, in a shared vocabulary. A book does not contain its words; it contains a list of word IDs. Common words get 1-byte IDs, less common ones get 2 bytes, and rare ones get 3 bytes. Spaces, newlines and punctuation are kept as small codes between the IDs, so the original text comes back exactly, byte for byte.

- **Vocabulary:** a trie maps word to ID. A separate table maps ID back to word. IDs are assigned when a book is imported and never change afterwards, so older books stay readable.
- **ID encoding:** the first byte tells the decoder how many bytes the ID takes. Values `0x00-0x7F` are 1-byte IDs, `0x80-0xBF` start a 2-byte ID, `0xC0-0xDF` start a 3-byte ID, and `0xE0` and above are control codes.
- **Book files:** each book is a header, the encoded payload, and a table of checkpoints (original offset and payload offset, about every 4 KiB). To read a section, the reader jumps to the nearest checkpoint and decodes only what it needs.
- **Safety:** files are written under a temporary name and switched in with a commit marker, so an interrupted import leaves the library as it was. Everything is checksummed, and `verify` checks the whole library.
- **Reindex:** because IDs are fixed at import time, a word that was rare in the first book may keep a long ID. `reindex` re-ranks all IDs by frequency across the library and rewrites every book in one atomic step.

More detail (file formats, design choices) is in `docs/DESIGN.md`.

## Build

Needs a C compiler, `make`, and a POSIX system (Linux, macOS, or WSL).

```
make          # builds ./biblios
make test     # unit tests and a command-line smoke test
make asan     # the same tests under AddressSanitizer and UBSan
```

## Usage

```
biblios [-L <library dir>] <command>
```

The library directory defaults to `$BIBLIOS_LIB`, or `./library` if that is not set.

| Command | Description |
|---|---|
| `import <file>...` | add text files to the library |
| `list` | list books with original and stored size |
| `info <id>` | storage details for one book |
| `read <id>` | interactive reader |
| `cat <id>` | write the full text to stdout (works with `less`) |
| `range <id> <offset> <len>` | write a byte range of the original text |
| `stats` | vocabulary size, ID widths, total footprint |
| `verify` | check the vocabulary and every book |
| `reindex` | re-rank IDs by library-wide frequency |
| `bench <id> [n]` | time random reads and report peak memory |

Example:

```
biblios import moby.txt pride.txt
biblios list
biblios read 1
biblios cat 2 | less
```

Reader commands: Enter or `n` for the next page, `p` for the previous one, `t` for the top, `g 40%` or `g 120000` to jump, `/word` to search, `i` for info, `q` to quit.

## Layout

```
src/        trie, vocabulary, codec, tokenizer, book format, library, reader, main
include/    headers
tests/      unit tests and smoke test
docs/       design notes
```

## Limitations

- Import reads the whole input file into memory. Reading does not.
- Compression is at the word level only, with no further entropy coding. Savings depend on the text.
- Words longer than 255 bytes are split into several tokens, which is still lossless.
- Importing the same file twice stores it as two separate books.
