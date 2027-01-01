// SPDX-License-Identifier: GPL-2.0
/*
 * Insomniac 9810 lab module 2: a faster top step for the RAM and for the
 * crossbar (CLKCMU_CORE_BUS, the road from the CPU and the GPU to the RAM).
 *
 * The power firmware (ACPM) looks up the RAM's PLL, its voltage, the crossbar's
 * clock source and the ratio of both clocks in its SRAM at every switch. This
 * module changes the row of 1794 MHz while the RAM runs at a slower one. Row,
 * name and training stay the same: the kernel goes on calling it 1794 MHz. A
 * restart brings everything back, because the bootloader loads the SRAM again.
 *
 *   echo "ram 2002 800" > /proc/insomniac_n9step		MHz [mV]
 *   echo "road 1166 850" > /proc/insomniac_n9step		crossbar, MHz [mV of VDD_INT]
 *							932: Samsung's source, others: PLL_SHARED3
 *   echo "ram 2002 800 road 1166 timing 1" > ...	all at once; what is left out is stock
 *   echo stock > /proc/insomniac_n9step
 *   echo "row 2002000" > /proc/insomniac_n9step		Samsung's own unused row, if trained
 *   cat /proc/insomniac_n9step
 *
 * timing <MHz>	the speed the RAM controller's timings are made for. 0: 1794 (default),
 *		1: the RAM's own. Calculated like Samsung's rows, and only if the
 *		formulas give all of those back bit by bit.
 * delay 6|7	read and write delay of the RAM chips: as at 1794 MHz (default), or as in
 *		Samsung's row of 2002 MHz
 * fetch 0..3	so many controller clocks more until read data is picked up
 */
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/kallsyms.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/pm_qos.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/suspend.h>
#include <linux/uaccess.h>
#include <soc/samsung/exynos-pmu.h>
#ifndef CONFIG_ARM_EXYNOS_DEVFREQ_DEBUG
#include <linux/devfreq.h>
#include <linux/platform_device.h>
#include <soc/samsung/exynos-devfreq.h>
int update_devfreq(struct devfreq *devfreq);	/* its header is private to drivers/devfreq */
#endif
#include <dt-bindings/clock/exynos9810.h>

/* the firmware's SRAM */
#define ACPM_PA		0x02039000
static unsigned long acpm_pa = ACPM_PA, cmu_pa = 0x1a240000, mif_pa = 0x1b800000;
module_param(acpm_pa, ulong, 0);	/* other addresses only for the emulator */
module_param(cmu_pa, ulong, 0);
module_param(mif_pa, ulong, 0);
#define ACPM_SIZE	0x30000
#define SWITCH_CODE	0x19448		/* its RAM switch routine */
#define FVMAP		0x1d300
#define PARAMS		0x1dc00		/* RAM timings, directory at +0xb0 */
#define TRAINING	0x1ec00		/* + 0x238 * channel */
#define TRAIN_RD	0x148		/* + 4 * row, signed corrections */
#define TRAIN_WR	0x174
#define SWITCH_STEP	0x1dc48		/* where the last switch got to, 12: done */
#define PMU_STEP	0x09ac		/* the same in bits 23:16, may outlive a reset */

/* rows of the speed table */
#define ROW_2093	1
#define ROW_2002	2
#define ROW_TOP		3		/* 1794000 kHz, the fastest one in use */
#define ROW_SAFE	6		/* 1014000 kHz: RAM waits here during a change */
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

#define FROM_SHARED1	1		/* half of it, 932.75 MHz, as in Samsung's row of 2002 MHz */
#define FROM_SHARED3	6
#define S3_P		13		/* 2 MHz per step of M */
#define S3_STOCK_M	320

#define KHZ(m)		((m) * 13000 / 3)	/* RAM clock of PLL_MIF = P3 M S0 */
#define STOCK_M		414
#define STOCK_KHZ	1794000
#define MAX_TIMING	2200000
#define MAX_M		490
#define STOCK_ROAD	1066
#define SLOW_ROAD	932
#define MAX_ROAD	1200			/* the PLL's limit */
#define INT_KHZ		534000
#define INT_SAFE	400000
#define DISP_KHZ	534000
#define STEP_UV		6250
#define MAX_RAM_UV	950000	/* the limit of the supply in the device tree */
#define MAX_INT_UV	900000

struct setting {
	u32 m, ram_uV;		/* RAM */
	u32 road, int_uV;	/* crossbar */
	u32 timing;		/* kHz the controller's timings are made for */
	u32 delay, fetch;
};

