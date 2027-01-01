#!/bin/bash
# zip_test.sh <flashable zip> <boot image> <loop device of a copy of it> [model] [bootloader]
# Runs the zip's own installer in a small copy of a recovery (ARM busybox in QEMU) and
# writes to the copy of the boot partition.
Z=$(realpath "$1"); L=$3; MODEL=${4-SM-N960F}; LOADER=${5-N960FXXU9FVH1}
case "$L" in /dev/loop*) ;; *) echo "needs a loop device"; exit 1;; esac
R=$(mktemp -d /tmp/rec.XXXX); BB=$R/sbin/busybox
mkdir -p $R/{sbin,tmp,proc,dev/block/platform/11120000.ufs/by-name,sdcard,system/bin,vendor,data,etc,cache}
unzip -qp "$Z" tools/busybox > $BB; chmod 755 $BB
for a in $($BB --list); do ln -s busybox $R/sbin/$a; done
cat > $R/sbin/getprop <<P
#!/sbin/sh
case "\$1" in ro.boot.em.model) echo "$MODEL";; ro.boot.bootloader) echo "$LOADER";; esac
P
chmod 755 $R/sbin/getprop
cp -a $L $R$L; ln -s $L $R/dev/block/platform/11120000.ufs/by-name/BOOT
mknod -m666 $R/dev/null c 1 3; mknod -m666 $R/dev/zero c 1 5; mknod -m666 $R/dev/urandom c 1 9
mount -t proc proc $R/proc
cp "$Z" $R/sdcard/test.zip
mkdir -p $R/tmp/up; unzip -qp "$Z" META-INF/com/google/android/update-binary > $R/tmp/update-binary
before=$(md5sum < $L)
timeout 90 chroot $R /sbin/env -i PATH=/sbin:/system/bin /sbin/sh /tmp/update-binary 3 9 /sdcard/test.zip 9> $R/tmp/out 2> $R/tmp/err
rc=$?
sed -n 's/^ui_print //p' $R/tmp/out | grep -v '^ *$'
echo "== installer ended with $rc; boot partition $([ "$before" = "$(md5sum < $L)" ] && echo unchanged || echo written)"
cp $R/tmp/err /tmp/zip_test.err
umount $R/proc; find $R/dev -type b -o -type c | xargs rm -f; rm -rf $R
