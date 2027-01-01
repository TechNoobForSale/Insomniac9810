// SPDX-License-Identifier: GPL-2.0
/*
 * Unchained9810 kernel: HeatGuard
 *
 * Samsung starts to slow the big cores down at 60 C and holds them at 83 C, the
 * GPU at 80 and 88 C. Above 96 C it also switches two big cores off. HeatGuard
 * lets CPU and GPU run up to a limit that the user can choose and then takes
 * single steps of the speed table away, and gives them back one by one. If a step
 * back up was too much, the next try waits twice as long. It looks at where the
 * temperature is going, because the big cores gain 20 C in a fraction of a second.
 * Samsung's limits wait behind it, from 104 C up (exynos_tmu.c), and the chip
 * still switches itself off at 115 C.
 *
 * Samsung ties the RAM to the speed of the big cores: 1794 MHz for 1794 and more,
 * 1539 for 1690, 1014 for 1586 and 845 for 1469 MHz. So one step less for the
 * heat would halve the RAM. HeatGuard keeps the RAM, and the crossbar with it, at
 * its fastest step while the big cores or the GPU run against its limit.
 *
 * /sys/kernel/unchained/
 *   heat_limit	where it starts, in C
 *   heat	temperatures and limits now. Writing anything starts the highest
 *		temperature and the number of steps again
 *
 * The same as in the Insomniac kernel for the Galaxy Tab S6 Lite (Exynos 9611).
 */
#include <linux/cpufreq.h>
#include <linux/cpumask.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/ktime.h>
#include <linux/pm_qos.h>
#include <linux/sysfs.h>
#include <linux/thermal.h>
#include <linux/workqueue.h>

#include <soc/samsung/unchained.h>

#define HEAT_LIMIT		98		/* C */
#define HEAT_LIMIT_MIN		60
#define HEAT_LIMIT_MAX		103		/* Samsung's limits start at 104 */
#define HEAT_RELEASE		3		/* C below the limit */
#define HEAT_HISTORY		8
#define HEAT_AHEAD		150		/* ms to look ahead */
#define HEAT_SPIKE		4		/* C in 80 ms or more. Less can be flicker */
#define HEAT_SETTLE		300		/* ms until a step shows in the temperature */
#define HEAT_WAIT		500		/* ms until a step is given back, doubles */
#define HEAT_WAIT_MAX		16000		/* each time that it was too much */
#define HEAT_COOL		16		/* C below the limit: the load has gone */
#define HEAT_RAM		1794000		/* the RAM's fastest step, kHz */

struct heat_unit {
	const char *zone;
	int cpu;				/* first CPU, -1: GPU */
	unsigned int floor;			/* never slower than this, kHz */
	struct thermal_zone_device *tz;
	int temp;				/* C */
	int brief, mean;			/* of the last 0.1 and 0.4 s, mC */
	int max_temp;
	unsigned int cap;			/* kHz, 0: no limit */
	unsigned int recent[HEAT_HISTORY];	/* speeds, temperatures and */
	int before[HEAT_HISTORY];		/* times of the last checks */
	ktime_t when[HEAT_HISTORY];
	unsigned int steps;			/* steps taken down so far */
	unsigned int wait;			/* ms until the next step up */
	ktime_t changed, raised;
};

static struct heat_unit heat_units[] = {
	{ .zone = "BIG",	.cpu = 4,	.floor = 1469000 },
	{ .zone = "LITTLE",	.cpu = 0,	.floor = 1248000 },
	{ .zone = "G3D",	.cpu = -1,	.floor = 455000 },
};

static int heat_limit = HEAT_LIMIT;
static unsigned int heat_tick;
static bool heat_ready;
static struct workqueue_struct *heat_wq;
static void heat_work_fn(struct work_struct *work);
static DECLARE_DELAYED_WORK(heat_work, heat_work_fn);
static struct pm_qos_request heat_ram;
static bool heat_ram_held;

static void heat_hold_ram(bool hold)
{
	if (hold == heat_ram_held)
		return;
	heat_ram_held = hold;
	pm_qos_update_request(&heat_ram, hold ? HEAT_RAM : PM_QOS_BUS_THROUGHPUT_DEFAULT_VALUE);
}

/* did it run as fast as its limit allows lately? */
static bool heat_at_cap(struct heat_unit *u)
{
	int i;

	for (i = 0; u->cap && i < HEAT_HISTORY; i++)
		if (u->recent[i] >= u->cap)
			return true;

	return false;
}

/* next speed below (dir < 0) or above (dir > 0) khz, 0 if there is none */
static unsigned int heat_next_cpu(struct cpufreq_policy *policy,
					unsigned int khz, int dir)
{
	struct cpufreq_frequency_table *pos;
	unsigned int best = 0;

	cpufreq_for_each_valid_entry(pos, policy->freq_table) {
		if (dir < 0 && pos->frequency < khz)
			best = max(best, pos->frequency);
		if (dir > 0 && pos->frequency > khz)
			best = best ? min(best, pos->frequency) : pos->frequency;
	}

	return best;
}

