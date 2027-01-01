#!/bin/sh
# run.sh [k_crash=1]: the kernel's RAM and crossbar driver against fake PLLs and a fake power firmware in QEMU
#   KBUILD=   a built kernel tree of this repository      BUSYBOX= a static arm64 busybox
#   SRAM=     an image of the power firmware's memory (0x30000 bytes) from your own phone
#   DRV=, KDRV=kdriver_port.c  another driver file, such as the one of port-for-cadenza
H=$(cd "$(dirname "$0")" && pwd); T=$H/../../analysis; W=${W:-$(mktemp -d)}; R=$H/../../..
: ${KBUILD:?a built kernel tree} ${BUSYBOX:?a static arm64 busybox} ${SRAM:?an image of the power firmware}
# the fake PLL is a thread, and this PC can hold it up for longer than the 2 ms that the driver gives the real one (it needs 75 us)
mkdir -p $W/bin $W/mod/k $W/mod/fakehw
sed "s/^#define BOOT_WAIT.*/#define BOOT_WAIT 4/;s/^#define CRASH_WAIT.*/#define CRASH_WAIT 6 \/**\//;s/n < 1000 /n < 50000 /;s/n == 1000)/n == 50000)/" ${DRV:-$R/drivers/soc/samsung/unchained_ram.c} > $W/mod/k/driver.c
cp $R/include/soc/samsung/unchained.h $W/mod/k/; sed -i 's|<soc/samsung/unchained.h>|"unchained.h"|' $W/mod/k/driver.c
cp $H/${KDRV:-kdriver.c} $W/mod/k/kdriver.c; cp $H/../step/fakehw.c $W/mod/fakehw/; echo 'obj-m := kdriver.o' > $W/mod/k/Makefile; echo 'obj-m := fakehw.o' > $W/mod/fakehw/Makefile
for m in k fakehw; do make -C $KBUILD M=$W/mod/$m modules 2>&1 | grep -iE "error|warning"; done
llvm-strip --strip-debug -o $W/kdriver.ko $W/mod/k/kdriver.ko; llvm-strip --strip-debug -o $W/fakehw.ko $W/mod/fakehw/fakehw.ko
[ -f $W/kdriver.ko ] && [ -f $W/fakehw.ko ] || { echo "TEST not built"; exit 1; }
cp $H/init $W/init; chmod 755 $W/init; cp $BUSYBOX $W/bin/busybox
cd $W && printf 'init\nbin\nbin/busybox\nfakehw.ko\nkdriver.ko\n' | cpio -o -H newc 2>/dev/null | gzip > initrd.gz
dtc -q -o virt.dtb $H/../qemu/virt.dts
SK=$(paste -sd, $H/../qemu/skip.txt),unchained_init  # the test brings the driver along, the built in one has to stay away
timeout 200 python3 $T/qemu_boot.py $KBUILD --kaslr --seconds ${SEC:-120} --initrd initrd.gz --dtb virt.dtb --load $SRAM@0x7f000000 --until "TEST end" --until "Kernel panic" --until "Internal error" --append "initcall_blacklist=$SK ignore_loglevel printk.devkmsg=on $*" > log.txt 2>&1
grep "TEST\|unchained\|ram_oc\|fvmap:\|event:\|kdriver\|Kernel panic\|Internal error" log.txt | sed -E 's/^ *([0-9.]+) [0-9] [^ ]+ +/\1 /' | cut -c1-${COL:-230}
