# Building

Tested on Ubuntu 24.04 with **Clang 19.0.1 from Android NDK r28c**. It has PGO, BOLT, LTO and the learned register allocator (MLGO) that this kernel's options need. Clang 18 builds it too, without some of them.

```
export NDK=/path/to/android-ndk-r28c
./unchained/build.sh
```

The script makes the config out of `exynos9810_defconfig` and `exynos9810-crownlte_defconfig`, builds `Image` and two device trees (for ext4 and for erofs), and packs `Unchained9810-<version>.zip` with the installer.

* The compiler options (47 `-mllvm` lines, Polly, `-mcpu=exynos-m3`) are xxmustafacooTR's. They are worth about 10 % in CPU benchmarks.
* `CONFIG_LOCALVERSION` in `exynos9810_defconfig` holds the name and version.
* The kernel's command line (`CONFIG_CMDLINE`) is part of the Image. `custom_enforcing=0` is the SELinux mode, which the installer changes in place.

## Tests

None of them needs a phone. They are in [`unchained/tests`](../tests):

| Folder | What it checks |
|---|---|
| `heat` | HeatGuard's own source against a model of the phone's heat, with flickering sensors. Shows the temperature, the steps and the RAM clock second by second |
| `gpu` | the GPU's table code against a copy of the power firmware's memory |
| `ram` | the RAM driver in a QEMU machine, with fake PLLs and a fake power firmware |
| `regs` | no program's vector registers change while others start (the `strrchr()` bug) |
| `../installer/test` | the whole installer with its menus, in an emulated recovery |

`gpu` and `ram` need an image of the power firmware's memory from your own phone. It belongs to Samsung and isn't here.
