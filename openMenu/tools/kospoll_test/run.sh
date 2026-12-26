#!/bin/sh
# run.sh <a clean KallistiOS 2.2.2 folder>: its poll() without and with docker/kos_patch/poll_deadlock.patch
set -e
cd "$(dirname "$0")"
t=$(mktemp -d)
for w in as_it_is patched; do
    mkdir -p "$t/$w/kernel/libc/koslib"
    cp "$1/kernel/libc/koslib/poll.c" "$t/$w/kernel/libc/koslib/"
done
(cd "$t/patched" && patch -s -p1) < ../../docker/kos_patch/poll_deadlock.patch
for w in as_it_is patched; do
    sed '/#include </d' "$t/$w/kernel/libc/koslib/poll.c" > "$t/$w.c"
    gcc -O2 -Wall -pthread -I. -DPOLL_C="\"$t/$w.c\"" -o "$t/$w.out" poll_test.c
    printf '%s: ' $w
    "$t/$w.out" || [ $w = as_it_is ]
done
