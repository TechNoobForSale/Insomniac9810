// SPDX-License-Identifier: GPL-2.0
/*
 * Unchained9810 kernel: a faster top step for the RAM and for the crossbar
 * (CLKCMU_CORE_BUS, the road from the CPU and the GPU to the RAM).
 *
 * The power firmware (ACPM) switches the RAM by itself. At every switch it looks
 * up the RAM's PLL, its voltage, the RAM controller's timings, the crossbar's
 * clock source and the ratio of both clocks in its SRAM. This driver changes the
 * row of 1794 MHz while the RAM runs at a slower one. Row, name and training
 * stay the same: kernel and firmware go on calling it 1794 MHz. A restart brings
 * everything back, because the bootloader loads the SRAM again.
 *
 * In /sys/kernel/unchained:
 *   ram		"2106" or "2106 900" (MHz, mV or uV), "stock". Reads back MHz and uV
 *   ram_steps		what can be chosen: MHz and the voltage it gets by default
 *   crossbar		"1166" or "1166 818750", "stock"
 *   crossbar_steps
 *   state		is it on, and if not, why
 *   clocks		what RAM and crossbar really run at now, from the clock registers
 *
 * The phone always starts with stock speeds. BOOT_WAIT seconds later the chosen
 * steps are switched on, unless the last run ended with a crash. What is written
 * before that only changes the choice. Every later write is carried out at once.
 */
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/kobject.h>
#include <linux/mutex.h>
#include <linux/pm_qos.h>
#include <linux/reboot.h>
#include <linux/suspend.h>
#include <linux/sysfs.h>
#include <linux/workqueue.h>

#include <dt-bindings/clock/exynos9810.h>
#include <soc/samsung/cal-if.h>
#include <soc/samsung/unchained.h>

#ifndef ACPM_PA			/* the emulator has them elsewhere */
#define ACPM_PA		0x02039000	/* the firmware's SRAM */
#define CMU_TOP_PA	0x1a240000
#define CMU_MIF_PA	0x1b800000	/* of RAM channel 0 */
#endif
#define ACPM_SIZE	0x30000
#define SWITCH_CODE	0x19448		/* its RAM switch routine */
#define FVMAP		0x1d300
#define PARAMS		0x1dc00		/* RAM timings, directory at +0xb0 */
#define TRAINING	0x1ec00

/* rows of the speed table */
#define ROW_2093	1
#define ROW_2002	2
#define ROW_TOP		3		/* 1794000 kHz, the fastest one in use */
#define ROW_SAFE	6		/* the RAM waits here during a change */
#define SAFE_KHZ	1014000
#define ROWS		11
#define TIMING_WORDS	29
#define STOCK_DELAY	6		/* number of the RAM chips' delay setting, mode register 2 bits 2:0 */
#define LATE_DELAY	7
#define MR1(d)		((d) == LATE_DELAY ? 0x17e : 0x16e)	/* as in the rows of 2002 and 1794 MHz */
#define MR2(d)		((d) == LATE_DELAY ? 0x23f : 0x236)
#define PHY(mhz, d)	((mhz) << 20 | ((d) + 3) << 16 | 0x1f80)	/* its MHz has to stay at 1794 */

/* clock registers: CMU_TOP */
#define LOCK_SHARED3	0x0010
#define PLL_SHARED0	0x0120
#define PLL_SHARED1	0x01a0
#define PLL_SHARED2	0x0220
#define PLL_SHARED3	0x02a0
#define PLL_SHARED4	0x0320
#define PLL_MMC		0x03a0
#define MUX_CORE	0x102c
#define MUX_DPU		0x1048		/* 0: PLL_SHARED3, only at the display's 640 MHz */
#define DIV_CORE	0x1828
#define PLL_MIF		0x0120		/* in CMU_MIF of channel 0 */
#define PLL_ON		BIT(31)
#define PLL_LOCKED	BIT(29)
#define PLL_OUT		BIT(4)		/* 0: the 26 MHz oscillator comes out instead */
#define PLL_BUSY	BIT(7)
/* PLL + 0x48, who starts it. Written like the firmware does it (0x19004) */
#define CTL		0x48
#define CTL_KEEP	0xcffffffc
#define CTL_AUTO	0x10000001	/* whoever needs its clock. It sleeps without one, and has no lock */
#define CTL_ON		0x00000002

