#!/bin/bash
# NDK=<android-ndk-r28c> ./unchained/build.sh: builds the kernel and packs the flashable zip
set -e
cd "$(dirname "$0")/.."
export PATH=${NDK:?path of Android NDK r28c}/toolchains/llvm/prebuilt/linux-x86_64/bin:$PATH
export ARCH=arm64 SUBARCH=arm64 LLVM=1 LLVM_IAS=1 KALLSYMS_EXTRA_PASS=1
export CLANG_TRIPLE=aarch64-linux-gnu- CROSS_COMPILE=aarch64-linux-gnu- CROSS_COMPILE_ARM32=arm-linux-gnueabi-
export CC=clang REAL_CC=clang LD=ld.lld AR=llvm-ar NM=llvm-nm OBJCOPY=llvm-objcopy OBJDUMP=llvm-objdump READELF=llvm-readelf STRIP=llvm-strip
export KBUILD_BUILD_USER=${KBUILD_BUILD_USER:-unchained} KBUILD_BUILD_HOST=${KBUILD_BUILD_HOST:-unchained}
c=arch/arm64/configs
(cat $c/exynos9810_defconfig; echo; cat $c/exynos9810-crownlte_defconfig) > $c/exynos9810_temp_defconfig
make exynos9810_temp_defconfig; rm $c/exynos9810_temp_defconfig
make -j"$(nproc)" Image modules
# the device tree names the file system of system, vendor and odm: one for ext4, one for erofs
d=arch/arm64/boot/dts/exynos/exynos9810-crownlte_common.dtsi; o=$(mktemp -d); cp $d $o/dtsi; trap 'cp $o/dtsi $d; rm -rf $o' EXIT
for f in ext4 erofs; do
	sed 's/type = "ext4"/type = "'$f'"/' $o/dtsi > $d; [ "$(grep -c "type = \"$f\"" $d)" = 3 ]
	make -j"$(nproc)" dtb.img; cp arch/arm64/boot/dtb.img $o/$f.img
done
v=$(sed -n 's/^CONFIG_LOCALVERSION="-Unchained9810-\(.*\)"/\1/p' .config)
bash unchained/installer/pack.sh arch/arm64/boot/Image "$v" "$(LC_ALL=C date '+%-d %B %Y')" "Unchained9810-$v.zip" $o/ext4.img $o/erofs.img
