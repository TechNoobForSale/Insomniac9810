#!/bin/bash
# menus.sh <installer zip> <boot image> <start script> <out folder> <keys...>
# Runs the whole zip, AROMA menus included, in a small recovery: a generic ARM64 kernel in QEMU
# with a screen of half the Note 9's size. DIRECT=1 to 4 leaves the menus out, as if that Selinux line had been chosen.
# The ROM: SDK=31, SEP= (none) for a ROM without One UI, FS="ext4 ext4 ext4" for system, vendor and odm (ext4, erofs or none). Keys: vd vu pw (volume, power), wN waits N s, sNAME screenshot.
set -e
Z=$(realpath $1); B=$(realpath $2); RC=$(realpath $3); O=$4; shift 4; mkdir -p $O; O=$(realpath $O)
K=${UKERNEL:?folder with a generic arm64 kernel: order.txt (its modules in order) and x/ (unpacked linux-image and linux-modules of Ubuntu 22.04)}; W=$(mktemp -d /tmp/menus.XXXX); R=$W/root
mkdir -p $R/{sbin,tmp,proc,sys,dev,sdcard,odm,vendor,system,data,cache,etc,mod,system_root}
cp ${BUSYBOX:?a static arm64 busybox} $R/sbin/; for a in $(qemu-aarch64-static $R/sbin/busybox --list | /bin/grep -v "^busybox$"); do ln -sf busybox $R/sbin/$a; done
i=0; while read m; do cp $K/$m $R/mod/$(printf %02d $i).ko; i=$((i+1)); done < $K/order.txt
cat > $R/sbin/getprop <<P
#!/sbin/sh
case "\$1" in ro.boot.em.model) echo "${MODEL-SM-N960F}";; ro.boot.bootloader) echo "${LOADER-N960FXXU9FVH1}";; esac
P
chmod 755 $R/sbin/getprop
n=/dev/block/platform/11120000.ufs/by-name; printf "$n/ODM /odm ext4 rw 0 0\n$n/SYSTEM /system_root ext4 ro 0 0\n" > $R/etc/fstab
cat > $R/init <<'I'
#!/sbin/sh
export PATH=/sbin:/system/bin
mount -t proc proc /proc; mount -t sysfs sysfs /sys; mount -t devtmpfs dev /dev; mount -t tmpfs tmpfs /tmp
for m in /mod/*.ko; do insmod $m; done; sleep 2
mkdir -p /dev/graphics /dev/block/platform/11120000.ufs/by-name; ln -s ../fb0 /dev/graphics/fb0
ln -s /dev/vda /dev/block/platform/11120000.ufs/by-name/BOOT; ln -s /dev/vdb /dev/block/platform/11120000.ufs/by-name/ODM
ln -s /dev/vdd /dev/block/platform/11120000.ufs/by-name/SYSTEM; ln -s /dev/vde /dev/block/platform/11120000.ufs/by-name/VENDOR
mount /dev/vdc /sdcard
echo 0 > /sys/class/graphics/fbcon/cursor_blink; for v in /sys/class/vtconsole/vtcon*; do echo 0 > $v/bind; done
B=update-binary; d=$(grep -o 'direct=[0-9]' /proc/cmdline | cut -d= -f2)
[ "$d" ] && B=update-binary-installer && mkdir /tmp/aroma && echo "selected.0=$d" > /tmp/aroma/selinux.prop
unzip -p /sdcard/test.zip META-INF/com/google/android/$B > /tmp/updater; chmod 755 /tmp/updater
echo "== start"; touch /tmp/out /tmp/log; (/tmp/updater 3 9 /sdcard/test.zip 9>>/tmp/out >>/tmp/log 2>&1; echo $? > /tmp/rc) &
tail -f /tmp/log /tmp/out & t=$!
while [ ! -f /tmp/rc ]; do sleep 1; done; sleep 1; kill $t; cp /tmp/out /tmp/log /sdcard; echo "== ended with $(cat /tmp/rc)"
cp /tmp/aroma/*.prop /sdcard/ 2>/dev/null; cp /tmp/recovery.log /sdcard/ 2>/dev/null
umount /odm; sync; umount /sdcard; echo "== TEST end"; poweroff -f
I
chmod 755 $R/init
(cd $R; find . | cpio -o -H newc 2>/dev/null | gzip -1) > $W/ird.gz
cp $B $W/boot.img
mkdir -p $W/odm/etc/init; [ -s $RC ] && cp $RC $W/odm/etc/init/init.services.rc; # an erofs image here is only its magic number: the recovery can't mount it, like an old TWRP
part() { truncate -s 8M $3; case $1 in ext4) mkfs.ext4 -q -d $2 $3;; erofs) printf '\xe2\xe1\xf5\xe0' | dd of=$3 bs=1 seek=1024 conv=notrunc status=none;; esac; }
read fs_s fs_v fs_o <<< "${FS-ext4 ext4 ext4}"; mkdir -p $W/system/system $W/vendor
printf "ro.build.version.sdk=${SDK-31}\n${SEP-ro.build.version.sep=130100}\n" > $W/system/system/build.prop
part $fs_o $W/odm $W/odm.img; part $fs_s $W/system $W/system.img; part $fs_v $W/vendor $W/vendor.img
mkdir $W/sd; cp $Z $W/sd/test.zip; truncate -s 160M $W/sd.img; mkfs.ext4 -q -d $W/sd $W/sd.img
qemu-system-aarch64 -M virt -cpu cortex-a57 -smp 3 -m 1500 -kernel $K/x/boot/vmlinuz-5.15.0-25-generic -initrd $W/ird.gz \
 -append "console=ttyAMA0 quiet panic=-1 ${DIRECT:+direct=$DIRECT}" -nic none -display none -serial file:$O/serial -qmp unix:$W/q,server,nowait -no-reboot \
 -device virtio-gpu-pci,xres=${X-720},yres=${Y-1480} -device virtio-keyboard-pci -device virtio-multitouch-pci \
 -drive file=$W/boot.img,format=raw,if=none,id=a -device virtio-blk-pci,drive=a -drive file=$W/odm.img,format=raw,if=none,id=b -device virtio-blk-pci,drive=b \
 -drive file=$W/sd.img,format=raw,if=none,id=c -device virtio-blk-pci,drive=c \
 -drive file=$W/system.img,format=raw,if=none,id=d -device virtio-blk-pci,drive=d -drive file=$W/vendor.img,format=raw,if=none,id=e -device virtio-blk-pci,drive=e & Q=$!
python3 $(dirname $0)/keys.py $W/q $O "$@"
wait $Q || true
debugfs -R "dump /out $O/out" $W/sd.img 2>/dev/null; for f in log selinux.prop menu.prop; do debugfs -R "dump /$f $O/$f" $W/sd.img 2>/dev/null; done
debugfs -R "ls -l /etc" $W/odm.img 2>/dev/null > $O/odm.txt; debugfs -R "ls -l /etc/init" $W/odm.img 2>/dev/null >> $O/odm.txt
debugfs -R "dump /etc/init/init.services.rc $O/new.rc" $W/odm.img 2>/dev/null; debugfs -R "dump /etc/init.services.rc.xxTR $O/kept.rc" $W/odm.img 2>/dev/null
cp $W/boot.img $O/boot.img; rm -rf $W
cat $O/serial | tail -3; /bin/grep -a "^ui_print" $O/out | sed 's/^ui_print //' | /bin/grep -v '^ *$' | tail -40
