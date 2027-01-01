// SPDX-License-Identifier: GPL-2.0
/* The kernel's own RAM and crossbar driver (drivers/soc/samsung/unchained_ram.c) as a module for the emulator.
 * fakehw.c plays the power firmware. fvmap.c's voltage rows are played here, with the same rules. */
#include <linux/module.h>
#include <linux/io.h>
#include <linux/kallsyms.h>
#include <linux/pm_qos.h>
#include <dt-bindings/clock/exynos9810.h>
#include <soc/samsung/cal-if.h>
#undef early_param
#define early_param(name, fn) static int __maybe_unused (*fn##_used)(char *) = fn;
#undef __init
#define __init
#define ACPM_PA 0x7f000000
#define CMU_TOP_PA 0x7f040000
#define CMU_MIF_PA 0x7f050000
static void __iomem *fw;
static u32 taken[2], before[2];
static int percent = -5;		/* as in the user's app */
static int fail;			/* this call of fvmap_take_row() fails */
module_param(fail, int, 0644);
static bool crash;
module_param(crash, bool, 0444);
#define VOLT(id) (0x1d300 + ((id) == ACPM_DVFS_MIF ? 0x228 : 0x2d8))
static int t_take(unsigned int id, unsigned int rate, unsigned int uV)
{
	int i = id != ACPM_DVFS_MIF;
	if (fail && !--fail) { pr_info("fvmap: take %s fails as asked\n", i ? "INT" : "MIF"); return -EIO; }
	if (__raw_readl(fw + VOLT(id) - 4) != rate) { pr_err("fvmap: WRONG ROW %u\n", __raw_readl(fw + VOLT(id) - 4)); return -EINVAL; }
	if (!taken[i]) { taken[i] = rate; before[i] = __raw_readl(fw + VOLT(id)); }
	__raw_writel(uV, fw + VOLT(id));
	pr_info("fvmap: %s row %u now %u uV, margin 0\n", i ? "INT" : "MIF", rate, uV);
	return 0;
}
static int t_release(unsigned int id)
{
	int i = id != ACPM_DVFS_MIF;
	if (taken[i]) { __raw_writel(before[i], fw + VOLT(id)); taken[i] = 0; pr_info("fvmap: %s row back at %u uV, margin %d %%\n", i ? "INT" : "MIF", before[i], percent); }
	return 0;
}
/* INT follows its request */
static unsigned long t_rate(unsigned int id) { return max(pm_qos_request(PM_QOS_DEVICE_THROUGHPUT), 107000); }
#include "unchained.h"
#define fvmap_take_row t_take
#define fvmap_release_row t_release
#define cal_dfs_cached_get_rate t_rate
#define unchained_last_run_crashed() crash
#define unchained_last_reset() (crash ? "2 0x800000" : "7 0x20000000")
#define unchained_ram_init t_init
#undef BOOT_WAIT
#include "driver.c"
/* deep sleep and restart, called like the kernel does */
static ssize_t event_store(struct kobject *k, struct kobj_attribute *a, const char *b, size_t n)
{
	if (sysfs_streq(b, "sleep")) pr_info("event: sleep %d\n", ram_pm(NULL, PM_SUSPEND_PREPARE, NULL));
	else if (sysfs_streq(b, "wake")) pr_info("event: wake %d\n", ram_pm(NULL, PM_POST_SUSPEND, NULL));
	else if (sysfs_streq(b, "reboot")) pr_info("event: reboot %d\n", ram_reboot(NULL, 1, NULL));
	return n;
}
static struct kobj_attribute ev = __ATTR_WO(event);
static int __init k_init(void)
{
	struct kobject *k = kobject_create_and_add("unchained", kernel_kobj);
	int ret;
	fw = ioremap(0x7f000000, 0x30000);
	ret = sysfs_create_file(k, &ev.attr);
	ret = t_init(k);
	pr_info("kdriver: init %d\n", ret);
	return 0;
}
module_init(k_init);
MODULE_LICENSE("GPL");