#define FROM_SHARED3	6		/* the crossbar's clock source */
#define S3_P		13		/* 2 MHz per step of M */
#define S3_STOCK_M	320

#define KHZ(m)		((m) * 13000 / 3)	/* RAM clock of PLL_MIF = P3 M S0 */
#define STOCK_M		414
#define STOCK_KHZ	1794000
#define STOCK_ROAD	1066
#define INT_KHZ		534000
#define STEP_UV		6250
#define MAX_RAM_UV	950000		/* the limit of the supply in the device tree */
#define MAX_INT_UV	900000

#define BOOT_WAIT	90
#define CRASH_WAIT	180		/* longer, so that an app can't repeat the crash at once */

/* uV: this much above the chip's own voltage for its fastest stock speed */
struct step {
	u32 mhz, uV;
};
static const struct step ram_steps[] = {
	{ 2106, 162500 }, { 2054, 106250 }, { 2002, 62500 }, { 1950, 50000 },
	{ 1898,  31250 }, { 1846,  18750 }, { 1794, 0 },
};
static const struct step road_steps[] = {
	{ 1166, 25000 }, { 1132, 18750 }, { 1100, 12500 }, { STOCK_ROAD, 0 },
};

struct setting {
	u32 ram, ram_uV;	/* MHz */
	u32 road, int_uV;
};

static void __iomem *sram, *cmu, *mif;
static u32 a_pll, a_volt, a_gear, a_tab, a_time, a_int, a_phy, a_mr;	/* SRAM offsets */
static u32 stock_gear, stock_time[TIMING_WORDS];
static u8 stock_src;
static u32 stock_s3;		/* PLL_SHARED3 without its lock bit */
static struct setting stock, cur, want;
static struct pm_qos_request ram_max, int_min;
static DEFINE_MUTEX(lock);

static enum { WAITS, READY, FAILED } state = WAITS;
static bool crashed, asleep, broken;
static int last_error;

static u32 rd(u32 off) { return __raw_readl(sram + off); }
static void wr(u32 off, u32 v) { __raw_writel(v, sram + off); }
static u32 rd16(u32 off) { return rd(off & ~3) >> (off & 2) * 8 & 0xffff; }
static u8 rd8(u32 off) { return rd(off & ~3) >> (off & 3) * 8; }

static void wr8(u32 off, u8 v)
{
	u32 s = (off & 3) * 8;

	wr(off & ~3, (rd(off & ~3) & ~(0xffu << s)) | (u32)v << s);
}

static u32 pll_m(void __iomem *reg) { return readl(reg) >> 16 & 0x3ff; }
/*
 * What the RAM runs at, kHz: 26 MHz x M / P / 2^S / 2. P is 3, only 1539 MHz has 5.
 * Below 1014 MHz the RAM gets its clock from elsewhere and this PLL is off.
 */
static u32 ram_khz(void)
{
	u32 v = readl(mif + PLL_MIF), m = v >> 16 & 0x3ff, p = v >> 8 & 0x3f;

	return m && p ? 13000 * m / p >> (v & 7) : cal_dfs_cached_get_rate(ACPM_DVFS_MIF);
}
static u32 pll_khz(u32 off)
{
	u32 v = readl(cmu + off), p = v >> 8 & 0x3f;

	return p ? 26000 / p * (v >> 16 & 0x3ff) / (1 << (v & 7)) +
		26000 % p * (v >> 16 & 0x3ff) / p / (1 << (v & 7)) : 0;
}

static u32 road_khz(void)
{
	u32 f, src = readl(cmu + MUX_CORE) & 7;

	switch (src) {
	case 0: f = pll_khz(PLL_SHARED0) / 2; break;
	case 1: f = pll_khz(PLL_SHARED1) / 2; break;
	case 2: f = pll_khz(PLL_SHARED2); break;
	case 3: f = pll_khz(PLL_SHARED1) / 3; break;
	case 4: f = pll_khz(PLL_SHARED4); break;
	case 5: f = pll_khz(PLL_SHARED0) / 4; break;
	case 6: f = pll_khz(PLL_SHARED3); break;
	default: f = pll_khz(PLL_MMC);
	}

	return f / ((readl(cmu + DIV_CORE) & 15) + 1);
}

