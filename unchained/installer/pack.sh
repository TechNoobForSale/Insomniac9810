#!/bin/bash
# pack.sh <Image> <version> <date> <out.zip> <device tree for ext4> <device tree for erofs>
set -e
[ -f "$6" ] || { sed -n 2p "$0"; exit 1; }
D=$(cd $(dirname $0) && pwd); W=$(mktemp -d); cp -r $D/zip/. $W; cp "$1" $W/Image; cp "$5" $W/dtb-ext4.img; cp "$6" $W/dtb-erofs.img
for f in ext4 erofs; do [ "$(head -c 4 $W/dtb-$f.img)" = DTBH ] && [ $(grep -c -a "$f" $W/dtb-$f.img) != 0 ] || { echo "$f: not the right device tree"; exit 1; }; done
sed -i "s/@VERSION@/$2/; s/@DATE@/$3/" $W/anykernel.sh $W/META-INF/com/google/android/aroma-config
! grep -rq "@VERSION@\|@DATE@" $W/anykernel.sh $W/META-INF/com/google/android/aroma-config
o=$(realpath -m "$4"); rm -f "$o"; (cd $W; find . -exec touch -h -d 2027-01-01T12:00:00 {} +; zip -q -r -9 -X "$o" META-INF Image dtb-ext4.img dtb-erofs.img anykernel.sh LICENSE tools); rm -rf $W; ls -l "$o"
