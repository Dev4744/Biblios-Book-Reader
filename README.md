# Biblios

A C (C11 + POSIX) book reader with a custom storage format: every distinct word in the library lives once in a
shared **Trie-based vocabulary**; books store compact **1–3 byte identifiers** (commonest words get the shortest ones)
plus tiny control codes for punctuation/whitespace. Text is reconstructed losslessly (byte-for-byte) and on demand —
reading a page never decompresses the whole book.

## Build and test

```
make            # builds ./biblios
make test       # 12k unit/integration checks + CLI smoke test
make asan       # same under AddressSanitizer + UBSan
make strict     # -Werror build
```

## Usage

```
biblios import book1.txt book2.txt     # library defaults to ./library ($BIBLIOS_LIB or -L dir)
biblios list
biblios read 1                         # interactive reader: n/p, g 40%, g <offset>, /search, i, q
biblios cat 1 | less                   # stream whole text through less
biblios range 1 500000 3000            # raw random access
biblios info 1 | stats | verify | bench 1
biblios reindex                        # explicit, atomic re-ranking of ids by library-wide frequency
```

Sample result (two ~1 MB synthetic books): 2.07 MiB of text -> 664 KiB books + 6.6 KiB shared vocabulary
(31.6% total footprint, avg id width 1.22 B); a 2 KiB random read takes ~13 µs.

See `docs/DESIGN.md` for the encoding, file formats, commit protocol and the answers to the design questions.