static u32 ram_m(u32 mhz) { return DIV_ROUND_CLOSEST(mhz * 3, 13); }

/* crossbar against RAM controller, thousandths, as in Samsung's rows */
static u32 gear(const struct setting *s)
{
	u32 half = KHZ(ram_m(s->ram)) / 2;

	if (s->ram == stock.ram && s->road == STOCK_ROAD)
		return stock_gear;
	if (half <= s->road * 1000)
		return 1000 | DIV_ROUND_CLOSEST(half, s->road) << 16;

	return DIV_ROUND_CLOSEST(s->road * 1000000, half) | 1000 << 16;
}

/*
 * The RAM controller's timings, calculated as Samsung did: check_formulas() compares
 * with its own rows. Times are rounded up to clocks of the controller, half those of
 * the RAM. What follows the delays the RAM chips are set to (mode registers 1 and 2)
 * has to stay with them, or the controller writes and reads at the wrong moment.
 * Samsung's lower limits for slow speeds are left out: right from 1352 MHz up.
 */
static const struct { u8 read, write, recover, turn, odt; } delays[] = {
	[5] = { 16, 7, 15, 9, 21 }, [STOCK_DELAY] = { 18, 8, 17, 10, 24 }, [LATE_DELAY] = { 20, 9, 20, 12, 25 },
};

static u32 clocks(u32 ps, u32 khz)
{
	return ((u64)ps * khz + 1999999999) / 2000000000;
}

static void make_words(u32 *w, u32 khz, u32 delay)
{
#define C(ps)	clocks(ps, khz)
#define C2(ps)	clocks((ps) * 2, khz)	/* clocks of the RAM */
	u32 wl = delays[delay].write, turn = delays[delay].turn, a = C(7500);
	u32 rd = delays[delay].read + C(6500) + 1;	/* when read data is picked up */
	u32 rr = (delays[delay].read * 2 + C2(3500) + 8 + 2 + C2(7500) + 1) / 2;

	memcpy(w, stock_time, sizeof(stock_time));	/* the others are the same at every speed */
	w[0] = wl << 16 | C(21000) << 8 | C(18000);
	w[1] = delays[delay].recover << 24 | a << 16 | C(63000) << 8 | C(42000);
	w[2] = turn << 24 | C(30000);
	w[4] = C(18000) << 24 | a << 16 | a << 8;
	w[5] = (rd + 1) << 16 | (C2(10000) + C2(5000) + 1) / 2 << 8 | C(10000);
	w[8] = 0x800004 | delays[delay].odt << 8;
	w[9] = C(14000) << 24 | (wl + 5 + turn) << 16 | rr << 8 | (C(30000) + 2);
	w[10] = C(66750) << 24 | C(43875) << 16 | C(22875) << 8 | C(19875);
	w[11] = C(19875) << 8 | C(9375);
	w[12] = w[13] = C(90000) << 16 | C(180000);
	w[14] = C(90000) << 24 | C(90000) << 16 | 8;
	w[15] = a << 24 | 2 << 16 | (a + 2) << 8 | a;
	w[16] = (C(18000) + 2) << 24 | (C(18000) + 2) << 16 | a << 8 | a;
	w[17] = C(187500) + 2;
	w[18] = C(5000000);
	w[21] = (rd + 22) << 24 | rr << 16 | C(100000) << 8 | min(C(250000), 255u);
	w[22] = rr << 24 | (rd + 22) << 16 | (wl + 5 + turn) << 8 | rr;
	w[24] = 1 << 16 | wl << 8 | rd;
	w[25] = rd << 8 | (wl - 1);
#undef C
#undef C2
}

static bool word(u32 off, u32 v, bool write)
{
	if (write)
		wr(off, v);

	return rd(off) == v;
}

