// SPDX-License-Identifier: GPL-2.0
/*
 * Unchained9810 kernel: the user's own limits for the GPU, its voltages, and a
 * measurement of the clock it really runs at.
 */

#include <linux/delay.h>
#include <linux/ktime.h>
#include <linux/math64.h>

#include <mali_kbase.h>
#include <device/mali_kbase_device.h>
#include <backend/gpu/mali_kbase_pm_internal.h>
#include <mali_kbase_hwaccess_time.h>

#include <gpex_clock.h>
#include <gpex_dvfs.h>
#include <gpex_pm.h>
#include <gpex_utils.h>
#include <gpexbe_devicetree.h>

#include <soc/samsung/cal-if.h>
#include <soc/samsung/unchained.h>

#include "gpex_clock_internal.h"

static struct _clock_info *clk_info;

/*
 * The GPU has faster steps than Samsung gave it. It starts with Samsung's
 * maximum, and only a write to /sys/kernel/gpu/gpu_max_clock lets it go higher.
 *
 * This limit is a lock of its own (USER_LOCK). Samsung's services and xxTR's
 * start script write to dvfs_max_lock and unlock_freqs, and "unlocking" there
 * must not let the GPU climb to speeds that nobody chose.
 */
int gpex_unchained_ceiling(void)
{
	return clk_info ? clk_info->user_max_lock[USER_LOCK] : GPU_STOCK_MAX;
}

/* for HeatGuard, drivers/soc/samsung/unchained_heat.c */
int unchained_gpu_levels(void)
{
	return clk_info ? clk_info->table_size : 0;
}

int unchained_gpu_clock(int level)
{
	if (level < 0 || level >= unchained_gpu_levels())
		return 0;

	return clk_info->table[level].clock;
}

int unchained_gpu_user_max(void)
{
	return gpex_unchained_ceiling();
}

int unchained_gpu_cur(void)
{
	return clk_info && gpex_pm_get_power_status() ? clk_info->cur_clock : 0;
}

int unchained_gpu_cap(int khz)
{
	if (!clk_info)
		return -ENODEV;

	return gpex_clock_lock_clock(khz ? GPU_CLOCK_MAX_LOCK : GPU_CLOCK_MAX_UNLOCK,
				     HEATGUARD_LOCK, khz);
}

static ssize_t show_user_max(char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%d\n", gpex_unchained_ceiling());
}
CREATE_SYSFS_KOBJECT_READ_FUNCTION(show_user_max)

/* a speed of the table, or 0 for Samsung's maximum */
static ssize_t set_user_max(const char *buf, size_t count)
{
	int clock, ret;

	if (kstrtoint(buf, 0, &clock) || clock < 0)
		return -EINVAL;
	if (!clock)
		clock = GPU_STOCK_MAX;
	if (clock > clk_info->gpu_max_clock)
		clock = clk_info->gpu_max_clock;
	clock = gpex_get_valid_gpu_clock(clock, false);
	if (clock <= 0)
		return -EINVAL;

	ret = gpex_clock_lock_clock(GPU_CLOCK_MAX_LOCK, USER_LOCK, clock);

	return ret ? -EINVAL : count;
}
CREATE_SYSFS_KOBJECT_WRITE_FUNCTION(set_user_max)

static ssize_t show_user_min(char *buf)
{
	int clock = clk_info->user_min_lock[USER_LOCK];

	return scnprintf(buf, PAGE_SIZE, "%d\n", clock > 0 ? clock : clk_info->gpu_min_clock);
}
CREATE_SYSFS_KOBJECT_READ_FUNCTION(show_user_min)

static ssize_t set_user_min(const char *buf, size_t count)
{
	int clock, ret;

	if (kstrtoint(buf, 0, &clock) || clock < 0)
		return -EINVAL;
	if (clock > gpex_unchained_ceiling())
		clock = gpex_unchained_ceiling();
	clock = gpex_get_valid_gpu_clock(clock, true);
	if (clock < 0)
		return -EINVAL;

	if (clock <= clk_info->gpu_min_clock)
		ret = gpex_clock_lock_clock(GPU_CLOCK_MIN_UNLOCK, USER_LOCK, 0);
	else
		ret = gpex_clock_lock_clock(GPU_CLOCK_MIN_LOCK, USER_LOCK, clock);

	return ret ? -EINVAL : count;
}
CREATE_SYSFS_KOBJECT_WRITE_FUNCTION(set_user_min)

