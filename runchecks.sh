#!/bin/sh
# runchecks.sh - the checks of a game, run in parallel: longest first, one per core, one line each. The runner of every game of the console.
# usage (from a game's folder, or its checks.sh wrapper):  runchecks.sh [name...]     (default: all; NOCACHE=1 runs even what the cache already passed)
#   GAME=dir  the game's folder (default: the current one); its checks.list holds the checks:
#     NAME  COMMAND (a shell line, run from the game's folder)       one per line; blank lines and # lines are skipped
#     @key NAME FILES...   also hash these files (globs) into NAME's key (a lint reads sources, not only a binary)
#
# Each check runs with a clean environment (no knobs leak in: KIT, GLANCE, ...), and the test hosts use a
# simulated date and fixed seeds, so a check's result depends only on its binaries and its command line.
# A pass is cached under the hash of exactly those (a lint: of the sources it reads); same hash, same result,
# so it is not run again. A failure is never cached. Full output: build/log/<name>.log
SELF=$(cd "$(dirname "$0")" && pwd)/$(basename "$0")
cd "${GAME:-.}" || exit 1
# The pass cache is shared by all lanes and all games (the binaries are byte-identical across worktrees, see speed.sh): a new lane
# reruns only the checks whose binaries differ from every earlier pass. LK_CHECK_CACHE=dir moves it.
L=build/log; C=${LK_CHECK_CACHE:-$HOME/.cache/lk-checks}; T=build/out
mkdir -p $L $C $T
CHECKS=$(grep -v '^[[:space:]]*#' checks.list | grep -v '^@key' | grep -v '^[[:space:]]*$')
KEYS=$(grep '^@key' checks.list)

key() {   # $1: the command, $2: its name; prints the hash of it and of everything it runs or reads
    { echo "$1"
      for b in $(echo "$1" | grep -oE 'build/[a-z-]+' | grep -v '^build/out' | sort -u); do shasum "$b"; done
      [ -n "$2" ] && cat $(echo "$KEYS" | awk -v n="$2" '$2 == n { for (i = 3; i <= NF; i++) print $i }')
    } | shasum | cut -c1-16
}

one() {   # $1: a check's name: runs it, or takes its cached pass, into build/log/NAME.log and .rc
    name=$1
    cmd=$(echo "$CHECKS" | awk -v n="$name" '$1 == n { sub(/^[^ ]+ +/, ""); print; exit }')
    k=$(key "$cmd" "$name")
    if [ -z "$NOCACHE" ] && [ -f "$C/$k" ]; then
        cp "$C/$k" "$L/$name.log"; echo cached > "$L/$name.rc"
    else
        t0=$(date +%s)                                      # pipefail: a check piped to tail fails as itself
        env -i PATH="$PATH" HOME="$HOME" sh -c "set -o pipefail; $cmd" > "$L/$name.log" 2>&1
        rc=$?
        t=$(( $(date +%s) - t0 ))
        echo "$rc ${t}s" > "$L/$name.rc"; echo "$t" > "$C/t.$name"   # its time: the next run starts it in order
        [ $rc = 0 ] && { cp "$L/$name.log" "$C/.$k.$$" && mv "$C/.$k.$$" "$C/$k"; }   # whole file or none: lanes share this dir
    fi
}
[ "$1" = --one ] && { one "$2"; exit 0; }

# The checks asked for, longest first by their last time (one never timed counts as long), one per core at
# most: the long ones start at once and the short ones fill the cores round them, so the run ends with the
# longest check, not with whichever started last on a crowded core.
start=$(date +%s)
echo "$CHECKS" | while read -r name cmd; do
    [ -z "$name" ] && continue
    [ $# -gt 0 ] && ! echo " $* " | grep -q " $name " && continue
    echo "$(cat "$C/t.$name" 2>/dev/null || echo 999) $name"
done | sort -rn | cut -d' ' -f2 > $L/.order
N=$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)
xargs -P "$N" -n 1 "$SELF" --one < $L/.order
echo "$CHECKS" | awk '{ print $1 }' | grep -xF -f $L/.order > $L/.names   # reported in the list's order

ok=0; bad=0; hit=0
for name in $(cat $L/.names); do
    set -- $(cat "$L/$name.rc")
    last=$(grep -v '^ld: warning' "$L/$name.log" | tail -1 | cut -c1-90)
    if [ "$1" = cached ]; then ok=$((ok + 1)); hit=$((hit + 1)); printf 'ok   %-9s cached %s\n' "$name" "$last"
    elif [ "$1" = 0 ]; then ok=$((ok + 1)); printf 'ok   %-9s %6s %s\n' "$name" "$2" "$last"
    else bad=$((bad + 1)); printf 'FAIL %-9s %6s (exit %s), build/log/%s.log ends:\n' "$name" "$2" "$1" "$name"; tail -8 "$L/$name.log" | sed 's/^/     /'
    fi
done
echo "checks: $ok ok ($hit cached), $bad failed, $(( $(date +%s) - start ))s"
[ $bad = 0 ]