/* write the row, or only compare it. The voltages are fvmap.c's business */
static bool row(const struct setting *s, bool write)
{
	u8 src = s->road == STOCK_ROAD ? stock_src : FROM_SHARED3;
	u32 w[TIMING_WORDS];
	bool same = true;
	int i;

	if (s->ram == stock.ram)
		memcpy(w, stock_time, sizeof(w));
	else
		make_words(w, KHZ(ram_m(s->ram)), STOCK_DELAY);
	for (i = 0; i < TIMING_WORDS; i++)
		same &= word(a_time + i * 4, w[i], write);
	same &= word(a_gear, gear(s), write);
	same &= word(a_pll, ram_m(s->ram) << 16 | 0x300, write);
	if (write)
		wr8(a_tab + 4, src);

	return same && rd8(a_tab + 4) == src;
}

static bool shared3_is(u32 v)
{
	return (readl(cmu + PLL_SHARED3) & ~(PLL_LOCKED | PLL_BUSY)) == v;
}

static void shared3_ctl(u32 v)
{
	writel((readl(cmu + PLL_SHARED3 + CTL) & CTL_KEEP) | v, cmu + PLL_SHARED3 + CTL);
}

static bool shared3_start(u32 v)
{
	u32 n;

	writel(v & ~PLL_OUT, cmu + PLL_SHARED3);
	writel((readl(cmu + LOCK_SHARED3) & ~0xfffff) | 150 * S3_P, cmu + LOCK_SHARED3);
	shared3_ctl(CTL_ON);
	for (n = 0; n < 1000 && !(readl(cmu + PLL_SHARED3) & PLL_LOCKED); n++)
		udelay(2);
	if (n == 1000)
		return false;
	writel(v, cmu + PLL_SHARED3);
	for (n = 0; n < 100 && readl(cmu + PLL_SHARED3) & PLL_BUSY; n++)
		udelay(1);

	return n < 100 && shared3_is(v);
}

/*
 * PLL_SHARED3 while nobody uses it: 2 MHz * m. The crossbar may only get it if
 * it really ran at that speed here. The firmware starts it again at every switch
 * and waits for its lock without an end.
 */
static int shared3(u32 m)
{
	u32 v = (stock_s3 & ~0x3ff0000) | m << 16;
	bool ok;

	if (v == stock_s3 && shared3_is(stock_s3))
		return 0;
	/* 640 MHz, and started the way the firmware leaves it: as analysed */
	if (stock_s3 != (PLL_ON | PLL_OUT | S3_STOCK_M << 16 | S3_P << 8) ||
	    (readl(cmu + PLL_SHARED3 + CTL) & ~CTL_KEEP) != CTL_AUTO)
		return -ENXIO;
	if ((readl(cmu + MUX_CORE) & 7) == FROM_SHARED3 || !(readl(cmu + MUX_DPU) & 3))
		return -EBUSY;

	ok = shared3_start(v);
	if (!ok) {
		pr_err("unchained: PLL_SHARED3 doesn't start at %u MHz: %x, control %x\n",
		       m * 2, readl(cmu + PLL_SHARED3), readl(cmu + PLL_SHARED3 + CTL));
		writel(stock_s3 & ~PLL_OUT, cmu + PLL_SHARED3);
		writel(stock_s3, cmu + PLL_SHARED3);
	}
	shared3_ctl(CTL_AUTO);

	return ok ? 0 : -EIO;
}

static bool ram_waits(void)
{
	u32 src = readl(cmu + MUX_CORE) & 7;

	return pll_m(mif + PLL_MIF) == rd(a_pll + (ROW_SAFE - ROW_TOP) * 4) >> 16 &&
		src == rd8(a_tab + (ROW_SAFE - ROW_TOP) * 7 + 4);
}

