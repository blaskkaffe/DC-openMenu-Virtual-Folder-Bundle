#!/bin/sh
# run.sh <lwIP 2.2 folder>
set -e
cd "$(dirname "$0")"
L=$1/src
gcc -std=gnu11 -g -O1 -fsanitize=address,undefined -Ilwip -I"$L/include" -I"$1/contrib/ports/unix/port/include" -w -o /tmp/np_bridge_test bridge_test.c ../np_bridge.c \
    "$L"/core/*.c "$L"/core/ipv4/*.c "$L"/netif/ethernet.c "$L"/netif/ppp/*.c "$L"/netif/ppp/polarssl/*.c
/tmp/np_bridge_test