static unsigned int heat_next_gpu(unsigned int khz, int dir)
{
	unsigned int best = 0, clock;
	int i;

	for (i = 0; i < unchained_gpu_levels(); i++) {
		clock = unchained_gpu_clock(i);
		if (!clock)
			continue;
		if (dir < 0 && clock < khz)
			best = max(best, clock);
		if (dir > 0 && clock > khz)
			best = best ? min(best, clock) : clock;
	}

	return best;
}

static void heat_step(struct heat_unit *u, int dir, int steps)
{
	struct cpufreq_policy *policy = NULL;
	unsigned int from = 0, fastest = 0, next, user_max;
	int i;

	if (u->cpu >= 0) {
		policy = cpufreq_cpu_get(u->cpu);
		if (!policy)
			return;
		user_max = policy->user_policy.max;
	} else {
		user_max = unchained_gpu_user_max();
	}

	/*
	 * A step down starts at the speed that made the heat. An older limit can
	 * be above it, if the user chose a lower maximum since.
	 */
	from = u->cap;
	if (dir < 0) {
		for (i = 0; i < HEAT_HISTORY; i++)
			fastest = max(fastest, u->recent[i]);
		if (!from || from > fastest)
			from = fastest;
		if (from <= u->floor)
			goto out;
	}

	for (i = 0; i < steps; i++) {
		next = policy ? heat_next_cpu(policy, from, dir) :
				heat_next_gpu(from, dir);
		if (dir < 0 && next < u->floor)
			break;
		from = next;
		if (!next)
			break;
	}

	/* back at the speed that the user allows: no limit any more */
	if (dir > 0 && (!from || from >= user_max))
		from = 0;

	if (from == u->cap)
		goto out;

	u->cap = from;
	u->changed = ktime_get();
	if (dir < 0) {
		u->steps++;
		/* was the last step up what made it too hot? */
		if (ktime_ms_delta(u->changed, u->raised) < 2 * HEAT_WAIT + u->wait)
			u->wait = min_t(unsigned int, 2 * u->wait, HEAT_WAIT_MAX);
		/* first the RAM, so it doesn't follow the CPU down */
		if (u->cpu)
			heat_hold_ram(true);
	} else {
		u->raised = u->changed;
	}
	if (policy)
		cpufreq_update_policy(u->cpu);
	else
		unchained_gpu_cap(from);
out:
	if (policy)
		cpufreq_cpu_put(policy);
}

/*
 * The temperature that is coming. The big cores can gain 20 C in a fraction of
 * a second, so acting on the present temperature alone shoots past the limit.
 * But the sensors always flicker by 1 or 2 C, and that is no reason to act. So a
 * slow rise shows as the distance between two averages, and only a fast one
 * counts as it is.
 */
static int heat_ahead(struct heat_unit *u, int temp, ktime_t now)
{
	int i, slot, slow = (u->brief + max(0, u->brief - u->mean) * 5 / 6) / 1000;
	s64 ms;

	for (i = 1; i < HEAT_HISTORY; i++) {
		slot = (heat_tick - i) % HEAT_HISTORY;
		ms = ktime_ms_delta(now, u->when[slot]);
		if (ms < 80)
			continue;
		if (ms > 2000 || temp < u->before[slot] + HEAT_SPIKE)
			break;
		return max(slow, temp + min_t(int, 20, (temp - u->before[slot]) *
					      HEAT_AHEAD / (int)ms));
	}

	return slow;
}

static void heat_check(struct heat_unit *u)
{
	struct cpufreq_policy *policy;
	unsigned int cur = 0, wait;
	int temp, ahead, ms, limit = READ_ONCE(heat_limit);
	ktime_t now;
	s64 since;

	if (IS_ERR_OR_NULL(u->tz)) {
		u->tz = thermal_zone_get_zone_by_name(u->zone);
		if (IS_ERR(u->tz))
			return;
	}
	if (thermal_zone_get_temp(u->tz, &temp))
		return;

	u->temp = temp / 1000;
	u->max_temp = max(u->max_temp, u->temp);

	now = ktime_get();
	ms = min_t(s64, 1000, ktime_ms_delta(now, u->when[(heat_tick - 1) % HEAT_HISTORY]));
	u->brief += (temp - u->brief) * ms / (ms + 100);
	u->mean += (temp - u->mean) * ms / (ms + 400);
	temp = u->temp;
	/* only near the limit: a short peak far below it is nobody's business */
	ahead = temp >= limit - 12 ? max(heat_ahead(u, temp, now), temp - 1) : temp;
	u->before[heat_tick % HEAT_HISTORY] = temp;
	u->when[heat_tick % HEAT_HISTORY] = now;

	if (u->cpu >= 0) {
		policy = cpufreq_cpu_get(u->cpu);
		if (policy) {
			cur = policy->cur;
			cpufreq_cpu_put(policy);
		}
	} else {
		cur = unchained_gpu_cur();
	}
	u->recent[heat_tick % HEAT_HISTORY] = cur;

	since = ktime_ms_delta(now, u->changed);

	wait = max_t(unsigned int, u->wait, HEAT_WAIT);
	if (u->mean <= (limit - HEAT_COOL) * 1000)
		wait = HEAT_WAIT;
	u->wait = wait;

	/* one step for every 3 C that it is, or will be, too hot */
	if (ahead >= limit && (since >= HEAT_SETTLE || (since >= 80 && ahead > limit))) {
		/* if the last step up did it, it's enough to take that one back */
		if (temp < limit + 2 && u->cap && ktime_ms_delta(now, u->raised) < 1000)
			ahead = limit;
		heat_step(u, -1, min(4, 1 + (ahead - limit) / 3));
	}
	else if (u->cap && u->mean <= (limit - HEAT_RELEASE) * 1000 && since >= wait)
		heat_step(u, 1, 1);
}