/* voltages, INT's speed and the row for @s. Only while the RAM waits at ROW_SAFE */
static int change(const struct setting *s)
{
	bool fast = s->road != STOCK_ROAD;
	int ret, n;

	ret = shared3(fast ? s->road / 2 : S3_STOCK_M);
	if (ret)
		return ret;

	ret = s->ram != stock.ram ? fvmap_take_row(ACPM_DVFS_MIF, STOCK_KHZ, s->ram_uV) :
				    fvmap_release_row(ACPM_DVFS_MIF);
	if (ret)
		return ret;
	/* the crossbar lives on VDD_INT: it needs the voltage of INT's top step */
	ret = fast ? fvmap_take_row(ACPM_DVFS_INT, INT_KHZ, s->int_uV) :
		     fvmap_release_row(ACPM_DVFS_INT);
	if (ret)
		return ret;
	pm_qos_update_request(&int_min, fast ? INT_KHZ : PM_QOS_DEVICE_THROUGHPUT_DEFAULT_VALUE);
	for (n = 0; fast && cal_dfs_cached_get_rate(ACPM_DVFS_INT) != INT_KHZ; n++) {
		if (n == 50)
			return -ETIMEDOUT;
		msleep(10);
	}

	if (!row(s, true) || (s->ram != stock.ram && rd(a_volt) != s->ram_uV) ||
	    (fast && rd(a_int) != s->int_uV))
		return -EIO;

	return 0;
}

static int set(const struct setting *s)
{
	int n, ok = 0, ret = 0, back;

	if (broken)
		return -EIO;
	if (!memcmp(s, &cur, sizeof(cur)) && row(&cur, false))
		return 0;

	/* nobody may use the row, or PLL_SHARED3, while they change */
	pm_qos_update_request(&ram_max, SAFE_KHZ);
	for (n = 0; n < 100 && ok < 3; n++) {
		msleep(10);
		ok = ram_waits() && readl(cmu + MUX_DPU) & 3 ? ok + 1 : 0;
	}
	if (ok < 3) {
		ret = -EBUSY;
		goto out;
	}

	ret = change(s);
	if (!ret) {
		cur = *s;
		goto out;
	}
	back = change(&stock);
	cur = stock;
	if (back) {
		/* whatever the row holds now, nobody may use it */
		broken = true;
		pr_err("unchained: the stock row can't be restored (%d), the RAM stays at 1014 MHz\n", back);
		return ret;
	}
out:
	pm_qos_update_request(&ram_max, PM_QOS_BUS_THROUGHPUT_MAX_DEFAULT_VALUE);
	pr_info("unchained: RAM %u MHz %u uV, crossbar %u MHz %u uV: %d\n",
		s->ram, s->ram_uV, s->road, s->int_uV, ret);

	return ret;
}

/* carry out the choice, with lock. If it can't be done, what runs now is the choice */
static int carry_out(void)
{
	int ret = set(&want);

	last_error = ret;
	state = ret ? FAILED : READY;
	if (ret)
		want = cur;

	return ret;
}

static void boot_fn(struct work_struct *work);
static DECLARE_DELAYED_WORK(boot_work, boot_fn);

static void boot_fn(struct work_struct *work)
{
	static int tries;

	mutex_lock(&lock);
	if (crashed) {
		want = stock;
		state = READY;
	} else if (asleep) {
		state = READY;		/* ram_pm() does it */
	} else {
		struct setting choice = want;

		if (carry_out() == -EBUSY && ++tries < 10) {
			want = choice;
			state = WAITS;
			schedule_delayed_work(&boot_work, 10 * HZ);
		}
	}
	mutex_unlock(&lock);
}

/*
 * After deep sleep the firmware sets the RAM up again with the values of the
 * fastest row as a reference. So the phone goes to sleep with stock ones.
 */
static int ram_pm(struct notifier_block *nb, unsigned long event, void *unused)
{
	int ret = NOTIFY_OK;

	mutex_lock(&lock);
	if (event == PM_SUSPEND_PREPARE) {
		asleep = true;
		if (set(&stock)) {
			asleep = false;
			ret = NOTIFY_BAD;
		}
	} else if (event == PM_POST_SUSPEND) {
		asleep = false;
		if (state != WAITS)
			carry_out();
	}
	mutex_unlock(&lock);

	return ret;
}
static struct notifier_block ram_pm_nb = { .notifier_call = ram_pm };

static int ram_reboot(struct notifier_block *nb, unsigned long event, void *unused)
{
	mutex_lock(&lock);
	asleep = true;			/* nothing starts it again */
	set(&stock);
	mutex_unlock(&lock);

	return NOTIFY_DONE;
}
static struct notifier_block ram_reboot_nb = { .notifier_call = ram_reboot, .priority = 200 };

