// SPDX-License-Identifier: GPL-2.0
/* For the emulator: plays the power firmware and its clock registers in reserved memory at 0x7f000000.
 * SRAM at +0, CMU_TOP at +0x40000, CMU_MIF at +0x50000. Takes the RAM's row from the SRAM like the real
 * switch does, whenever the limits of the RAM's speed change. */
#include <linux/io.h>
#include <linux/kallsyms.h>
#include <linux/module.h>
#include <linux/pm_qos.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/kthread.h>
#include <linux/delay.h>
#include <linux/nmi.h>
#include <linux/rcupdate.h>
static void __iomem *b;
static struct task_struct *pll;
static int stuck;	/* 1: the RAM never slows down */
module_param(stuck, int, 0644);
static u32 rd(u32 o) { return __raw_readl(b + o); }
static u32 rd16(u32 o) { return rd(o & ~3) >> (o & 2) * 8 & 0xffff; }
static u32 rd8(u32 o) { return rd(o & ~3) >> (o & 3) * 8 & 0xff; }
#define FV 0x1d300
static int row_now;
static int nolock;	/* 1: PLL_SHARED3 never locks with new settings */
module_param(nolock, int, 0644);
#define S3 0x402a0
#define CTL(v) __raw_writel((rd(S3 + 0x48) & 0xcffffffc) | (v), b + S3 + 0x48)
/* PLL_SHARED3 only runs, and only shows a lock, if it's told to (+0x48 = 2) or if somebody uses its clock */
static DEFINE_SPINLOCK(s3lock);		/* the thread below and a RAM switch both come here */
static void s3(void)
{
	unsigned long flags;
	u32 v;
	bool on, changed = false;
	spin_lock_irqsave(&s3lock, flags);
	v = rd(S3);
	on = (v & BIT(31)) && ((rd(S3 + 0x48) & 2) || (rd(0x4102c) & 7) == 6 || !(rd(0x41048) & 3)) && !(nolock && (v >> 16 & 0x3ff) != 320);
	if (!!(v & BIT(29)) != on) { __raw_writel(v ^ BIT(29), b + S3); changed = true; }	/* first the bit: the console can take milliseconds */
	spin_unlock_irqrestore(&s3lock, flags);
	if (changed) pr_info("fakehw: PLL_SHARED3 %s: %x, lock time %x\n", on ? "runs" : "sleeps", v, rd(0x40010));
}
static void sw(int row)
{
	u32 tab = FV + rd16(FV + 22) + row * 7, mem = FV + rd16(FV + 18), p = FV + rd16(mem);
	/* the controller's read and write moment (timing words 0, 24, 25), the PHY's word and the RAM chips' mode register 2 belong together */
	{
		static const u8 wl[8] = { 2, 3, 4, 5, 6, 7, 8, 9 }, rl[8] = { 3, 6, 8, 11, 14, 16, 18, 20 };
		u32 P = 0x1dc00, t = P + rd(P + 0xb4) + row * 29 * 4, mr = rd(P + rd(P + 0xf4) + (row * 9 + 2) * 4), ph = rd(P + rd(P + 0xe4) + row * 32);
		u32 w = wl[mr >> 3 & 7], r = rl[mr & 7], fetch = rd(t + 96) & 0xff;

		if ((rd(t + 96) >> 8 & 0xff) != w || (rd(t) >> 16) != w || (rd(t + 100) & 0xff) != w - 1 || (ph >> 16 & 15) != w + (row < 6) || fetch <= r + 2 || (rd(t + 100) >> 8) != fetch)
			panic("the phone freezes here: the RAM chips write after %u and read after %u clocks, the controller thinks %u and %u, PHY %x\n", w, r, rd(t + 96) >> 8 & 0xff, fetch, ph);
	}
	row_now = row;
	if (rd8(tab + 4) == 6) {	/* the firmware starts it, then waits for the lock without an end */
		CTL(2); s3();
		if (!(rd(S3) & BIT(29)) || !(rd(S3) & BIT(4))) panic("the phone freezes here: the crossbar gets no clock, PLL_SHARED3 is %x\n", rd(S3));
	}
	CTL(rd8(tab + 4) == 6 ? 0x30000003 : 0x10000001);
	__raw_writel(rd(p + 8 + rd8(tab) * 4) | 0xa0000010, b + 0x50120);
	__raw_writel(rd8(tab + 4), b + 0x4102c);
	__raw_writel(rd8(tab + 6), b + 0x41828);
	pr_info("fakehw: RAM row %d, pll %x, source %u, gear %u:%u, %u uV, INT %u uV\n", row, rd(0x50120), rd8(tab + 4),
		rd16(FV + rd16(FV + 6) + row * 4), rd16(FV + rd16(FV + 6) + row * 4 + 2), rd(FV + rd16(FV + 20) + row * 8 + 4),
		rd(FV + rd16(FV + 24 + 20) + 4));
}
static int ram(struct notifier_block *nb, unsigned long v, void *x) { if (!(stuck && v < 1794000)) sw(v >= 1794000 ? 3 : 6); return 0; }
static int inte(struct notifier_block *nb, unsigned long v, void *x) { pr_info("fakehw: INT %s %lu\n", x ? "?" : "limit", v); return 0; }
static int disp(struct notifier_block *nb, unsigned long v, void *x) { pr_info("fakehw: display limit %lu\n", v); __raw_writel(v > 534000 ? 0 : 3, b + 0x41048); return 0; }
static struct notifier_block n1 = { .notifier_call = ram }, n4 = { .notifier_call = inte };
#ifdef CONFIG_ARM_EXYNOS_DEVFREQ_DEBUG
static struct notifier_block n2 = { .notifier_call = inte }, n3 = { .notifier_call = disp };
static void limits(void) { pm_qos_add_notifier(PM_QOS_DEVICE_THROUGHPUT_MAX, &n2); pm_qos_add_notifier(PM_QOS_DISPLAY_THROUGHPUT_MAX, &n3); }
#else
/* without that option the lab module sets the maximum of the clock drivers: two drivers with the phone's names */
#include <linux/devfreq.h>
#include <linux/platform_device.h>
#include <soc/samsung/exynos-devfreq.h>
static struct exynos_devfreq_data dfd[2];
static struct devfreq df[2];
static int target(struct devfreq *d, unsigned long *khz) { if (d == &df[0]) inte(NULL, d->max_freq, NULL); else disp(NULL, d->max_freq, NULL); return -EAGAIN; }
static struct devfreq_governor gov = { .name = "fake", .get_target_freq = target };
static void limits(void)
{
	static const char *names[] = { "17000020.devfreq_int", "17000040.devfreq_disp" };
	int i;
	for (i = 0; i < 2; i++) {
		struct platform_device *p = platform_device_register_simple(names[i], -1, NULL, 0);
		mutex_init(&df[i].lock); df[i].governor = &gov; df[i].dev.parent = &p->dev; df[i].max_freq = i ? 640000 : 534000;
		dfd[i].dev = &p->dev; dfd[i].devfreq_type = i ? DEVFREQ_DISP : DEVFREQ_INT; dfd[i].devfreq = &df[i];
		dev_set_drvdata(&p->dev, &dfd[i]);
	}
}
#endif
/* plays the PLL on a processor of its own: as a thread that sleeps it sometimes came too late, and the PLL seemed not to start */
static int lockbit(void *x)
{
	unsigned long n = 0;
	while (!kthread_should_stop()) { s3(); udelay(5); if (!(++n & 1023)) { touch_softlockup_watchdog(); cond_resched_rcu_qs(); } }
	return 0;
}
/* the changed SRAM words, to try them in the firmware's own routine */
static u32 *old;
static int diff_show(struct seq_file *s, void *v) { u32 i; for (i = 0; i < 0xc000; i++) if (rd(i * 4) != old[i]) seq_printf(s, "%x=%x ", i * 4, rd(i * 4)); return 0; }
static int diff_open(struct inode *i, struct file *f) { return single_open(f, diff_show, NULL); }
static const struct file_operations diff = { .owner = THIS_MODULE, .open = diff_open, .read = seq_read, .release = single_release };
#include <linux/vmalloc.h>
/* supplies, temperatures and GPU files for the test program */
#include <linux/platform_device.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/machine.h>
#include <linux/thermal.h>
static int sag;		/* uV the RAM supply is too low */
module_param(sag, int, 0644);
static int degrees = 45000;
module_param(degrees, int, 0644);
static int mif_uv(struct regulator_dev *r) { return rd(FV + rd16(FV + 20) + row_now * 8 + 4) - sag; }
static int int_uv(struct regulator_dev *r) { return rd(FV + rd16(FV + 24 + 20) + 4); }
static struct regulator_ops ops[] = { { .get_voltage = mif_uv }, { .get_voltage = int_uv } };
static const char *names[] = { "vdd_mif", "vdd_int" };
static struct regulator_desc desc[2];
static struct regulator_init_data data[2];
static int get_temp(struct thermal_zone_device *t, int *v) { *v = degrees; return 0; }
static struct thermal_zone_device_ops tops = { .get_temp = get_temp };
static ssize_t g_show(struct kobject *k, struct kobj_attribute *a, char *o) { return sprintf(o, "598000\n"); }
static ssize_t g_store(struct kobject *k, struct kobj_attribute *a, const char *o, size_t n) { return n; }
static struct kobj_attribute g[] = { __ATTR(gpu_clock, 0644, g_show, g_store), __ATTR(gpu_max_clock, 0644, g_show, g_store), __ATTR(gpu_min_clock, 0644, g_show, g_store) };
static void surroundings(void)
{
	struct platform_device *p = platform_device_register_simple("fakepmic", -1, NULL, 0);
	struct kobject *k = kobject_create_and_add("gpu", kernel_kobj);
	int i;
	for (i = 0; i < 2; i++) {
		struct regulator_config c = { .dev = &p->dev, .init_data = &data[i] };
		struct regulator_dev *r;
		data[i].constraints.name = names[i];
		desc[i].name = names[i]; desc[i].ops = &ops[i]; desc[i].type = REGULATOR_VOLTAGE; desc[i].owner = THIS_MODULE;
		r = regulator_register(&desc[i], &c);
		pr_info("fakehw: %s %ld\n", names[i], IS_ERR(r) ? PTR_ERR(r) : 0);
	}
	pr_info("fakehw: zones %d %d\n", IS_ERR(thermal_zone_device_register("BIG", 0, 0, NULL, &tops, NULL, 0, 0)), IS_ERR(thermal_zone_device_register("G3D", 0, 0, NULL, &tops, NULL, 0, 0)));
	for (i = 0; k && i < 3; i++) if (sysfs_create_file(k, &g[i].attr)) pr_info("fakehw: no GPU files\n");
}
static int __init f_init(void)
{
	static const u32 top[][2] = { { 0x120, 0xa1480410 }, { 0x1a0, 0xa11f0410 }, { 0x220, 0xa1900d10 }, { 0x2a0, 0x81400d10 }, { 0x2e8, 0x10000001 }, { 0x168, 0x30000003 }, { 0x1e8, 0x10000001 }, { 0x268, 0x10000001 }, { 0x368, 0x10000001 }, { 0x320, 0xa0cd0810 }, { 0x3a0, 0xa1f00d10 }, { 0x10, 0x79e }, { 0x1048, 3 } };
	int i;
	b = ioremap(0x7f000000, 0x60000); if (!b) return -ENOMEM;
	old = vmalloc(0x30000); for (i = 0; i < 0xc000; i++) old[i] = rd(i * 4);
	for (i = 0; i < ARRAY_SIZE(top); i++) __raw_writel(top[i][1], b + 0x40000 + top[i][0]);
	sw(3);
	pm_qos_add_notifier(PM_QOS_BUS_THROUGHPUT_MAX, &n1); pm_qos_add_notifier(PM_QOS_DEVICE_THROUGHPUT, &n4); limits();
	pll = kthread_run(lockbit, NULL, "fakepll");
	proc_create("fakediff", 0400, NULL, &diff);
	surroundings();
	return 0;
}
module_init(f_init);
MODULE_LICENSE("GPL");
