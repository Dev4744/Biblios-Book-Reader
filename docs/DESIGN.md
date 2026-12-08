# Biblios design

## Architecture

```
main.c (CLI) ─┬─ reader.c ──────────┐   reader sees only library/book APIs
              └─ library.c ─────────┤   directory, locking, commit/recovery, import, verify, reindex
                   ├─ book.c        │   compressed book file: encoder, random-access decoder, verifier
                   ├─ vocab.c ──── trie.c    global vocabulary: word->id (Trie), id->word (offset table)
                   ├─ tokenizer.c   │   lossless WORD / SEP split
                   ├─ codec.c       │   1/2/3-byte ids + control codes
                   └─ common.c      │   status codes, CRC-32, LE helpers, I/O helpers
```

## Section 10 questions

**1. Encoding of 1/2/3-byte ids.** The lead byte fixes the length (prefix code):
`0xxxxxxx` = 1 byte (128 ids), `10xxxxxx` + 1 byte = 2 bytes (16,384 ids), `110xxxxx` + 2 bytes = 3 bytes
(2,097,152 ids). Each width starts after the previous range (offset coding), so no id has two encodings. Lead bytes
`0xE0..0xE4` are control codes (literal run, space, newline, single byte, CRLF); `0xE5..0xFF` are reserved and rejected.
Alternative considered: a flag bit in every byte (LEB128-style) wastes capacity and needs a loop; a prefix code decides
length from one byte. Total capacity 2,113,664 words; an import that would exceed it fails before touching anything.

**2. Trie and reverse lookup.** Trie nodes use first-child/next-sibling in one arena: 16 bytes/node, 32-bit
indices (a 256-way array node would cost 1 KiB). Lookup walks a short sibling list per byte. Reverse lookup is an
`offsets[id]` array into a single NUL-terminated string pool (no per-word malloc). Read-only commands skip building the
Trie entirely; decoding needs only the pool.

**3. Frequency vs stability.** Ids are append-only. On import, words not yet known are ranked by their count in that
book and take the next free ids in that order (so the first book fills the 1-byte tier with its commonest words). Existing
ids never move. The trade-off: a word that is rare in book 1 but common later keeps a long id. `biblios reindex` fixes
this explicitly: it ranks by library-wide frequency, decodes every book with the old vocabulary, checks it against its
stored CRC, re-encodes against the new vocabulary, and switches everything in one commit. Vocabulary *generation*
increments; each book records the generation it was encoded with, so a mismatch is always detected.

**4. Non-word tokens.** Text is split into WORD and SEP tokens that exactly partition the input. Words are
case-sensitive (`The` and `the` are different entries), ASCII alphanumerics plus UTF-8 bytes (except U+2000-203F
punctuation such as curly quotes/dashes), with inner apostrophes kept (`don't`). Separators are coded as one-byte
space / newline / CRLF codes, or literal runs (<=255 bytes). Any byte sequence round-trips, including NULs and invalid UTF-8.

**5. Vocabulary persistence.** `vocabulary.dat`: header, string pool in id order (ids are implicit), u64 frequency per
id, trailing CRC-32. Always rewritten whole (atomically) — a few MB, simpler and safer than in-place edits.

**6. Partial reading.** Each book stores a checkpoint table `(original offset, payload offset)` every ~4 KiB of
original text, always on a token boundary (original offsets and payload offsets differ, hence the pair). A read binary-searches the
table, seeks, decodes forward at most ~4 KiB of skipped text, and copies the requested range. Memory = output buffer +
8 KiB read buffer; cost is independent of book size. The table costs ~0.4% of the original size.

**7. Safe commits.** New or changed files are written as `*.new` and fsync'd. Creating `COMMIT` is the commit
point; after it, any open rolls every `*.new` forward (rename is atomic, the sweep is idempotent). No `COMMIT` means an
abandoned operation and the `*.new` files are deleted. Import therefore never leaves a book that references vocabulary
entries that were not saved; reindex swaps vocabulary and all books together. A writer holds an exclusive `flock`.

**8. Detecting inconsistency.** Header CRC, metadata CRC (title + checkpoints), payload CRC, original-text CRC,
vocabulary CRC, exact file-size check (truncation), `vocab_required` (highest id used + 1) vs. vocabulary size,
vocabulary generation match, checkpoint cross-check, and word/byte statistics. `biblios verify` performs all of them.

## File formats (little-endian, version 1)

`vocabulary.dat` — `"BIBV" u16 ver u16 flags u32 generation u32 count u64 pool_len | pool | count*u64 freq | u32 crc`

`book_NNN.bbk` — 80-byte header, title, payload, checkpoint table:

```
 0 "BIBK"  4 u16 ver  6 u16 flags  8 u32 book_id  12 u32 vocab_gen  16 u32 vocab_required  20 u32 orig_crc
24 u64 orig_size  32 u64 word_count  40 u64 id_bytes  48 u64 payload_size
56 u32 cp_count  60 u32 cp_interval  64 u32 title_len  68 u32 payload_crc  72 u32 meta_crc  76 u32 header_crc
```

## Known limits / honest notes

* Import reads the input file fully into RAM (two passes: count, then encode). Reading is the memory-critical path and is bounded; reindex also decodes one book at a time into RAM.
* Words are capped at 255 bytes (longer runs are split into several tokens — still lossless).
* Compression is word-level only: no entropy coding. Expect ~30–35% of original size on English-like text; the vocabulary cost is included in `stats`.
* `less` integration (stage 9): `biblios cat <id> | less` works today (streaming, no temp file); `range` provides the random-access primitive for a future LESSOPEN/FUSE-style integration.