/* "<MHz> [mV or uV]" or "stock", 787 means 787.5 mV */
static int parse(const char *buf, const struct step *steps, int num, u32 stock_uV, u32 max_uV,
		 u32 *mhz, u32 *uV)
{
	u32 f, v = 0;
	int i;

	if (sysfs_streq(buf, "stock"))
		f = steps[num - 1].mhz;
	else if (sscanf(buf, "%u %u", &f, &v) < 1)
		return -EINVAL;
	for (i = 0; i < num && steps[i].mhz != f; i++)
		;
	if (i == num)
		return -EINVAL;
	if (v > 2000000)
		return -ERANGE;
	if (v)
		v = rounddown((v < 10000 ? v * 1000 : v) + STEP_UV / 2, STEP_UV);
	else
		v = min(stock_uV + steps[i].uV, max_uV);
	if (i == num - 1)
		v = stock_uV;
	if (v < stock_uV || v > max_uV)
		return -ERANGE;
	*mhz = f;
	*uV = v;

	return 0;
}

static ssize_t choose(const char *buf, size_t count, bool road)
{
	struct setting s;
	int ret;

	mutex_lock(&lock);
	s = want;
	ret = road ? parse(buf, road_steps, ARRAY_SIZE(road_steps), stock.int_uV, MAX_INT_UV, &s.road, &s.int_uV) :
		     parse(buf, ram_steps, ARRAY_SIZE(ram_steps), stock.ram_uV, MAX_RAM_UV, &s.ram, &s.ram_uV);
	if (!ret) {
		want = s;
		if (state != WAITS && !asleep)
			ret = carry_out();
	}
	mutex_unlock(&lock);

	return ret ? ret : count;
}

static ssize_t show_steps(char *buf, const struct step *steps, int num, u32 stock_uV, u32 max_uV)
{
	ssize_t n = 0;
	int i;

	for (i = 0; i < num; i++)
		n += scnprintf(buf + n, PAGE_SIZE - n, "%u %u\n", steps[i].mhz, min(stock_uV + steps[i].uV, max_uV));

	return n;
}

#define ATTR_SHOW(name) static ssize_t name##_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
#define ATTR_STORE(name) static ssize_t name##_store(struct kobject *kobj, struct kobj_attribute *attr, \
						     const char *buf, size_t count)

ATTR_SHOW(ram) { return scnprintf(buf, PAGE_SIZE, "%u %u\n", want.ram, want.ram_uV); }
ATTR_STORE(ram) { return choose(buf, count, false); }
ATTR_SHOW(crossbar) { return scnprintf(buf, PAGE_SIZE, "%u %u\n", want.road, want.int_uV); }
ATTR_STORE(crossbar) { return choose(buf, count, true); }
ATTR_SHOW(ram_steps) { return show_steps(buf, ram_steps, ARRAY_SIZE(ram_steps), stock.ram_uV, MAX_RAM_UV); }
ATTR_SHOW(crossbar_steps) { return show_steps(buf, road_steps, ARRAY_SIZE(road_steps), stock.int_uV, MAX_INT_UV); }
ATTR_SHOW(clocks) { return scnprintf(buf, PAGE_SIZE, "%u %u\n", ram_khz(), road_khz()); }

ATTR_SHOW(state)
{
	ssize_t n;

	mutex_lock(&lock);
	if (broken)
		n = scnprintf(buf, PAGE_SIZE, "broken, restart the phone");
	else if (state == WAITS && crashed)
		n = scnprintf(buf, PAGE_SIZE, "stays off after a crash, usable %d s after the start", CRASH_WAIT);
	else if (state == WAITS)
		n = scnprintf(buf, PAGE_SIZE, "waiting, starts %d s after the boot", BOOT_WAIT);
	else if (state == FAILED)
		n = scnprintf(buf, PAGE_SIZE, "failed (%d)", last_error);
	else if (!memcmp(&cur, &stock, sizeof(cur)))
		n = scnprintf(buf, PAGE_SIZE, crashed ? "off after a crash" : "stock");
	else
		n = scnprintf(buf, PAGE_SIZE, row(&cur, false) ? "on" : "CHANGED");
	n += scnprintf(buf + n, PAGE_SIZE - n, " | running %u %u, %u %u | last reset %s\n",
		       cur.ram, rd(a_volt), cur.road, rd(a_int), unchained_last_reset());
	mutex_unlock(&lock);

	return n;
}

