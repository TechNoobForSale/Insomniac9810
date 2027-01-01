/* just enough of the kernel to run unchained_heat.c on a PC against a simple model of a phone that heats up */
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef long long s64; typedef long long ktime_t;
#define ARRAY_SIZE(a) (sizeof(a) / sizeof(*(a)))
#define max(a, b) ({ __typeof__(a) _a = (a); __typeof__(b) _b = (b); _a > _b ? _a : _b; })
#define min(a, b) ({ __typeof__(a) _a = (a); __typeof__(b) _b = (b); _a < _b ? _a : _b; })
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define max_t(t, a, b) ((t)(a) > (t)(b) ? (t)(a) : (t)(b))
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define PAGE_SIZE 4096
#define __init
#define pr_err printf
#define HZ 250
#define scnprintf snprintf
#define IS_ERR(p) ((unsigned long)(p) > -4096UL)
#define IS_ERR_OR_NULL(p) (!(p) || IS_ERR(p))
static inline int kstrtoint(const char *s, int b, int *v) { char *e; long x = strtol(s, &e, b); if (e == s || (*e && *e != '\n')) return -EINVAL; *v = x; return 0; }
struct kobject { int x; };
struct attribute { int x; };
struct kobj_attribute { struct attribute attr; };
#define __ATTR_RW(n) { { 0 } }
static inline int sysfs_create_file(struct kobject *k, struct attribute *a) { return 0; }
struct work_struct { int x; };
struct delayed_work { int x; };
struct workqueue_struct { int x; };
#define DECLARE_DELAYED_WORK(n, f) struct delayed_work n
static int next_ms;
static struct workqueue_struct the_wq;
#define WQ_UNBOUND 0
#define WQ_HIGHPRI 0
#define WQ_FREEZABLE 0
#define alloc_workqueue(n, f, c) (&the_wq)
#define msecs_to_jiffies(m) (m)
static inline void queue_delayed_work(struct workqueue_struct *w, struct delayed_work *d, int ms) { next_ms = ms; }
static inline void mod_delayed_work(struct workqueue_struct *w, struct delayed_work *d, int ms) { next_ms = ms; }
static s64 now_ms;
static inline ktime_t ktime_get(void) { return now_ms + 1000000; }
static inline s64 ktime_ms_delta(ktime_t a, ktime_t b) { return a - b; }
struct thermal_zone_device { const char *type; double t; };
static struct thermal_zone_device zones[3] = { { "BIG", 40 }, { "LITTLE", 40 }, { "G3D", 40 } };
static inline struct thermal_zone_device *thermal_zone_get_zone_by_name(const char *n) { for (int i = 0; i < 3; i++) if (!strcmp(zones[i].type, n)) return &zones[i]; return (void *)-ENODEV; }
static inline int thermal_zone_get_temp(struct thermal_zone_device *z, int *t) { *t = z->t * 1000; return 0; }
struct cpufreq_frequency_table { unsigned int frequency; };
struct cpufreq_policy { unsigned int cur, max, want; struct { unsigned int max; } user_policy; struct cpufreq_frequency_table *freq_table; int related_cpus; };
#define cpufreq_for_each_valid_entry(pos, table) for (pos = table; pos->frequency; pos++)
static struct cpufreq_frequency_table big_t[] = { {2886000},{2860000},{2704000},{2652000},{2496000},{2314000},{2106000},{2002000},{1924000},{1794000},{1690000},{1586000},{1469000},{1261000},{1170000},{1066000},{962000},{598000},{0} };
static struct cpufreq_frequency_table little_t[] = { {2002000},{1950000},{1794000},{1690000},{1456000},{1248000},{1053000},{598000},{0} };
static struct cpufreq_policy pol[2] = { { 0, 0, 0, { 0 }, little_t, 0 }, { 0, 0, 0, { 0 }, big_t, 1 } };
static inline struct cpufreq_policy *cpufreq_cpu_get(int c) { return &pol[c >= 4]; }
static inline void cpufreq_cpu_put(struct cpufreq_policy *p) {}
struct notifier_block { int (*notifier_call)(struct notifier_block *, unsigned long, void *); };
#define CPUFREQ_ADJUST 0
#define NOTIFY_OK 1
#define CPUFREQ_POLICY_NOTIFIER 1
static struct notifier_block *the_nb;
static inline int cpufreq_register_notifier(struct notifier_block *nb, int l) { the_nb = nb; return 0; }
static inline void cpufreq_verify_within_limits(struct cpufreq_policy *p, unsigned int mn, unsigned int mx) { if (p->max > mx) p->max = mx; }
#define cpumask_test_cpu(c, m) (((c) >= 4) == (m))
static inline int cpufreq_update_policy(int c) { struct cpufreq_policy *p = cpufreq_cpu_get(c); p->max = p->user_policy.max; the_nb->notifier_call(the_nb, CPUFREQ_ADJUST, p); return 0; }
int unchained_gpu_levels(void); int unchained_gpu_clock(int l); int unchained_gpu_user_max(void); int unchained_gpu_cur(void); int unchained_gpu_cap(int khz);
struct pm_qos_request { int v; };
static int ram_min;
#define PM_QOS_BUS_THROUGHPUT 0
#define PM_QOS_BUS_THROUGHPUT_DEFAULT_VALUE 0
#define pm_qos_add_request(r, c, x) (ram_min = (x))
#define pm_qos_update_request(r, x) (ram_min = (x))
