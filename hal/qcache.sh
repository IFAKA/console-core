#!/bin/sh
# qcache.sh [-n NAME] [-k KEYFILE]... [-f OUTFILE]... [-q] [-t SECS] -- CMD ARGS...
# Runs a deterministic command and remembers its answer: the output (stdout+stderr; -q shows it only on a failure) and the OUTFILEs it writes, under a hash of
# (the KEYFILEs' bytes, the command line, the qemu version) in ~/.cache/lk-checks (LK_CHECK_CACHE=dir). The same
# inputs again cost 0 s. NOCACHE=1 runs it and does not read the cache (it still saves). Only an exit 0 is saved.
# -q: do not print stdout.  -t SECS: kill CMD (only that PID) if it runs longer, print "NAME: stalled ..." and exit 1.
name=run; keys=; outs=; quiet=; limit=
while [ $# -gt 0 ]; do case $1 in
  -n) name=$2; shift 2;; -k) keys="$keys $2"; shift 2;; -f) outs="$outs $2"; shift 2;;
  -q) quiet=1; shift;; -t) limit=$2; shift 2;; --) shift; break;; *) break;; esac; done
dir=${LK_CHECK_CACHE:-$HOME/.cache/lk-checks}; mkdir -p "$dir"
h=$( { for k in $keys; do shasum -a 256 < "$k"; done; printf '%s\n' "$*"; qemu-system-arm --version 2>/dev/null | head -1; } | shasum -a 256 | cut -c1-24 )
d=$dir/q-$name-$h
if [ -z "$NOCACHE" ] && [ -f "$d/ok" ]; then
  i=0; for f in $outs; do mkdir -p "$(dirname "$f")"; cp "$d/f$i" "$f"; i=$((i+1)); done
  [ -n "$quiet" ] || cat "$d/stdout"
  exit 0
fi
tmp=$(mktemp -d "$dir/.q.XXXXXX") || exit 1
"$@" > "$tmp/stdout" 2>&1 &
pid=$!
if [ -n "$limit" ]; then
  ( i=0; while [ $i -lt "$limit" ] && kill -0 "$pid" 2>/dev/null; do sleep 1; i=$((i+1)); done
    if kill -0 "$pid" 2>/dev/null; then touch "$tmp/timeout"; kill "$pid"; fi ) >/dev/null 2>&1 & wd=$!
fi
wait "$pid"; rc=$?
[ -n "$limit" ] && { kill "$wd" 2>/dev/null; wait "$wd" 2>/dev/null; }
[ -n "$quiet" ] && [ $rc -eq 0 ] || cat "$tmp/stdout"
if [ -f "$tmp/timeout" ]; then echo "$name: stalled (no end after $limit s, killed)"; rm -rf "$tmp"; exit 1; fi
if [ $rc -eq 0 ]; then
  i=0; for f in $outs; do cp "$f" "$tmp/f$i"; i=$((i+1)); done
  touch "$tmp/ok"; rm -rf "$d"; mv "$tmp" "$d"
else rm -rf "$tmp"; fi
exit $rc