static void __iomem *sram, *cmu, *mif;
static u32 a_pll, a_volt, a_gear, a_tab, a_time, a_int, a_phy, a_mr;	/* SRAM offsets */
static u32 stock_gear, stock_time[TIMING_WORDS];
static bool formulas;		/* they give all of Samsung's rows back */
static u8 stock_tab[7];
static u32 stock_s3;		/* PLL_SHARED3 without its lock bit */
static struct setting stock, cur;
static u32 own_row;		/* kHz of Samsung's row in use, 0: none */
static u32 pmu_step;		/* PMU_STEP when the module was loaded */
static int (*acpm_set_rate)(unsigned int id, unsigned long rate);
static struct pm_qos_request ram_max, int_min;
static DEFINE_MUTEX(lock);

/*
 * The highest speed of INT and of the display's clock. Lab kernels 1 and 2 have a
 * request for it. Lab kernel 3, like the phone's old one, is built without
 * CONFIG_ARM_EXYNOS_DEVFREQ_DEBUG: there it's the maximum of the driver itself.
 * 0: no limit of mine. The new speed is set when limit() comes back.
 */
enum { TOP_INT, TOP_DISP };
#ifdef CONFIG_ARM_EXYNOS_DEVFREQ_DEBUG
static struct pm_qos_request top[2];

static int limits_init(void)
{
	pm_qos_add_request(&top[TOP_INT], PM_QOS_DEVICE_THROUGHPUT_MAX, PM_QOS_DEVICE_THROUGHPUT_MAX_DEFAULT_VALUE);
	pm_qos_add_request(&top[TOP_DISP], PM_QOS_DISPLAY_THROUGHPUT_MAX, PM_QOS_DISPLAY_THROUGHPUT_MAX_DEFAULT_VALUE);
	return 0;
}

static void limits_exit(void)
{
	pm_qos_remove_request(&top[TOP_INT]);
	pm_qos_remove_request(&top[TOP_DISP]);
}

static void limit(int who, u32 khz)
{
	pm_qos_update_request(&top[who], khz ?: INT_MAX);
}
#else
static struct { const char *name; enum exynos_devfreq_type type; struct devfreq *df; unsigned long stock; } top[2] = {
	[TOP_INT] = { "17000020.devfreq_int", DEVFREQ_INT },
	[TOP_DISP] = { "17000040.devfreq_disp", DEVFREQ_DISP },
};

static int limits_init(void)
{
	struct exynos_devfreq_data *data;
	struct device *dev;
	int i;

	for (i = 0; i < 2; i++) {
		dev = bus_find_device_by_name(&platform_bus_type, NULL, top[i].name);
		data = dev ? dev_get_drvdata(dev) : NULL;
		if (!data || data->dev != dev || data->devfreq_type != top[i].type || IS_ERR_OR_NULL(data->devfreq) ||
		    data->devfreq->dev.parent != dev || data->devfreq->max_freq < 534000) {
			pr_err("insomniac_n9step: %s isn't what I expect\n", top[i].name);
			return -ENODEV;
		}
		top[i].df = data->devfreq;
		top[i].stock = data->devfreq->max_freq;
	}
	return 0;
}

static void limits_exit(void) { }

static void limit(int who, u32 khz)
{
	struct devfreq *df = top[who].df;

	mutex_lock(&df->lock);
	df->max_freq = khz ?: top[who].stock;
	update_devfreq(df);
	mutex_unlock(&df->lock);
}
#endif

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
/* what the RAM runs at, kHz: the rows below 1352 MHz halve the PLL's clock */
static u32 ram_khz(void) { return KHZ(pll_m(mif + PLL_MIF)) >> (readl(mif + PLL_MIF) & 7); }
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