static struct kobj_attribute ram_attrs[] = {
	__ATTR_RW(ram), __ATTR_RO(ram_steps), __ATTR_RW(crossbar), __ATTR_RO(crossbar_steps),
	__ATTR_RO(clocks), __ATTR_RO(state),
};

/* is this the firmware, and the table, that was analysed? */
static int __init find_tables(void)
{
	static const u32 code[] = { 0x465fb5f0, 0x464d4656, 0xb4f04644 };
	static const u32 khz[ROWS] = { 2094000, 2093000, 2002000, 1794000, 1539000, 1352000,
				       1014000, 845000, 676000, 546000, 421000 };
	u32 members, rate, pll, i;

	for (i = 0; i < ARRAY_SIZE(code); i++)
		if (rd(SWITCH_CODE + i * 4) != code[i])
			return -ENODEV;
	/* type, rows, members, PLLs, selectors, dividers */
	if (rd8(FVMAP + 1) != ROWS || rd8(FVMAP + 2) != 7 || rd8(FVMAP + 3) != 3 ||
	    rd8(FVMAP + 4) != 2 || rd8(FVMAP + 5) != 2)
		return -EINVAL;
	members = FVMAP + rd16(FVMAP + 18);
	rate = FVMAP + rd16(FVMAP + 20);
	a_tab = FVMAP + rd16(FVMAP + 22) + ROW_TOP * 7;
	a_gear = FVMAP + rd16(FVMAP + 6) + ROW_TOP * 4;
	a_volt = rate + ROW_TOP * 8 + 4;
	pll = FVMAP + rd16(members);
	a_pll = pll + 8 + rd8(a_tab) * 4;
	a_time = PARAMS + rd(PARAMS + 0xb4) + ROW_TOP * TIMING_WORDS * 4;
	a_int = FVMAP + rd16(FVMAP + 24 + 20) + 4;
	a_phy = PARAMS + rd(PARAMS + 0xe4) + ROW_TOP * 8 * 4;
	a_mr = PARAMS + rd(PARAMS + 0xf4) + (ROW_TOP * 9 + 1) * 4;
	if ((a_gear | a_volt | a_pll | a_time | a_int | a_phy | a_mr) & 3 || a_time > TRAINING || a_phy > TRAINING ||
	    a_mr > TRAINING || a_volt > PARAMS ||
	    a_pll > PARAMS || a_gear > PARAMS || a_tab > PARAMS || a_int > PARAMS)
		return -EINVAL;
	for (i = 0; i < ROWS; i++)
		if (rd(rate + i * 8) != khz[i])
			return -EINVAL;
	/* PLL_MIF, and each row with its own setting of it */
	if ((rd(pll) & 0xffff) != PLL_MIF || rd(a_pll) != (STOCK_M << 16 | 0x300) ||
	    rd8(a_tab - 7) == rd8(a_tab) || rd8(a_tab + 7) == rd8(a_tab) ||
	    rd8(a_tab + (ROW_SAFE - ROW_TOP) * 7) != rd8(a_tab) + ROW_SAFE - ROW_TOP ||
	    rd8(a_tab + 4) != 0 || rd8(a_tab + 6) != 0 || rd(a_int - 4) != INT_KHZ ||
	    rd(PARAMS + 0xb8) != TIMING_WORDS || rd16(a_gear) != 1000 || rd16(a_gear + 2) != 841)
		return -EINVAL;
	/* the delays of the RAM chips and the word of the PHY, of 1794 and of 2002 MHz */
	if (rd(PARAMS + 0xe8) != 8 || rd(PARAMS + 0xf8) != 9 ||
	    rd(a_phy) != PHY(1794, STOCK_DELAY) || rd(a_phy - 32) != PHY(2002, LATE_DELAY) ||
	    rd(a_mr) != MR1(STOCK_DELAY) || rd(a_mr - 36) != MR1(LATE_DELAY) ||
	    rd(a_mr + 4) != MR2(STOCK_DELAY) || rd(a_mr - 32) != MR2(LATE_DELAY))
		return -EINVAL;

	return 0;
}