static void heat_work_fn(struct work_struct *work)
{
	unsigned int busy = 0;
	int i, delay, hot = 0;

	heat_tick++;
	for (i = 0; i < ARRAY_SIZE(heat_units); i++) {
		struct heat_unit *u = &heat_units[i];

		heat_check(u);
		hot = max(hot, u->temp + HEAT_LIMIT - heat_limit);
		if (u->cpu >= 0)
			busy = max(busy, u->recent[heat_tick % HEAT_HISTORY]);
	}
	heat_hold_ram(heat_at_cap(&heat_units[0]) || heat_at_cap(&heat_units[2]));

	/* a cold phone can get hot within half a second once the clocks are up */
	if (hot >= 80)
		delay = 20;
	else if (hot >= 60)
		delay = 40;
	else if (hot >= 50 || busy > 1300000)
		delay = 100;
	else
		delay = 500;

	queue_delayed_work(heat_wq, &heat_work, msecs_to_jiffies(delay));
}

/* the sensors' interrupts call this, so a sudden peak isn't missed */
void unchained_heat_kick(void)
{
	if (READ_ONCE(heat_ready))
		mod_delayed_work(heat_wq, &heat_work, 0);
}

static int heat_policy_notifier(struct notifier_block *nb,
				unsigned long event, void *data)
{
	struct cpufreq_policy *policy = data;
	int i;

	if (event != CPUFREQ_ADJUST)
		return NOTIFY_OK;

	for (i = 0; i < ARRAY_SIZE(heat_units); i++) {
		struct heat_unit *u = &heat_units[i];
		unsigned int cap = READ_ONCE(u->cap);

		if (u->cpu >= 0 && cap && cpumask_test_cpu(u->cpu, policy->related_cpus))
			cpufreq_verify_within_limits(policy, 0, cap);
	}

	return NOTIFY_OK;
}

static struct notifier_block heat_policy_nb = {
	.notifier_call = heat_policy_notifier,
};

static ssize_t heat_show(struct kobject *kobj, struct kobj_attribute *attr,
				char *buf)
{
	ssize_t len = 0;
	int i;

	for (i = 0; i < ARRAY_SIZE(heat_units); i++) {
		struct heat_unit *u = &heat_units[i];

		len += scnprintf(buf + len, PAGE_SIZE - len,
			"%s now %d C, highest %d C, HeatGuard limit %u kHz, steps down %u\n",
			u->zone, u->temp, u->max_temp, u->cap, u->steps);
	}

	return len;
}

/* writing anything starts a new measurement */
static ssize_t heat_store(struct kobject *kobj, struct kobj_attribute *attr,
				const char *buf, size_t count)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(heat_units); i++) {
		heat_units[i].max_temp = 0;
		heat_units[i].steps = 0;
	}

	return count;
}

static ssize_t heat_limit_show(struct kobject *kobj,
				struct kobj_attribute *attr, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%d\n", heat_limit);
}

static ssize_t heat_limit_store(struct kobject *kobj,
		struct kobj_attribute *attr, const char *buf, size_t count)
{
	int val, ret;

	ret = kstrtoint(buf, 0, &val);
	if (ret)
		return ret;
	if (val < HEAT_LIMIT_MIN || val > HEAT_LIMIT_MAX)
		return -EINVAL;

	WRITE_ONCE(heat_limit, val);
	unchained_heat_kick();

	return count;
}

static struct kobj_attribute heat_attr = __ATTR_RW(heat);
static struct kobj_attribute heat_limit_attr = __ATTR_RW(heat_limit);

int __init unchained_heat_init(struct kobject *kobj)
{
	if (sysfs_create_file(kobj, &heat_attr.attr) ||
	    sysfs_create_file(kobj, &heat_limit_attr.attr))
		pr_err("unchained: no HeatGuard files\n");

	heat_wq = alloc_workqueue("heatguard",
				  WQ_UNBOUND | WQ_HIGHPRI | WQ_FREEZABLE, 1);
	if (!heat_wq)
		return -ENOMEM;

	pm_qos_add_request(&heat_ram, PM_QOS_BUS_THROUGHPUT, PM_QOS_BUS_THROUGHPUT_DEFAULT_VALUE);
	cpufreq_register_notifier(&heat_policy_nb, CPUFREQ_POLICY_NOTIFIER);
	WRITE_ONCE(heat_ready, true);
	queue_delayed_work(heat_wq, &heat_work, HZ);

	return 0;
}
