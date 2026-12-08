#!/bin/sh
# End-to-end CLI test: import, list, cat round-trip, partial read, reader, verify, stats, reindex.
set -eu
BIN=${1:-./biblios}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
export BIBLIOS_LIB="$T/lib"

# Two ~1 MB books built from the same pool of words (so the vocabulary is shared).
awk 'BEGIN{srand(7); for(i=0;i<400;i++) w[i]="word" i "x"; w[0]="The"; w[1]="the"; w[2]="and";
 for(n=0;n<150000;n++){ r=int(rand()*rand()*rand()*400); printf "%s", w[r]; s=rand();
  printf "%s", (s<.7?" ":s<.8?", ":s<.88?". ":s<.95?"\n":"\n\n") }}' > "$T/a.txt"
awk 'BEGIN{srand(99); for(i=0;i<400;i++) w[i]="word" i "x"; for(n=0;n<120000;n++){ r=int(rand()*rand()*400); printf "%s ", w[r]; if(n%12==11) printf "\r\n" }}' > "$T/b.txt"

"$BIN" import "$T/a.txt" "$T/b.txt"
"$BIN" list
"$BIN" cat 1 | cmp - "$T/a.txt"
"$BIN" cat 2 | cmp - "$T/b.txt"
"$BIN" range 1 500000 3000 > "$T/r.out"
tail -c +500001 "$T/a.txt" | head -c 3000 | cmp - "$T/r.out"
"$BIN" info 1
"$BIN" verify
"$BIN" stats
printf 'g 50%%\n/word7x\nn\np\ni\nq\n' | "$BIN" read 1 > "$T/reader.out"
grep -q "end of book\|offset" "$T/reader.out"
grep -qi "word7x" "$T/reader.out"
"$BIN" reindex
"$BIN" cat 1 | cmp - "$T/a.txt"
"$BIN" cat 2 | cmp - "$T/b.txt"
"$BIN" verify
"$BIN" bench 1 200
# error paths must fail cleanly
: > "$T/empty.txt"
if "$BIN" import "$T/empty.txt" 2>/dev/null; then echo "empty import should fail"; exit 1; fi
if "$BIN" cat 77 2>/dev/null; then echo "missing book should fail"; exit 1; fi
if BIBLIOS_LIB="$T/nolib" "$BIN" list 2>/dev/null; then echo "missing library should fail"; exit 1; fi
echo "smoke test passed"