/* do the formulas give the five fastest of Samsung's rows back, bit by bit? */
static bool __init check_formulas(void)
{
	static const u8 check[][2] = { { ROW_2093, LATE_DELAY }, { ROW_2002, LATE_DELAY }, { ROW_TOP, STOCK_DELAY }, { 4, 5 }, { 5, 5 } };
	u32 w[TIMING_WORDS], i, k, from;

	for (k = 0; k < ARRAY_SIZE(check); k++) {
		make_words(w, rd(a_volt - 4 - ROW_TOP * 8 + check[k][0] * 8), check[k][1]);
		from = a_time - ROW_TOP * TIMING_WORDS * 4 + check[k][0] * TIMING_WORDS * 4;
		for (i = 0; i < TIMING_WORDS; i++)
			if (w[i] != rd(from + i * 4)) {
				pr_err("unchained: timing word %u of row %u is %x, calculated %x\n",
				       i, check[k][0], rd(from + i * 4), w[i]);
				return false;
			}
	}

	return true;
}

/* unchained_ram_auto=0 on the command line: stays at stock speeds until a step is written */
static bool ram_auto = true;

static int __init get_ram_auto(char *s)
{
	return kstrtobool(s, &ram_auto);
}
early_param("unchained_ram_auto", get_ram_auto);

int __init unchained_ram_init(struct kobject *kobj)
{
	int ret, i;

	sram = ioremap(ACPM_PA, ACPM_SIZE);
	cmu = ioremap(CMU_TOP_PA, 0x4000);
	mif = ioremap(CMU_MIF_PA, 0x1000);
	ret = -ENOMEM;
	if (!sram || !cmu || !mif)
		goto fail;
	ret = find_tables();
	if (ret) {
		pr_err("unchained: not the firmware or the table that was analysed: %x %x, volt %x pll %x gear %x tab %x time %x int %x\n",
		       rd(SWITCH_CODE), rd(FVMAP), a_volt, a_pll, a_gear, a_tab, a_time, a_int);
		goto fail;
	}
	for (i = 0; i < TIMING_WORDS; i++)
		stock_time[i] = rd(a_time + i * 4);
	ret = -EINVAL;
	if (!check_formulas())
		goto fail;

	stock_s3 = readl(cmu + PLL_SHARED3) & ~(PLL_LOCKED | PLL_BUSY);
	stock_gear = rd(a_gear);
	stock_src = rd8(a_tab + 4);
	stock = (struct setting){ STOCK_KHZ / 1000, rd(a_volt), STOCK_ROAD, rd(a_int) };
	if (stock.ram_uV > MAX_RAM_UV || stock.int_uV > MAX_INT_UV)
		goto fail;
	cur = stock;
	want = (struct setting){
		ram_steps[0].mhz, min(stock.ram_uV + ram_steps[0].uV, (u32)MAX_RAM_UV),
		road_steps[0].mhz, min(stock.int_uV + road_steps[0].uV, (u32)MAX_INT_UV)
	};

	pm_qos_add_request(&ram_max, PM_QOS_BUS_THROUGHPUT_MAX, PM_QOS_BUS_THROUGHPUT_MAX_DEFAULT_VALUE);
	pm_qos_add_request(&int_min, PM_QOS_DEVICE_THROUGHPUT, PM_QOS_DEVICE_THROUGHPUT_DEFAULT_VALUE);
	register_pm_notifier(&ram_pm_nb);
	register_reboot_notifier(&ram_reboot_nb);

	for (i = 0; i < ARRAY_SIZE(ram_attrs); i++) {
		ret = sysfs_create_file(kobj, &ram_attrs[i].attr);
		if (ret)
			pr_err("unchained: no file %s (%d)\n", ram_attrs[i].attr.name, ret);
	}

	crashed = unchained_last_run_crashed();
	if (crashed || !ram_auto)
		want = stock;
	schedule_delayed_work(&boot_work, (crashed ? CRASH_WAIT : BOOT_WAIT) * HZ);

	return 0;
fail:
	if (sram)
		iounmap(sram);
	if (cmu)
		iounmap(cmu);
	if (mif)
		iounmap(mif);

	return ret;
}
