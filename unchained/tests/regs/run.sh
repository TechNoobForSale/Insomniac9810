#!/bin/sh
# run.sh <folder with Image and System.map>: starts that kernel in QEMU and watches a program's vector registers
H=$(cd "$(dirname "$0")" && pwd); W=$(mktemp -d); T=$H/../../analysis
mkdir -p $W/bin $W/a/quite/long/folder/name; cp $H/init $W/init; chmod 755 $W/init
aarch64-linux-gnu-gcc -O2 -static -idirafter /usr/include -o $W/a/quite/long/folder/name/regs $H/regs.c || exit 1
cp ${BUSYBOX:?a static arm64 busybox} $W/bin/busybox
(cd $W && find init bin a | cpio -o -H newc 2>/dev/null | gzip > initrd.gz)
dtc -q -o $W/virt.dtb $H/../qemu/virt.dts
SK=$(paste -sd, $H/../qemu/skip.txt)
timeout ${SEC:-100} python3 $T/qemu_boot.py $1 --kaslr --seconds ${SEC:-90} --initrd $W/initrd.gz --dtb $W/virt.dtb --until "TEST end" --until "Kernel panic" --until "Internal error" --append "initcall_blacklist=$SK ignore_loglevel printk.devkmsg=on" > $W/log.txt 2>&1
grep "TEST\|Kernel panic\|Internal error" $W/log.txt | cut -c1-260; cp $W/log.txt ${LOG:-/tmp/regs.log}; rm -rf $W
