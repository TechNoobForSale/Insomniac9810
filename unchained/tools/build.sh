#!/bin/sh
# builds the phone's test program with Ubuntu's clang 18 and the NDK's headers and libraries (r27c)
N=${NDK_SYS:?the llvm/prebuilt/linux-x86_64 folder of an Android NDK r27c}
cd "$(dirname "$0")" || exit 1
T="--target=aarch64-linux-android30 --sysroot=$N/sysroot"
clang-18 $T -O2 -Wall -Wextra -Wno-unused-parameter -c -o /tmp/n9bw.o n9bw.c &&
clang-18 $T -O2 -Wall -Wextra -mgeneral-regs-only -c -o /tmp/n9data.o n9data.c &&
# the data check must not use a single vector register
if llvm-objdump-18 -d --no-show-raw-insn /tmp/n9data.o | grep -qE '[[:space:],{](v[0-9]+\.|[qdsbh][0-9]+[],[:space:]])'; then echo "n9data.o uses vector registers"; exit 1; fi &&
clang-18 $T -resource-dir $N/lib/clang/18 --rtlib=compiler-rt --unwindlib=none -fuse-ld=lld -s -o n9bw /tmp/n9bw.o /tmp/n9data.o -lEGL -lGLESv3
