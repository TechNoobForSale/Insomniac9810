#include "mock.h"
#include "heat.inc"
static const int gt[] = { 1053000, 949000, 910000, 851500, 812500, 767000, 728000, 682500, 650000, 598000, 572000, 546000, 455000, 385000, 338000, 299000, 260000 };
static int gpu_user = 598000, gpu_heat, gpu_on;
int unchained_gpu_levels(void) { return ARRAY_SIZE(gt); }
int unchained_gpu_clock(int l) { return l < 0 || l >= ARRAY_SIZE(gt) ? 0 : gt[l]; }
int unchained_gpu_user_max(void) { return gpu_user; }
int unchained_gpu_cur(void) { int m = gpu_heat && gpu_heat < gpu_user ? gpu_heat : gpu_user; return gpu_on ? m : 0; }
int unchained_gpu_cap(int khz) { gpu_heat = khz; return 0; }
/*
 * @cw, @gw: watts of the big cores at 2314 MHz and of the GPU at 598, both with the
 * third power of the clock. @cb: C that the big cores are above the phone per watt
 * (fast part), the rest heats the phone itself up slowly.
 */
static int bad; static double noise[3];
static int flick;	/* C that the sensors flicker up and down, and the load by 8 % each way */
/* Samsung's RAM speed for a speed of the big cores */
static int ram_of(unsigned big) { return big >= 1794000 ? 1794 : big >= 1690000 ? 1539 : big >= 1586000 ? 1014 : big >= 1469000 ? 845 : 676; }
static void run(const char *name, int big, int little, int gpu, double cw, double gw, int secs, int rest, int lim)
{
	double body = 35, fast[3] = { 0, 0, 0 }; int peak = 0, late = 0, lowest = 1 << 30, low_g = 1 << 30, changes = 0, maxdrop = 0; unsigned last = 0; s64 due = 0; int irq = 0; double sum = 0, ram = 0, mean_t = 0, load_f = 1; int n = 0, nt = 0; char b[500]; srand(1);
	memset(heat_units[0].recent, 0, sizeof(heat_units[0].recent));
	for (int i = 0; i < 3; i++) { heat_units[i].cap = heat_units[i].steps = heat_units[i].max_temp = 0; zones[i].t = 40; }
	heat_limit = lim; gpu_heat = 0; gpu_user = gpu; pol[1].user_policy.max = pol[1].max = big; pol[0].user_policy.max = pol[0].max = little;
	s64 start = now_ms;
	for (; now_ms < start + (secs + rest) * 1000LL; now_ms++) {
		int load = now_ms < start + secs * 1000LL;
		gpu_on = load && gw > 0;
		pol[1].cur = load ? pol[1].max : 598000; pol[0].cur = load ? pol[0].max : 598000;
		double fb = pol[1].cur / 2314e3, fg = unchained_gpu_cur() / 598e3, pc = load ? cw * fb * fb * fb : 0.1, pg = gw * fg * fg * fg, pl = load ? 0.5 : 0.05;
		if (flick && now_ms % 100 == 0) load_f = 1 + (rand() % 101 - 50) / 600.0;
		pc *= flick ? load_f : 1;
		body += ((pc + pg + pl) * 5.5 - (body - 30)) / 60000;
		double to[3] = { pc * 7 + pg * 1.5, pl * 7 + pc * 3, pg * 6 + pc * 1.5 };
		for (int i = 0; i < 3; i++) { fast[i] += (to[i] - fast[i]) / 400; zones[i].t = body + fast[i] + (flick && now_ms % 20 == 0 ? noise[i] = rand() % (2 * flick + 1) - flick : noise[i]); }
		int hot = max(zones[0].t, zones[2].t) >= 104;	/* the sensors' first interrupt */
		if (hot && !irq) { unchained_heat_kick(); due = now_ms; }
		irq = hot;
		if (now_ms >= due) { heat_work_fn(NULL); due = now_ms + next_ms; }
		unsigned c = pol[1].max;
		if (load) {
			int t = max(zones[0].t, zones[2].t);
			peak = max(peak, t); if (now_ms > start + 5000) late = max(late, t);
			lowest = min(lowest, (int)c); low_g = min(low_g, unchained_gpu_cur()); sum += c; n++; ram += max(ram_of(c), ram_min / 1000); if (now_ms > start + 5000) { mean_t += zones[0].t; nt++; }
			if (last && c != last) { changes++; int a = 0, d = 0; for (int i = 0; big_t[i].frequency; i++) { if (big_t[i].frequency == last) a = i; if (big_t[i].frequency == c) d = i; } maxdrop = max(maxdrop, d - a); }
			last = c;
		}
	}
	printf("%-34s limit %3d: peak %3d C, later %3d C | big cores average %4.0f, lowest %4d MHz, %3d changes, biggest drop %d steps, %4.1f C | RAM average %4.0f | GPU lowest %4d | afterwards %s\n", name, lim, peak, late, sum / n / 1000, lowest / 1000, changes, maxdrop, mean_t / nt, ram / n, gw > 0 ? low_g / 1000 : 0, heat_units[0].cap || heat_units[2].cap || gpu_heat ? "STILL LIMITED" : "free");
	if (heat_units[0].cap || heat_units[1].cap || gpu_heat || lowest < min(1469000, big) || (gw > 0 && low_g < 455000) || (peak > lim + (big > 2800000 ? 12 : 5) && big > 1469000)) { bad++; puts("   ^^^ WRONG"); }
	heat_show(NULL, NULL, b); (void)b;
}
int main(void)
{
	struct kobject k; unchained_heat_init(&k);
	run("light load", 1794000, 1794000, 598000, 2, 1.5, 60, 20, 98);
	run("3DMark, 1794 + GPU 598", 1794000, 1794000, 598000, 4.5, 4, 120, 30, 98);
	run("all cores 2314", 2314000, 2002000, 598000, 9, 0, 120, 30, 98);
	run("all cores 2886, no GPU", 2886000, 2002000, 598000, 7, 0, 60, 30, 98);
	run("GPU 767 with 2314", 2314000, 1794000, 767000, 6, 5, 180, 30, 98);
	run("the same, limit 80", 2314000, 1794000, 767000, 6, 5, 180, 60, 80);
	run("the same, limit 103", 2314000, 1794000, 767000, 6, 5, 180, 30, 103);
	run("user's maximum below the floor", 1170000, 1053000, 455000, 9, 9, 60, 60, 60);
	puts("with sensors that flicker by 1 C each way and a load that changes ten times a second:"); flick = 1;
	run("the user's test, 1794, no GPU", 1794000, 1794000, 598000, 8, 0, 60, 20, 70);
	run("the same, limit 98", 1794000, 1794000, 598000, 9, 0, 120, 30, 98);
	run("all cores 2314", 2314000, 2002000, 598000, 9, 0, 120, 30, 98);
	run("all cores 2886, no GPU", 2886000, 2002000, 598000, 7, 0, 60, 30, 98);
	run("GPU 767 with 2314", 2314000, 1794000, 767000, 6, 5, 180, 30, 98);
	run("the same, limit 80", 2314000, 1794000, 767000, 6, 5, 180, 60, 80);
	char *w[] = { "98\n", "59", "104", "x", "-1", "103" };
	for (int i = 0; i < 6; i++) printf("heat_limit %s -> %d, now %d\n", strtok(strdup(w[i]), "\n"), (int)heat_limit_store(NULL, NULL, w[i], strlen(w[i])), heat_limit);
	puts(bad ? "TEST FAILED" : "TEST ok"); return !!bad;
}