/* "<kHz> <uV>" per line, as xxTR's app knows it */
static ssize_t show_volt_table(char *buf)
{
	ssize_t len = 0;
	int i;

	for (i = 0; i < clk_info->table_size; i++)
		len += scnprintf(buf + len, PAGE_SIZE - len, "%d %d\n",
				 clk_info->table[i].clock, clk_info->table[i].voltage);

	return len;
}
CREATE_SYSFS_DEVICE_READ_FUNCTION(show_volt_table)

/*
 * "<kHz> <uV>" for one step, or a list with a voltage for every step from the
 * fastest to the slowest. fvmap_patch() checks each voltage.
 */
static ssize_t set_volt_table(const char *buf, size_t count)
{
	int val[32], n = 0, used, i, ret = 0;
	const char *p = buf;

	while (n < ARRAY_SIZE(val) && sscanf(p, "%d%n", &val[n], &used) == 1) {
		p += used;
		n++;
	}

	if (n == 2)
		ret = fvmap_patch(GPU_DVFS_TYPE, val[0], val[1]);
	else if (n == clk_info->table_size)
		for (i = 0; i < n && !ret; i++)
			ret = fvmap_patch(GPU_DVFS_TYPE, clk_info->table[i].clock, val[i]);
	else
		ret = -EINVAL;

	gpex_clock_update_config_data_from_dt();

	return ret ? ret : count;
}
CREATE_SYSFS_DEVICE_WRITE_FUNCTION(set_volt_table)

/*
 * @set: speed that the driver asked for, @pll: speed that the PLL's setting
 * makes, @real: cycles that the GPU counted in 20 ms
 */
int unchained_gpu_measure(unsigned int *set, unsigned int *pll, unsigned int *real)
{
	struct kbase_device *kbdev;
	ktime_t t0, t1;
	u64 c0, c1;

	if (!clk_info || !clk_info->kbdev)
		return -ENODEV;
	kbdev = clk_info->kbdev;

	/* switches the GPU on and keeps it on */
	kbase_pm_context_active(kbdev);
	kbase_pm_wait_for_l2_powered(kbdev);
	kbase_pm_request_gpu_cycle_counter(kbdev);
	usleep_range(1000, 1500);

	c0 = kbase_backend_get_cycle_cnt(kbdev);
	t0 = ktime_get();
	msleep(20);
	c1 = kbase_backend_get_cycle_cnt(kbdev);
	t1 = ktime_get();

	*pll = 0;
	gpex_pm_lock();
	if (gpex_pm_get_status(false))
		*pll = fvmap_read_pll(gpexbe_devicetree_get_int(g3d_cmu_cal_id));
	gpex_pm_unlock();
	*set = clk_info->cur_clock;

	kbase_pm_release_gpu_cycle_counter(kbdev);
	kbase_pm_context_idle(kbdev);

	if (c1 <= c0)
		return -EIO;
	*real = div64_u64((c1 - c0) * 1000000ULL, ktime_to_ns(ktime_sub(t1, t0)));

	return 0;
}

/* "<asked for> <PLL> <counted>" in kHz */
static ssize_t show_real_clock(char *buf)
{
	unsigned int set, pll, real;
	int ret;

	ret = unchained_gpu_measure(&set, &pll, &real);
	if (ret)
		return ret;

	return scnprintf(buf, PAGE_SIZE, "%u %u %u\n", set, pll, real);
}
CREATE_SYSFS_KOBJECT_READ_FUNCTION(show_real_clock)

/* before anything can ask for a clock */
void gpex_unchained_init(struct _clock_info *info)
{
	int i;

	clk_info = info;

	/* without Samsung's maximum in the table there is nothing to hold back */
	for (i = 0; i < info->table_size; i++)
		if (info->table[i].clock == GPU_STOCK_MAX)
			break;
	if (i == info->table_size)
		return;

	info->user_max_lock[USER_LOCK] = GPU_STOCK_MAX;
	info->max_lock = GPU_STOCK_MAX;
}

void gpex_unchained_sysfs_init(void)
{
	GPEX_UTILS_SYSFS_DEVICE_FILE_ADD(volt_table, show_volt_table, set_volt_table);
	GPEX_UTILS_SYSFS_KOBJECT_FILE_ADD(gpu_max_clock, show_user_max, set_user_max);
	GPEX_UTILS_SYSFS_KOBJECT_FILE_ADD(gpu_min_clock, show_user_min, set_user_min);
	GPEX_UTILS_SYSFS_KOBJECT_FILE_ADD_RO(gpu_real_clock, show_real_clock);
}
