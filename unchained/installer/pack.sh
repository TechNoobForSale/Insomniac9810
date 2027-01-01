#!/bin/bash
# pack.sh <Image> <version> <date> <out.zip>
set -e
D=$(cd $(dirname $0) && pwd); W=$(mktemp -d); cp -r $D/zip/. $W; cp "$1" $W/Image
sed -i "s/@VERSION@/$2/; s/@DATE@/$3/" $W/anykernel.sh $W/META-INF/com/google/android/aroma-config
! grep -rq "@VERSION@\|@DATE@" $W/anykernel.sh $W/META-INF/com/google/android/aroma-config
o=$(realpath -m "$4"); rm -f "$o"; (cd $W; find . -exec touch -h -d 2027-01-01T12:00:00 {} +; zip -q -r -9 -X "$o" META-INF Image anykernel.sh LICENSE tools); rm -rf $W; ls -l "$o"
