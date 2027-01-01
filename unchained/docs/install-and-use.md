# Install and use

## What you need

* A **Galaxy Note 9 with Exynos** (SM-N960F). The installer refuses other phones. The Snapdragon models are completely different. On the Korean SM-N960N, xxTR v46 has to be installed first, because nobody has tried our device tree there.
* **Android 12 or newer**, and a ROM that runs with xxTR's "LATEST" kernel, like Noble ROM 2.A and newer. Tested with Noble ROM 2.B (Android 12, One UI 4.1). The installer refuses older Android versions.
* **No other kernel has to be installed first.** The zip brings its kernel and its device tree. Only the ramdisk of your boot image stays in use, and that is why Magisk survives.
* TWRP, and a **backup of the boot partition** made there. It is your way back.

## Install

1. Copy `Unchained9810-1.0.0.zip` to the phone and start TWRP: switch the phone off, connect it to a computer with a cable, then hold Volume Up + Bixby + Power.
2. Back up *Boot*.
3. Install the zip. In the menus, leave SELinux on **Permissive** unless your ROM starts with enforcing. Noble ROM and other ported ROMs don't start without it.
4. Restart.

If the phone doesn't start: back to TWRP, restore *Boot*.

The device tree names the file system of the system, vendor and odm partitions. The zip holds one for ext4 and one for erofs, and the installer reads the partitions themselves to choose. If they are mixed, it keeps an installed xxTR device tree, or stops.

The installer also looks at the start script that xxTR's installer wrote (`/odm/etc/init/init.services.rc`). Only the lines that raise the CPU clocks at every start are taken out. The original is kept as `/odm/etc/init.services.rc.xxTR`.

## What happens after the start

| | At the start | Later |
|---|---|---|
| Big cores | up to 2704 MHz, with Samsung's hotplug limits (2314 for two, 1794 for three and four) | up to 2886, chosen by you |
| Little cores | 455 to 1794 MHz | 208 to 2002, chosen by you |
| GPU | up to 572 MHz | up to 1053, chosen by you |
| RAM | 1794 MHz | **2106 by itself after 90 seconds** |
| Crossbar | 1066 MHz | **1166 by itself after 90 seconds** |
| HeatGuard | 98 °C | 60 to 103, chosen by you |

**After a crash** RAM and crossbar stay at stock. You can switch them on again by hand 3 minutes after the start.

With four big cores at 2314 MHz the test phone switches itself off under load, because the battery can't deliver the current. That isn't a fault of the clock itself.

## Control it

The Unchained app has a page for all of this. Without it, [`unchained.sh`](../tools/unchained.sh) does the same from a shell:

```
adb push unchained.sh /data/local/tmp/
adb shell su -c "sh /data/local/tmp/unchained.sh"                    what runs now
adb shell su -c "sh /data/local/tmp/unchained.sh ram 2054"           a RAM step
adb shell su -c "sh /data/local/tmp/unchained.sh ram 2106 925"       with a voltage in mV
adb shell su -c "sh /data/local/tmp/unchained.sh crossbar 1100"
adb shell su -c "sh /data/local/tmp/unchained.sh ram stock"
adb shell su -c "sh /data/local/tmp/unchained.sh gpu 650"
adb shell su -c "sh /data/local/tmp/unchained.sh heat 90"
adb shell su -c "sh /data/local/tmp/unchained.sh watch"              a live table and a log
```

What you set is gone after a restart.

## The files

`/sys/kernel/unchained/`

| File | Read | Write |
|---|---|---|
| `version` | the kernel's version | |
| `ram`, `crossbar` | `2106 900000`: MHz and microvolts | `2106`, `2106 900` (mV or uV), `stock` |
| `ram_steps`, `crossbar_steps` | all steps with their voltages, fastest first | |
| `clocks` | the real RAM and crossbar clocks in kHz, from the PLLs | |
| `state` | what the driver does, what really runs, and why the phone restarted last | |
| `heat` | temperature, highest temperature, limit and steps for big, little and GPU | anything: starts the highest values again |
| `heat_limit` | 98 | 60 to 103 |

`/sys/kernel/gpu/`

| File | |
|---|---|
| `gpu_max_clock`, `gpu_min_clock` | your limits in MHz. Nothing else can undo them |
| `gpu_real_clock` | asked for, made by the PLL, counted by the GPU (kHz) |
| `/sys/devices/platform/17500000.mali/volt_table` | `kHz uV` per step. Write one line the same way |

Limits that no write can pass: RAM 950 mV, VDD_INT 900 mV, GPU 1050 mV.

Words for the kernel's command line: `unchained_ram_auto=0` leaves RAM and crossbar at stock until you ask, `unchained_gpu_steps=0` leaves the GPU's table as it was.

## If something is wrong

* **A wrong RAM step can damage files**, not only crash the phone. Use the steps as they are, and go down a step at the first odd thing.
* Every chip is different. If 2106 isn't stable on yours, try 2054 or a bit more voltage.
* `unchained.sh watch` and its log in `/data/local/tmp/unchained-watch.txt` are the best thing to send along with a report.
