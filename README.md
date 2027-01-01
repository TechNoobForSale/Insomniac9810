# Unchained9810

**Kernel for the Samsung Galaxy Note 9 with Exynos 9810 (SM-N960F), with a real RAM, crossbar and GPU overclock. Based on [xxTR v46](https://github.com/xxmustafacooTR/exynos-linux-stable) by xxmustafacooTR. With everything needed to bring it to other Exynos 9810 kernels.**

| | Stock | Unchained9810 1.0.0 | Measured |
|---|---|---|---|
| **RAM** (LPDDR4X) | 1794 MHz | **2106 MHz** | no wrong bit in 611 GB. CPU copy +17 %, delay -6 % |
| **Crossbar** (the road between CPU, GPU and RAM) | 1066 MHz | **1166 MHz** | with the RAM: GPU writes **+23 %**, GPU reads +5 % |
| **GPU** (Mali-G72 MP18) | 572 MHz | nine new steps: **650, 682.5**, 728, 767, 812.5, 851.5, 910, 949, 1053 | all of them real, counted by the GPU itself. 650 and 682.5 run 3DMark, above 700 no phone is stable yet |
| **Big cores** | 2704 MHz | up to 2886, chosen by you | |
| **Little cores** | 1794 MHz | up to 2002, chosen by you | |
| **Heat** | big jumps down from about 80 °C | HeatGuard: single steps at a temperature you choose, 60 to 103 °C | holds 70 °C within 1 °C, and the RAM stays fast |

**3DMark Wild Life: 2739 → 3146 (+14.9 %)**, from GPU 598 MHz with stock RAM to GPU 682.5 MHz with everything on. RAM and crossbar alone bring +4.5 %. [All results](unchained/docs/overclock.md#7-what-it-brings)

> **Tested on one phone.** Every chip is different. An overclock that is stable on mine can crash yours or damage files. Nothing here comes with a warranty.

## Read this first

* **Galaxy Note 9 with Exynos only, Android 12 or newer.** No other kernel has to be installed first. S9 and S9+ have the same chip, but nobody has tried it there.
* The phone always starts at stock CPU and GPU clocks. RAM and crossbar switch on by themselves 90 seconds after the start, and stay off after a crash.
* Magisk stays. SELinux is permissive unless you choose something else in the installer, because Noble ROM needs that.
* Kernel, apps and benchmarks go on showing 1794 MHz RAM. That is only the name of the step. The real clock is in `/sys/kernel/unchained/clocks`.

## Contents

| | |
|---|---|
| [**Install and use**](unchained/docs/install-and-use.md) | flashing, way back, shell commands, all control files |
| [**How the overclock works, and how to reproduce it**](unchained/docs/overclock.md) | the power firmware, RAM timings, crossbar, GPU rows, HeatGuard, mistakes, open questions |
| [Building](unchained/docs/building.md) | compiler, options, tests |
| [Port for Cadenza](unchained/port-for-cadenza) | RAM and crossbar as one patch for another Exynos 9810 kernel |
| [tools](unchained/tools), [analysis](unchained/analysis), [tests](unchained/tests), [lab](unchained/lab), [installer](unchained/installer) | test programs for the phone, scripts for the firmware, offline tests, the first test module, the zip |

The kernel's own parts are in [`unchained_ram.c`](drivers/soc/samsung/unchained_ram.c), [`unchained_heat.c`](drivers/soc/samsung/unchained_heat.c), [`unchained.c`](drivers/soc/samsung/unchained.c), [`fvmap.c`](drivers/soc/samsung/cal-if/fvmap.c) and [`gpex_unchained.c`](drivers/gpu/arm/exynos/frontend/gpex_unchained.c).

## The short version

1. Linux doesn't set these clocks. A small processor with its own firmware (**ACPM**) does, from tables in its SRAM that Linux can read **and write**.
2. The RAM crashed at every other clock because **timings, latencies and training have to fit**. Samsung's faster rows are never trained, so the trained 1794 row is rewritten in place, with timings calculated in nanoseconds. The formulas give Samsung's own rows back bit by bit.
3. The crossbar moves to a clock generator that nobody else uses.
4. The GPU gets real rows in the firmware's table, with their own voltages. Custom clocks used to crash because the firmware never applied a voltage for them.
5. The big cores decide how fast the RAM runs. HeatGuard holds the RAM at the top while it slows the CPU down.

## What isn't here

No firmware and no dumps: they belong to Samsung. The scripts work with the ones from your own phone.

## Credits

* **[xxmustafacooTR](https://github.com/xxmustafacooTR)** for the xxTR kernel and its compiler optimizations, which this is built on, and for the installer's design.
* **[RestlessGoose](https://github.com/RestlessGoose)** for the idea of GPU steps above 598 MHz on this phone, and the proof in the [Cadenza kernel](https://github.com/RestlessGoose/cadenza-exynos9810) that 650 MHz works.
* **THEBOSS** for the removal of Samsung's debug code, and all other authors in the commit history.
* [osm0sis](https://github.com/osm0sis/AnyKernel3) for AnyKernel3, [topjohnwu](https://github.com/topjohnwu/Magisk) for Magisk and magiskboot, Ahmad Amarullah for the AROMA Installer.
* The [Unicorn](https://github.com/unicorn-engine/unicorn) project, which made it possible to run the firmware's own code on a PC first.
* **TechNoobForSale** for the idea, the direction and all testing on the phone. Analysis, code and write-up made together with Claude (Anthropic).

License: [GPL-2.0](COPYING), like the Linux kernel.
