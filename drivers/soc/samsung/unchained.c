// SPDX-License-Identifier: GPL-2.0
/*
 * Unchained9810 kernel: what its parts have in common.
 *
 * /sys/kernel/unchained/version	so that apps know which kernel this is
 */
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/sysfs.h>

#include <soc/samsung/unchained.h>

#define UNCHAINED_VERSION "1.0"

/*
 * The bootloader tells on the command line why the phone started again. The
 * numbers are Samsung's (RR_* in sec_debug): 1 S, 2 W watchdog, 3 D panic,
 * 4 K held keys, 5 M, 6 P lost power, 7 R restart, 8 B, 9 N switched on, 10 T.
 */
static int reset_reason = -1;
static char reset_status[16];

static int __init get_reset_reason(char *s)
{
	return kstrtoint(s, 0, &reset_reason);
}
early_param("sec_debug.reset_reason", get_reset_reason);

static int __init get_reset_status(char *s)
{
	strlcpy(reset_status, s, sizeof(reset_status));
	return 0;
}
early_param("sec_debug.rst_stat", get_reset_status);

bool unchained_last_run_crashed(void)
{
	return (reset_reason >= 1 && reset_reason <= 6) || reset_reason == 10;
}

const char *unchained_last_reset(void)
{
	static char text[40];

	snprintf(text, sizeof(text), "%d %s", reset_reason, reset_status);

	return text;
}

static ssize_t version_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%s\n", UNCHAINED_VERSION);
}
static struct kobj_attribute version_attr = __ATTR_RO(version);

static int __init unchained_init(void)
{
	struct kobject *kobj;
	int ret;

	if (!of_machine_is_compatible("samsung,exynos9810"))
		return -ENODEV;

	kobj = kobject_create_and_add("unchained", kernel_kobj);
	if (!kobj)
		return -ENOMEM;
	ret = sysfs_create_file(kobj, &version_attr.attr);
	if (ret)
		pr_err("unchained: no version file (%d)\n", ret);

	pr_info("unchained: %s, last reset %s\n", UNCHAINED_VERSION, unchained_last_reset());
	ret = unchained_ram_init(kobj);
	if (ret)
		pr_err("unchained: no RAM and crossbar steps (%d)\n", ret);
	ret = unchained_heat_init(kobj);
	if (ret)
		pr_err("unchained: no HeatGuard (%d)\n", ret);

	return 0;
}
/* after the clock and devfreq drivers */
late_initcall_sync(unchained_init);
