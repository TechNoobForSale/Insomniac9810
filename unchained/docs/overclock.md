# How the overclock works, and how to reproduce it

This is the whole road from "changing the RAM clock crashes at once" to a stable 2106 MHz on the Exynos 9810, with every number you need to do it again on your own kernel. It also covers the crossbar, the GPU and HeatGuard.

All values come from **one** Galaxy Note 9 (SM-N960F, bootloader N960FXXU9FVH1, 8 GB Samsung LPDDR4X). Voltages differ from chip to chip, so they are always given as an addition to the chip's own stock voltage as well.

## Contents

1. [Who sets the clocks](#1-who-sets-the-clocks)
2. [RAM: why it always crashed](#2-ram-why-it-always-crashed)
3. [RAM: the recipe](#3-ram-the-recipe)
4. [The crossbar](#4-the-crossbar)
5. [The GPU](#5-the-gpu)
6. [HeatGuard, and how the CPU drags the RAM down](#6-heatguard-and-how-the-cpu-drags-the-ram-down)
7. [What it brings](#7-what-it-brings)
8. [Do it yourself, step by step](#8-do-it-yourself-step-by-step)
9. [Mistakes, and what they teach](#9-mistakes-and-what-they-teach)
10. [Open questions](#10-open-questions)

## 1. Who sets the clocks

Not Linux. A small Cortex-M processor called **ACPM** ("APM") does, with its own firmware. Linux only sends it a message like "RAM to 1794000 kHz". The firmware then looks the speed up in a table in its SRAM and sets PLL, dividers, voltage and timings by itself.

The SRAM is at physical address **0x02039000** (0x30000 bytes), and Linux can read **and write** it with a plain `ioremap()`. That is the door to everything here.

| SRAM offset | What |
|---|---|
| 0x1d300 | the speed table (Samsung calls it `fvmap`): for each domain the rows with clock, voltage, PLL word and selectors |
| 0x1dc00 | the RAM parameters: a directory of 16-byte entries (key, offset, words per row, rows) |
| 0x1dc00 + entry 0xb0 | RAM controller timings, 29 words per row |
| 0x1dc00 + entry 0xe0 | RAM PHY, 8 words per row. Word 0 is `MHz << 20 \| read latency << 16 \| 0x1f80` |
| 0x1dc00 + entry 0xf0 | the mode registers of the RAM chips |
| 0x1ec00 | training results, per channel, lane, rank and row |
| 0x19448 | the code that switches the RAM. The driver compares its first words, to be sure that it talks to the firmware it was made for |

**Find the rows through the header's offsets**, never by fixed addresses: `unchained_ram.c`, function `find_tables()`, shows how, and refuses to work if a single stock value is different from the expected one.

The RAM has eleven usable rows: 2094, 2093, 2002, 1794, 1539, 1352, 1014, 845, 676, 546 and 421 MHz. Samsung only uses 1794 and below.

## 2. RAM: why it always crashed

Older kernels could ask for 2002 or 2093 MHz, or write another PLL value, and the phone died at once. There are three reasons, and each one alone is enough:

* **The training data of the rows above 1794 is empty.** The bootloader trains the RAM for 1794 and below. The rows 2002, 2093 and 2094 hold zeros for all four channels. So those rows can't be used at all.
* **Timings are counted in clock cycles.** tRCD 18 ns is 17 cycles at 1794 MHz (controller clock 897 MHz), but 19 at 2106. With a higher clock and old cycle counts, every delay gets too short. More voltage doesn't help against that.
* **Latencies must agree in three places**: in the mode registers of the RAM chips, in the controller's timings and in the PHY. If one of them belongs to another setting, the phone freezes at the switch.

So we keep the row that is trained, **1794**, and rewrite it in place. Kernel, firmware and every app go on calling it 1794, but it runs at the new speed.

## 3. RAM: the recipe

Do this while the RAM runs on another row (we hold it at 1014 MHz with a PM QoS maximum), and write a memory barrier before you let it go back.

**1. The clock.** `RAM = 26 MHz x M / P / 2^S / 2`, with P = 3 and S = 0. The PLL word is `M << 16 | P << 8 | S`.

| RAM | 1794 | 1846 | 1898 | 1950 | 2002 | 2054 | **2106** | 2123 |
|---|---|---|---|---|---|---|---|---|
| M | 414 | 426 | 438 | 450 | 462 | 474 | **486** | 490 |

P isn't 3 in every row: the 1539 row has P = 5. Reading a clock with a fixed 3 shows "2565 MHz" there.

**2. The voltage** (VDD_MIF), added to the chip's own 1794 voltage:

| RAM | 1846 | 1898 | 1950 | 2002 | 2054 | **2106** |
|---|---|---|---|---|---|---|
| added | +18.75 mV | +31.25 | +50 | +62.5 | +106.25 | **+162.5** |
| test phone (stock 737.5) | 756.25 | 768.75 | 787.5 | 800 | 843.75 | **900** |
| lowest that was tried, still without an error | | | | 775 | 818 | 875 |

**3. The timings.** The controller runs at half the RAM clock. Each time below is divided by that period and rounded **up**:

| tRCD | tRPab | tRAS | tRC | tRTP | tRRD | tFAW | tWTR | tRFCab | tRFCpb | derated |
|---|---|---|---|---|---|---|---|---|---|---|
| 18 ns | 21 | 42 | 63 | 7.5 | 7.5 | 30 | 10 | 180 | 90 | + 1.875 |

With these times and the latencies below, the formulas give **Samsung's own rows back bit by bit**, all 29 words of five rows. That is the proof that they are right, and the driver repeats it at every start (`check_formulas()`). The code that turns the times into words is `make_words()`.

**4. The latencies stay those of 1794:** read latency 36, write latency 16, nWR 34, mode registers 1 and 2 = 0x6e and 0x36. Where they appear in the controller's words:

| Word | Bits | Value |
|---|---|---|
| 0 | 23:16 | write latency / 2 |
| 24 | 15:8 | write latency / 2 |
| 25 | 7:0 | write latency / 2 - 1 |
| 1 | 31:24 | nWR / 2 |
| PHY word 0 | 19:16 | write latency / 2 + 1 |
| 24 | 7:0 | read data is fetched after read latency / 2 + 6.5 ns + 1 clock |

**5. The PHY's own MHz number stays at 1794.** Raising it looks right and is wrong. The Exynos 8895 and 9611 behave the same way.

**6. The ratio.** The table holds the ratio of crossbar to RAM clock for each row (stock 1000 : 841). It has to fit the new clocks.

**The wall:** 2106 MHz had 0 wrong bits in 611 GB and 4258 speed changes. 2123 MHz had one wrong bit in 640 GB even at 925 mV. So the edge is timing or training, not voltage, and 2106 is the last step on purpose.

## 4. The crossbar

The crossbar (`CLKCMU_CORE_BUS`) is the road between CPU, GPU and RAM. A faster RAM alone brings little if the road stays the same. It is part of the same firmware row: selector bytes choose its source.

| Source | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
|---|---|---|---|---|---|---|---|---|
| MHz | **1066 (stock)** | 932.75 | 800 | 621.8 | 672 | 533 | PLL_SHARED3 | PLL_MMC |

All sources but the last two are shared with half of the chip. **PLL_SHARED3 is free**: its only other user is the display's bus at a 640 MHz step that Samsung's device tree never reaches. So:

1. Lock PLL_SHARED3 to the new clock: `2 MHz x M` with P = 13, S = 0. 1066 is M 533, 1100 is 550, 1132 is 566, **1166 is M 583**. The firmware never locks it again by itself, so this has to happen before the row uses it.
2. A PLL without a user is asleep and doesn't lock. Force it on for the relock (CON0 + 0x48 = 2), or the phone freezes at the switch.
3. Point the 1794 row's crossbar selector to source 6 and fix the ratio.
4. Its voltage is VDD_INT: hold INT at 534 MHz and raise that row: +12.5 mV for 1100, +18.75 for 1132, **+25 for 1166** (818.75 mV on the test phone, where 793.75 also ran without an error).
5. Hold the display's bus at 534 MHz or below, so that nobody else touches the PLL.

Registers: CMU_TOP is at 0x1a240000, PLL_SHARED3 CON0 at +0x2a0, the crossbar's selector at +0x102c and its divider at +0x1828.

## 5. The GPU

The firmware's GPU table ends at 598 MHz. A request for any other clock counts as the 598 row. That is why "custom" clocks ran with a wrong voltage and crashed somewhere between 650 and 872 MHz: a request for the speed that the GPU already has does nothing, **not even the voltage**.

We don't relock the PLL behind the firmware's back. The GPU gets **real rows**:

1. Copy the GPU's rows to a free area of the table (offset 0x15c0, checked to be zero) with the new ones on top, and point the header to it.
2. `MHz = 26 x M / P / 2^S`, oscillator 600 to 1200 MHz. New rows use P 4, S 0. Samsung's 598 is P 4, M 184, **S 1**: always write the whole word, because a wrong S doubles the clock.
3. Voltage = the chip's own 598 voltage plus an offset.

| MHz | 650 | 682.5 | 728 | 767 | 812.5 | 851.5 | 910 | 949 | 1053 |
|---|---|---|---|---|---|---|---|---|---|
| M | 100 | 105 | 112 | 118 | 125 | 131 | 140 | 146 | 162 |
| added to the 598 voltage (mV) | 25 | 37.5 | 62.5 | 81.25 | 106.25 | 125 | 168.75 | 193.75 | 287.5 |
| test phone (598 = 718.75) | 743.75 | 756.25 | 781.25 | 800 | 825 | 843.75 | 887.5 | 912.5 | 1006.25 |

**These voltages are estimates.** 650 and 682.5 run 3DMark Wild Life on the test phone. 728 finishes some runs, but it isn't stable on either of the two phones that tried it, and more voltage didn't help. The steps above are there to be explored.

`/sys/kernel/gpu/gpu_real_clock` shows three numbers: what was asked for, what the PLL makes, and what the GPU **counted**. If they agree, the clock isn't fake.

## 6. HeatGuard, and how the CPU drags the RAM down

Samsung's thermal code starts at about 80 °C and drops the clocks in big jumps. HeatGuard replaces it: nothing happens below the limit (98 °C, adjustable from 60 to 103), and above it CPU and GPU lose single steps until the temperature holds.

* The hot spot can jump by 20 °C in a fraction of a second, so it looks ahead. It compares two averages (0.1 and 0.4 s), because the sensors always flicker by 1 to 3 °C.
* If giving a step back makes it too hot again, it waits twice as long before the next try (0.5 to 16 s).
* Samsung's own limits move up to 104 °C and above, and the hardware switches off at 115 °C as always.

**The big cores choose the RAM's speed.** Samsung's table asks for 1794 MHz RAM only from 1794 MHz CPU up:

| Big cores | 1794 and up | 1690 | 1586 | 1469 | 1261 |
|---|---|---|---|---|---|
| RAM | 1794 (our 2106) | 1539 | 1014 | 845 | 676 |

So a thermal limit of two small CPU steps halves the RAM. HeatGuard holds the RAM at the top with a `PM_QOS_BUS_THROUGHPUT` request while it limits the CPU or the GPU.

## 7. What it brings

CPU held at 1794 MHz, screen at HD+. Single runs of 3DMark swing by about 3 %.

| 3DMark Wild Life | Score | |
|---|---|---|
| GPU 598, stock RAM 1794 and crossbar 1066 | 2739 | average of 3 |
| RAM 2106 + crossbar 1166 | 2862 | average of 3, **+4.5 %** |
| the same with GPU 650 | 2999 | average of 2, **+9.5 %** |
| the same with GPU 682.5 | **3146** | one run, **+14.9 %** |

| Memory speed against stock | RAM 2106 | RAM 2106 + crossbar 1166 |
|---|---|---|
| GPU write | +15.9 % | **+23.0 %** |
| GPU copy | +11.7 % | +11.9 % |
| GPU read | +2.3 % | +5.4 % |
| CPU copy, 8 cores | +17.9 % | +16.7 % |
| CPU write, 8 cores | -0.2 % | +9.6 % |
| CPU read, 8 cores | +0.5 % | +3.1 % |
| CPU read, 4 big cores only | +0.4 % | **-10.3 %** |
| delay | -6.0 % | -6.4 % |

Measured with [`n9bw`](../tools/n9bw.c). The one loss is real and not understood yet, see [open questions](#10-open-questions).

## 8. Do it yourself, step by step

**On a phone with this kernel**: everything is in `/sys/kernel/unchained`, see [install and use](install-and-use.md).

**In another Exynos 9810 kernel**: [port-for-cadenza](../port-for-cadenza) is a single patch with one driver file, made for RestlessGoose's Cadenza kernel. It should go onto any 4.9 kernel of this phone with small changes. What it needs around it:

* `fvmap.c`: the percent margins for MIF and INT must leave the row alone while a step is active
* the display bus limit
* nothing in the device tree

**For another phone, or from zero:**

1. **Dump before you touch anything.** You need the boot image, the bootloader (it holds the ACPM firmware) and the SRAM's contents from the running phone. These belong to Samsung, keep them for yourself.
2. **Run the firmware on the PC.** [`emu_mif.py`](../analysis/emu_mif.py) runs the original switch code in the Unicorn emulator and prints each register it writes. `emu_cmp.py` shows what two speeds do differently. That is how the table above was found, and how a new row can be tried without a phone.
3. **Find your timings**: put your rows into [`ram_timing.py`](../analysis/ram_timing.py). If the formulas give the stock rows back bit by bit, you may trust them for a new clock. If they don't, stop and find out why.
4. **Check that the row you change is trained.** Zeros in the training area mean no.
5. **Rewrite the row while the RAM is elsewhere**, read everything back, and only then switch.
6. **Start at stock.** Write the stock values with your own code first. Then change one thing at a time: voltage, then timings at the stock clock, then the clock in small steps.
7. **Read the real clock from the PLL** (`clocks`), not from cpufreq or devfreq. Those repeat what you asked for.
8. **Test like this at every step:** fill a few hundred MB with a pattern and compare it, switch the speed a few thousand times meanwhile, then a 3D benchmark. Hundreds of GB without a wrong bit, not a few.
9. **Nothing from the boot on.** Switch the overclock on a good while after the start (90 s here) and never after a crash, otherwise a bad value becomes a boot loop. The bootloader tells the kernel why the phone restarted: `sec_debug.reset_reason` on the command line, 1 to 6 and 10 are crashes.
10. **Go back to stock before deep sleep and before a restart.** The firmware uses the fastest row as a reference when it sets the RAM up again.

## 9. Mistakes, and what they teach

* **A slip in the units asked for 26 MHz instead of 936.** That time it was an underclock. Since then every path that writes a clock or a voltage has hard upper limits of its own.
* **"Wrong data at stock speed" wasn't the RAM.** xxTR's kernel had ARM's user space version of `strrchr()`, which uses vector registers without saving them. Starting a program damaged the registers of another one on the same core. Fixed here, and worth fixing in any kernel that has it.
* **The low CPU score wasn't the compiler.** It was Samsung's debug code. THEBOSS's commit that removes it brought 3DMark Sling Shot's CPU score from 3216 to 3547.
* **A benchmark run isn't a measurement.** Hours of theories about a "slow GPU" ended with nine runs that showed a 3 % swing.

## 10. Open questions

* **Why four big cores read 10 % slower with a faster crossbar** (14.0, 12.6 and 11.0 GB/s at 932, 1066 and 1166 MHz). The pattern is exact and repeatable. It didn't show up in 3DMark's CPU tests.
* **Why the GPU isn't stable from about 700 MHz**, whatever the voltage.
* **Deep sleep** has had the least testing of all parts.
* **S9 and S9+**: same chip and firmware design, but other RAM sizes and maybe makers. Nobody has tried it there.