/* crossbar against RAM controller, thousandths, as in Samsung's rows */
static u32 gear(const struct setting *s)
{
	u32 half = KHZ(s->m) / 2;

	if (s->m == STOCK_M && s->road == STOCK_ROAD)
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

static void make_words(u32 *w, u32 khz, u32 delay, u32 fetch)
{
#define C(ps)	clocks(ps, khz)
#define C2(ps)	clocks((ps) * 2, khz)	/* clocks of the RAM */
	u32 wl = delays[delay].write, turn = delays[delay].turn, a = C(7500);
	u32 rd = delays[delay].read + C(6500) + 1 + fetch;	/* when read data is picked up */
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

/* write the row, or only compare it */
static bool row(const struct setting *s, bool write)
{
	u8 src = s->road == STOCK_ROAD ? stock_tab[4] : s->road == SLOW_ROAD ? FROM_SHARED1 : FROM_SHARED3;
	u32 w[TIMING_WORDS];
	bool same = true;
	int i;

	if (s->timing == STOCK_KHZ && s->delay == STOCK_DELAY && !s->fetch)
		memcpy(w, stock_time, sizeof(w));
	else
		make_words(w, s->timing, s->delay, s->fetch);
	for (i = 0; i < TIMING_WORDS; i++)
		same &= word(a_time + i * 4, w[i], write);
	same &= word(a_mr, MR1(s->delay), write);
	same &= word(a_mr + 4, MR2(s->delay), write);
	same &= word(a_phy, PHY(1794, s->delay), write);
	same &= word(a_gear, gear(s), write);
	same &= word(a_volt, s->ram_uV, write);
	same &= word(a_pll, s->m << 16 | 0x300, write);
	if (write)
		wr8(a_tab + 4, src);

	return same && rd8(a_tab + 4) == src;
}

static bool shared3_is(u32 want)
{
	return (readl(cmu + PLL_SHARED3) & ~(PLL_LOCKED | PLL_BUSY)) == want;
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
		pr_err("insomniac_n9step: PLL_SHARED3 doesn't start at %u MHz: %x, control %x\n",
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

static int set(const struct setting *s)
{
	bool s3 = s->road != STOCK_ROAD && s->road != SLOW_ROAD;
	int n, ok = 0, ret = -EBUSY;

	if (own_row) {
		acpm_set_rate(ACPM_DVFS_MIF & 0xffff, 1794000);
		own_row = 0;
	}
	/* nobody may use the row, or PLL_SHARED3, while they change */
	limit(TOP_DISP, DISP_KHZ);
	pm_qos_update_request(&int_min, PM_QOS_DEVICE_THROUGHPUT_DEFAULT_VALUE);
	limit(TOP_INT, INT_SAFE);
	pm_qos_update_request(&ram_max, 1014000);
	for (n = 0; n < 100 && ok < 3; n++) {
		msleep(10);
		ok = ram_waits() && readl(cmu + MUX_DPU) & 3 ? ok + 1 : 0;
	}
	if (ok < 3)
		goto out;

	ret = shared3(s3 ? s->road / 2 : S3_STOCK_M);
	if (!ret) {
		wr(a_int, s->int_uV);
		if (!row(s, true) || rd(a_int) != s->int_uV)
			ret = -EIO;
	}
	if (ret) {
		wr(a_int, stock.int_uV);
		if (!row(&stock, true)) {
			pr_err("insomniac_n9step: the SRAM doesn't take the stock row, the RAM stays at 1014 MHz\n");
			return ret;
		}
		cur = stock;
	} else {
		cur = *s;
	}
out:
	/* the display's top step needs PLL_SHARED3 at its stock speed */
	if (shared3_is(stock_s3))
		limit(TOP_DISP, 0);
	limit(TOP_INT, 0);
	/* the crossbar lives on VDD_INT: keep the voltage of INT's top step */
	if (cur.road > STOCK_ROAD)
		pm_qos_update_request(&int_min, INT_KHZ);
	pm_qos_update_request(&ram_max, PM_QOS_BUS_THROUGHPUT_MAX_DEFAULT_VALUE);

	return ret;
}

static bool trained(int r)
{
	u32 c, any = 0;

	for (c = 0; c < 4; c++)
		any |= rd(TRAINING + c * 0x238 + TRAIN_RD + r * 4) |
			rd(TRAINING + c * 0x238 + TRAIN_WR + r * 4);

	return any;
}

/* one of Samsung's own rows. Hold bus_throughput at 1794000 meanwhile. */
static int samsung_row(u32 khz)
{
	int ret;

	if (khz != 2002000 && khz != 2093000)
		return -EINVAL;
	if (!trained(khz == 2002000 ? ROW_2002 : ROW_2093))
		return -ENODATA;
	ret = acpm_set_rate(ACPM_DVFS_MIF & 0xffff, khz);
	if (!ret)
		own_row = khz;

	return ret;
}

/* mV or uV, nearest step: 787 means 787.5 mV */
static u32 to_uV(u32 v)
{
	return rounddown((v < 10000 ? v * 1000 : v) + STEP_UV / 2, STEP_UV);
}

static int parse(char *buf, struct setting *s)
{
	char *word, *num;
	u32 v, timing = 0, *volt = NULL;

	*s = stock;
	while ((word = strsep(&buf, " \n\t"))) {
		if (!*word || !strcmp(word, "stock"))
			continue;
		if (!kstrtouint(word, 10, &v)) {	/* the voltage of what came before */
			if (!volt)
				return -EINVAL;
			*volt = to_uV(v);
			volt = NULL;
			continue;
		}
		do
			num = strsep(&buf, " \n\t");
		while (num && !*num);
		if (!num || kstrtouint(num, 10, &v))
			return -EINVAL;
		volt = NULL;
		if (!strcmp(word, "ram")) {
			s->m = DIV_ROUND_CLOSEST(v * 3, 13);
			/* 0.4 mV per MHz, Samsung's last step had 0.3 */
			if (s->m > STOCK_M)
				s->ram_uV = stock.ram_uV + roundup((KHZ(s->m) - 1794000) * 2 / 5, STEP_UV);
			volt = &s->ram_uV;
		} else if (!strcmp(word, "road")) {
			s->road = v & ~1;
			if (s->road > STOCK_ROAD)
				s->int_uV = max(stock.int_uV, 850000u);
			volt = &s->int_uV;
		} else if (!strcmp(word, "timing")) {
			timing = v;
		} else if (!strcmp(word, "delay")) {
			s->delay = v;
		} else if (!strcmp(word, "fetch")) {
			s->fetch = v;
		} else {
			return -EINVAL;
		}
	}
	if (s->m < 400 || s->m > MAX_M || s->road < 800 || s->road > MAX_ROAD ||
	    timing > MAX_TIMING / 1000 || s->delay < STOCK_DELAY || s->delay > LATE_DELAY || s->fetch > 3 ||
	    s->ram_uV < stock.ram_uV || s->ram_uV > MAX_RAM_UV ||
	    s->int_uV < stock.int_uV || s->int_uV > MAX_INT_UV)
		return -EINVAL;
	if (timing)
		s->timing = timing == 1 ? max(KHZ(s->m), (u32)STOCK_KHZ) : timing * 1000;
	if (s->timing < STOCK_KHZ)
		return -EINVAL;

	return formulas || (s->timing == STOCK_KHZ && s->delay == STOCK_DELAY && !s->fetch) ? 0 : -ENXIO;
}

static ssize_t step_write(struct file *f, const char __user *ubuf, size_t n, loff_t *pos)
{
	struct setting s;
	char buf[80];
	u32 khz;
	int ret;

	if (n >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, n))
		return -EFAULT;
	buf[n] = 0;

	mutex_lock(&lock);
	if (sscanf(buf, "row %u", &khz) == 1) {
		ret = samsung_row(khz);
	} else {
		ret = parse(buf, &s);
		if (!ret)
			ret = set(&s);
	}
	mutex_unlock(&lock);

	return ret ? ret : n;
}

static int step_show(struct seq_file *m, void *unused)
{
	u32 c, r;

	mutex_lock(&lock);
	seq_printf(m, "top ram %u MHz %u uV timing %u delay %u fetch %u, road %u MHz %u uV | now ram %u road %u kHz | row %s",
		   KHZ(cur.m) / 1000, rd(a_volt), cur.timing / 1000, cur.delay, cur.fetch, cur.road, rd(a_int),
		   ram_khz(), road_khz(), row(&cur, false) ? "ok" : "CHANGED");
	if (own_row)
		seq_printf(m, " | Samsung's row %u", own_row);
	seq_printf(m, "\nstep %u, at load %08x, type %x %x, pll %x, source %x, display %x, shared0 to 4", rd(SWITCH_STEP),
		   pmu_step, rd(PARAMS), rd(PARAMS + 4), readl(mif + PLL_MIF), readl(cmu + MUX_CORE), readl(cmu + MUX_DPU));
	for (r = PLL_SHARED0; r <= PLL_SHARED4; r += 0x80)
		seq_printf(m, " %08x/%08x", readl(cmu + r), readl(cmu + r + CTL));
	seq_printf(m, "\ntiming formulas %s, up to %u uV, mode %x %x, phy %x, words", formulas ? "ok" : "DON'T FIT",
		   MAX_RAM_UV, rd(a_mr), rd(a_mr + 4), rd(a_phy));
	for (r = 0; r < TIMING_WORDS; r++)
		seq_printf(m, " %x", rd(a_time + r * 4));
	seq_putc(m, '\n');
	for (r = 0; r < ROWS; r++) {
		seq_printf(m, "%8u kHz %7u uV, gear %u:%u, training", rd(a_volt - 4 + (r - ROW_TOP) * 8),
			   rd(a_volt + (r - ROW_TOP) * 8), rd16(a_gear + (r - ROW_TOP) * 4),
			   rd16(a_gear + (r - ROW_TOP) * 4 + 2));
		for (c = 0; c < 4; c++)
			seq_printf(m, " %08x %08x", rd(TRAINING + c * 0x238 + TRAIN_RD + r * 4),
				   rd(TRAINING + c * 0x238 + TRAIN_WR + r * 4));
		seq_putc(m, '\n');
	}
	mutex_unlock(&lock);

	return 0;
}

static int step_open(struct inode *i, struct file *f)
{
	return single_open(f, step_show, NULL);
}

static const struct file_operations step_fops = {
	.owner = THIS_MODULE, .open = step_open, .read = seq_read,
	.write = step_write, .llseek = seq_lseek, .release = single_release,
};

/* after deep sleep the firmware sets the RAM up again: only from the stock row */
static int step_pm(struct notifier_block *nb, unsigned long event, void *unused)
{
	int ret = 0;

	if (event == PM_SUSPEND_PREPARE) {
		mutex_lock(&lock);
		if (own_row || memcmp(&cur, &stock, sizeof(cur)))
			ret = set(&stock);
		mutex_unlock(&lock);
	}

	return ret ? NOTIFY_BAD : NOTIFY_OK;
}

static struct notifier_block step_pm_nb = { .notifier_call = step_pm };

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
		make_words(w, rd(a_volt - 4 - ROW_TOP * 8 + check[k][0] * 8), check[k][1], 0);
		from = a_time - ROW_TOP * TIMING_WORDS * 4 + check[k][0] * TIMING_WORDS * 4;
		for (i = 0; i < TIMING_WORDS; i++)
			if (w[i] != rd(from + i * 4)) {
				pr_err("insomniac_n9step: timing word %u of row %u is %x, calculated %x\n",
				       i, check[k][0], rd(from + i * 4), w[i]);
				return false;
			}
	}

	return true;
}

static int __init step_init(void)
{
	int ret, i;

	if (!of_machine_is_compatible("samsung,exynos9810"))
		return -ENODEV;
	acpm_set_rate = (void *)kallsyms_lookup_name("exynos_acpm_set_rate");
	sram = ioremap(acpm_pa, ACPM_SIZE);
	cmu = ioremap(cmu_pa, 0x4000);
	mif = ioremap(mif_pa, 0x1000);
	ret = -ENXIO;
	if (!acpm_set_rate || !sram || !cmu || !mif)
		goto fail;
	ret = find_tables();
	if (ret) {
		pr_err("insomniac_n9step: not the firmware or the table that was analysed (%d): %x %x, volt %x pll %x gear %x tab %x time %x int %x\n",
		       ret, rd(SWITCH_CODE), rd(FVMAP), a_volt, a_pll, a_gear, a_tab, a_time, a_int);
		goto fail;
	}

	if (acpm_pa == ACPM_PA)
		exynos_pmu_read(PMU_STEP, &pmu_step);
	stock_s3 = readl(cmu + PLL_SHARED3) & ~(PLL_LOCKED | PLL_BUSY);
	stock = (struct setting){ STOCK_M, rd(a_volt), STOCK_ROAD, rd(a_int), STOCK_KHZ, STOCK_DELAY, 0 };
	cur = stock;
	stock_gear = rd(a_gear);
	for (i = 0; i < 7; i++)
		stock_tab[i] = rd8(a_tab + i);
	for (i = 0; i < TIMING_WORDS; i++)
		stock_time[i] = rd(a_time + i * 4);
	formulas = check_formulas();

	ret = limits_init();
	if (ret)
		goto fail;
	pm_qos_add_request(&ram_max, PM_QOS_BUS_THROUGHPUT_MAX, PM_QOS_BUS_THROUGHPUT_MAX_DEFAULT_VALUE);
	pm_qos_add_request(&int_min, PM_QOS_DEVICE_THROUGHPUT, PM_QOS_DEVICE_THROUGHPUT_DEFAULT_VALUE);
	register_pm_notifier(&step_pm_nb);
	proc_create("insomniac_n9step", 0600, NULL, &step_fops);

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

static void __exit step_exit(void)
{
	remove_proc_entry("insomniac_n9step", NULL);
	unregister_pm_notifier(&step_pm_nb);
	mutex_lock(&lock);
	if (own_row || memcmp(&cur, &stock, sizeof(cur)))
		set(&stock);
	mutex_unlock(&lock);
	pm_qos_remove_request(&ram_max);
	pm_qos_remove_request(&int_min);
	limits_exit();
	iounmap(sram);
	iounmap(cmu);
	iounmap(mif);
}

module_init(step_init);
module_exit(step_exit);
MODULE_DESCRIPTION("Insomniac 9810 lab, RAM and crossbar step");
MODULE_LICENSE("GPL");
