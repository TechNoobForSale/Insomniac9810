# RAM and crossbar overclock for the Exynos 9810: port for Cadenza

One patch that adds RAM steps up to **2106 MHz** and crossbar steps up to **1166 MHz** (stock: 1794 and 1066).
It was made on top of Cadenza commit `c3d2bad9b`.

It comes from the Unchained9810 kernel, where it runs on a Galaxy Note 9 (SM-N960F, bootloader N960FXXU9FVH1, 8 GB Samsung LPDDR4X).
**The Cadenza version builds and passes its tests in an emulator. It has not run on a phone yet.** You would be the first.

## Put it in

```
git am 0001-exynos9810-ram-crossbar-oc.patch
```

The option `CONFIG_EXYNOS9810_RAM_OC` is on by default. Nothing else has to be changed, and no device tree either.

## The first start

1. Add `ram_oc_auto=0` to the kernel's command line for the first test. The phone then stays at stock speeds until you ask for a step.
2. Wait 90 seconds after the start (before that a step is only noted, not switched on), then:

```
cat /sys/kernel/unchained/state            # must say "stock"
cat /sys/kernel/unchained/ram_steps        # MHz and the voltage (uV) each step gets
echo 1950 > /sys/kernel/unchained/ram
cat /sys/kernel/unchained/clocks           # real RAM and crossbar clocks in kHz, from the registers
```

3. Go up step by step and test each one under load (3DMark, a memory test), then the crossbar:

```
echo 2106 > /sys/kernel/unchained/ram
echo 1166 > /sys/kernel/unchained/crossbar
echo stock > /sys/kernel/unchained/ram     # back
```

4. Take `ram_oc_auto=0` out again when you are happy. From then on 2106 + 1166 switch on by themselves 90 seconds after the start.

If `state` or the files are missing, look at `dmesg | grep ram_oc`. The driver compares the power firmware's tables with the ones that were analysed, and stays away if anything is different.

## Steps and voltages

The voltage is always *this chip's own stock voltage* plus an offset, so it fits every ASV group.

| RAM | added to the chip's 1794 voltage | on the test phone |
|---|---|---|
| 2106 | +162.5 mV | 900 mV |
| 2054 | +106.25 | 843.75 |
| 2002 | +62.5 | 800 |
| 1950 | +50 | 787.5 |
| 1898 | +31.25 | 768.75 |
| 1846 | +18.75 | 756.25 |

| Crossbar | added to the chip's INT 534 voltage | on the test phone |
|---|---|---|
| 1166 | +25 mV | 818.75 mV |
| 1132 | +18.75 | 812.5 |
| 1100 | +12.5 | 806.25 |

Your own voltage goes behind the speed, in mV: `echo "2106 925" > ram`. Limits: never below the stock voltage, at most 950 mV for the RAM and 900 mV for INT.
On the test phone 2106 still had no errors at 875 mV. 2123 MHz had a bit error even at 925 mV, so 2106 is the last step on purpose.

## What it brings (Note 9, GPU 598 MHz, CPU 1794 MHz)

| | stock | 2106 + 1166 |
|---|---|---|
| 3DMark Wild Life | 2739 (average of 3) | 2862 (average of 3), +4.5 % |
| GPU writes to RAM | | +23 % |
| CPU copy, 8 cores | | +17 % |
| CPU read, 4 big cores only | | **-10 %** |

The last line is real and not solved yet. It comes from the faster crossbar and did not show up in 3DMark's CPU tests.

## Good to know

- **The RAM follows the big cores.** In Samsung's table they only ask for the fastest RAM step from 1794 MHz up. 1690 asks for 1539, 1586 for 1014. The GPU asks for it from 546 MHz up. So a thermal limit on the CPU also slows the RAM down. If you write your own thermal code, hold the RAM with a `PM_QOS_BUS_THROUGHPUT` request of 1794000 meanwhile.
- **Kernel and firmware go on calling the step 1794 MHz.** Only `clocks` shows the real speed.
- **After a crash** the phone stays at stock speeds, and the steps can be chosen again 3 minutes after the start. The driver reads that from `sec_debug.reset_reason` on the command line, which Samsung's bootloader writes.
- **Deep sleep:** it goes back to stock before and comes on again after. This is the part with the least testing on a real phone.
- Percent margins for MIF and INT are only remembered while a step is on, and come back with the stock row.
- **Your 640 MHz display step (2ca67af6b) runs at 534 MHz with this patch.** That step is the only user of PLL_SHARED3, and the patch sets this PLL to up to 1166 MHz for the crossbar. `cal_dfs_set_rate()` in `cal-if.c` therefore turns every request above 534 into 534. Devfreq may still show 640. **Don't take that limit out while a faster crossbar step is in use:** the display's bus would get the crossbar's 1166 MHz instead of 640. It is one or the other: 640 for the display, or a faster crossbar. The RAM step alone doesn't need this PLL, but keeping 640 next to it takes a small change in the driver that isn't in this patch.
- **S9 and S9+** have the same chip and firmware design, but 4 or 6 GB, maybe with RAM from another maker. Nobody has tested that. Start with `ram_oc_auto=0` and small steps there, and have a backup of your data: wrong RAM can damage files.

## How it works

Changing only the RAM's clock crashes at once, which is why this never worked before. The power firmware (ACPM) keeps a complete set of values for each speed in its SRAM and loads them by itself at every switch. The driver rewrites the set of 1794 MHz while the RAM waits at 1014:

1. **PLL_MIF:** 26 MHz x M / 3 / 2. 1794 is M 414, 2106 is M 486.
2. **Voltage** of VDD_MIF.
3. **29 words of timings** for the RAM controller, calculated in nanoseconds and rounded up to the new clock (half the RAM clock): tRCD 18, tRPab 21, tRAS 42, tRC 63, tRRD and tRTP 7.5, tFAW 30, tWTR 10, tRFCab 180, tRFCpb 90. The same formulas give Samsung's own rows back bit by bit, and the driver checks that at every start.
4. **Latencies:** RL 36, WL 16, nWR 34 stay as at 1794 MHz. Mode registers, controller and PHY have to agree here, otherwise the phone freezes.
5. **The ratio** between RAM and crossbar.
6. **The crossbar** (CLKCMU_CORE_BUS) moves from a shared 1066 MHz clock to PLL_SHARED3, which is free. It lives on VDD_INT, so INT is held at 534 MHz and gets the extra voltage.

All of this is in the SRAM only. A restart loads the original values again.

Code: `drivers/soc/samsung/exynos9810-ram-oc.c`. Licence: GPL-2.0, like the kernel.
