#!/bin/sh
# run.sh [kernel tree]: HeatGuard on a PC against a simple model of a phone that heats up
H=$(cd "$(dirname "$0")" && pwd); W=$(mktemp -d); trap 'rm -rf $W' EXIT
grep -v '^#include' "${1:-$H/../../..}/drivers/soc/samsung/unchained_heat.c" > $W/heat.inc
gcc -O1 -g -Wall -Wno-unused -Wno-sign-compare -fsanitize=address,undefined -I$W -I$H -o $W/sim $H/sim.c && ASAN_OPTIONS=detect_leaks=0 $W/sim
