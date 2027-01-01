#!/bin/sh
# run.sh <SRAM image of 0x30000 bytes> [kernel tree]: the GPU part of fvmap.c on a PC, then every switch in the firmware's own code
[ -f "$1" ] || { echo "usage: run.sh <SRAM image> [kernel tree]"; exit 1; }
DUMP=$(realpath "$1"); H=$(cd "$(dirname "$0")" && pwd); F=$(realpath "${2:-$H/../../..}")/drivers/soc/samsung/cal-if/fvmap.c
W=$(mktemp -d); trap 'rm -rf $W' EXIT
{
	cat $H/mock.h
	sed -n '/^static const struct {$/,/^};/p;/^#define VOLT_BELOW_STOCK/p;/unchained-bounds-begin/,/unchained-bounds-end/p' $F
	sed -n '/^#define FVMAP_SPARE\t/,/unchained-sram-end/p' $F
	cat $H/gpu.c
} > $W/gpu.c
gcc -g -Wall -Wno-unused -Wno-sign-compare -fsanitize=address,undefined -o $W/gpu $W/gpu.c || exit 1
cd $W && ./gpu "$DUMP" && python3 $H/switches.py "$DUMP" $W $V
