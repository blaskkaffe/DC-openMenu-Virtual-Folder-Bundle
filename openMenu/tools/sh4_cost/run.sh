#!/bin/bash
# run.sh <out folder> <dc_boot.bin> [screens] [functions to list]: see README.md
for s in ${3:-0 1 2 3 4 5 6 7 8}; do COST_TOP=${4:-0} COST_NAME="screen $s" COST_OUT=/dev/stdout "${QEMU:-qemu-sh4}" -plugin "$1/cost.so" "$1/t" "$2" "$s"; done
