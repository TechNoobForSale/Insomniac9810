// Insomniac 9810 lab: how much do the CPU and the GPU of the Galaxy Note 9 move to and from the RAM, and is the data right?
//   n9bw compare <rounds> "<setting>" ...	the settings take turns, so heat and other apps hit each of them the same way
//   n9bw big <rounds> "<setting>" ...	the same, only the four big cores
//   n9bw stress <seconds> ["<setting>"]	checks data with CPU and GPU at once, ends at the first wrong word. The setting stays
//   n9bw flip <seconds> ["<setting>"]	the same while the RAM changes between 1014 MHz and its top step all the time
//   n9bw rails					supplies of RAM and INT in uV, with both at their top speed
//   n9bw watchdog				lets the hardware restart the phone 20 s after a freeze, until this program ends
// A setting is a line for /proc/insomniac_n9step, such as "stock" or "ram 2002 862 road 1166 850". "int400" in front of it
// keeps the INT clock at 400 MHz, otherwise it is held at 534. "cpu1469" in front of it holds the big cores at 1469 MHz,
// otherwise all CPU cores run at 1794 MHz, which is the limit here too. The GPU runs at its highest clock.
// The data check keeps out of the vector registers, see n9data.c ("plain registers" in n9_lab3b.sh looks for this line).
// Exit code: 0 fine, 1 can't run, 2 wrong data or a GPU that hangs, 3 the supply isn't what the setting asked for.
#define _GNU_SOURCE
#include <EGL/egl.h>
#include <GLES3/gl31.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/watchdog.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "n9data.h"

#define MB (1024UL * 1024)
#ifdef SMALL				/* only for the emulator */
#define SPD MB
#define CHK MB
#define CHN MB
#else
#define SPD (24 * MB)			/* per core, speed */
#define CHK (64 * MB)			/* per core, data check */
#define CHN (48 * MB)			/* delay */
#endif
#define BUF (48 * MB)			/* GPU */
#define ITEMS (BUF / 64)		/* one work item moves 64 bytes */
#define NT 8
#define CPU_KHZ 1794000			/* never more: the phone switched itself off at 2314 on four big cores */
#define RAM_LOW 1014000
#define RAM_KHZ 1794000
#define INT_KHZ 534000
#define INT_SLOW 400000
#define SEC 0.2
#define MAXS 6
#define MAXR 20
#define COOL 65				/* C, before each measurement */
#define HOT 88				/* the data check takes a break */
#define CTL "/proc/insomniac_n9step"
#define KG "/sys/kernel/gpu/"

enum { READ, WRITE, COPY, DELAY, GREAD, GWRITE, GCOPY, ALL };
static const struct { const char *name; int op, first, last; } tests[] = {
	{ "CPU read, 8 cores", READ, 0, 7 },
	{ "CPU write, 8 cores", WRITE, 0, 7 },
	{ "CPU copy, 8 cores", COPY, 0, 7 },
	{ "CPU read, 4 big", READ, 4, 7 },
	{ "CPU write, 4 big", WRITE, 4, 7 },
	{ "CPU copy, 4 big", COPY, 4, 7 },
	{ "CPU delay, ns", DELAY, 5, 5 },
	{ "GPU read", GREAD, 0, 0 },
	{ "GPU write", GWRITE, 0, 0 },
	{ "GPU copy", GCOPY, 0, 0 },
	{ "GPU + 4 big, read", ALL, 4, 7 },
};
#define TESTS (int)(sizeof(tests) / sizeof(tests[0]))

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}

/************************ files ************************/
static const char *path(const char *p)
{
	static char b[4][256];
	static int n;
	const char *r = getenv("N9_ROOT");

	n = (n + 1) & 3;
	snprintf(b[n], 256, "%s%s", r ? r : "", p);
	return b[n];
}
static int put(const char *p, const char *text)
{
	int fd = open(path(p), O_WRONLY | O_TRUNC), ok;

	if (fd < 0)
		return -1;
	ok = write(fd, text, strlen(text)) == (ssize_t)strlen(text);
	close(fd);
	return ok ? 0 : -1;
}
static int get(const char *p, char *b, size_t size)
{
	int fd = open(path(p), O_RDONLY), r = fd < 0 ? -1 : read(fd, b, size - 1);

	if (fd >= 0)
		close(fd);
	b[r > 0 ? r : 0] = 0;
	b[strcspn(b, "\n")] = 0;
	return r;
}
/* the file "want" next to the file "name" that holds this text, in folder 0 to 99 */
static void find(char *out, size_t size, const char *dir, const char *name, const char *text, const char *want)
{
	char p[128], b[64];

	for (int i = 0; i < 100; i++) {
		snprintf(p, sizeof(p), "%s%d/%s", dir, i, name);
		if (get(p, b, sizeof(b)) > 0 && !strcmp(b, text)) {
			snprintf(out, size, "%s%d/%s", dir, i, want);
			return;
		}
	}
	*out = 0;
}
static char rail[2][96], zone[2][96];
static int number(const char *p)
{
	char b[32];
	return *p && get(p, b, sizeof(b)) > 0 ? atoi(b) : 0;
}
static int temp(void)
{
	int a = number(zone[0]) / 1000, b = number(zone[1]) / 1000;
	return a > b ? a : b;
}

enum { RAM, INT, INT_MAX_, BIG_MIN, BIG_MAX, LIT_MIN, CORES, RAM_MAX, HOLDS };
static const char *dev[HOLDS] = {
	"/dev/bus_throughput", "/dev/device_throughput", "/dev/device_throughput_max",
	"/dev/cluster1_freq_min", "/dev/cluster1_freq_max", "/dev/cluster0_freq_min", "/dev/cpu_online_min",
	"/dev/bus_throughput_max",
};
static int qos[HOLDS];
/* -1: let go */
static void hold(int i, int v)
{
	if (qos[i] < 0)			/* INT_MAX_: lab kernel 3 and the old kernel don't have it */
		return;
	if (write(qos[i], &v, 4) != 4)
		printf("  can't hold %s\n", dev[i]);
}
static char gpu_max[32];
static int big = CPU_KHZ;

/*
 * The kernel lets the app's minimum win over every limit, so for a slower test it has to go down first. The app
 * makes the file read-only to keep Android away from it, and then root can't write to it either.
 */
#define BIG_FREQ "/sys/devices/system/cpu/cpu4/cpufreq/"
static char big_min[32];
static mode_t big_mode;
static int lowered;

static void minimum(const char *v)
{
	chmod(path(BIG_FREQ "scaling_min_freq"), 0644);
	if (put(BIG_FREQ "scaling_min_freq", v))
		printf("  can't change the minimum of the big cores\n");
	chmod(path(BIG_FREQ "scaling_min_freq"), big_mode);
}
static void cpu(int on)
{
	int low = on && big < atoi(big_min);
	char b[16];

	snprintf(b, sizeof(b), "%d", big);
	if (low || lowered)
		minimum(low ? b : big_min);
	lowered = low;
	hold(BIG_MAX, on ? big : -1);
	hold(BIG_MIN, on ? big : -1);
	hold(LIT_MIN, on ? CPU_KHZ : -1);
}
/* NULL: leave the setting as it is */
static int set(const char *s)
{
	int r = 0, slow = 0;

	if (s)
		big = CPU_KHZ;
	for (; s && (!strncmp(s, "int400", 6) || !strncmp(s, "cpu", 3)); s += strcspn(s, " "), s += strspn(s, " ")) {
		if (*s == 'i') {
			if (qos[INT_MAX_] < 0)
				return errno = ENODEV, -1;
			slow = 1;
		} else {
			int mhz = atoi(s + 3);

			if (mhz < 650 || mhz > CPU_KHZ / 1000)
				return errno = EINVAL, -1;
			big = mhz * 1000;
		}
	}
	if (s) {	/* the module lets the RAM wait at 1014 MHz for a change */
		hold(RAM_MAX, -1);
		hold(RAM, -1);
		hold(INT, -1);
		hold(INT_MAX_, -1);
		r = put(CTL, *s ? s : "stock");
	}
	hold(INT, slow ? -1 : INT_KHZ);
	hold(INT_MAX_, slow ? INT_SLOW : -1);
	hold(RAM, RAM_KHZ);
	hold(CORES, NT);
	cpu(1);
	put(KG "gpu_min_clock", gpu_max);
	usleep(100000);
	return r;
}
/* what the module says, and what the supplies say, with the RAM at its top speed. 0: supplies and clocks are right */
static int state(char *b, size_t size)
{
	int mif = number(rail[0]), vint = number(rail[1]), a = 0, c = 0, ram = 0, road = 0, ram_now = 0, road_now = 0;
	char *p;

	if (get(CTL, b, size - 110) <= 0)
		return -1;
	sscanf(b, "top ram %d MHz %d uV", &ram, &a);
	p = strstr(b, "road ");
	if (p)
		sscanf(p, "road %d MHz %d uV", &road, &c);
	p = strstr(b, "now ram ");		/* read from the clock registers, kHz */
	if (p)
		sscanf(p, "now ram %d road %d kHz", &ram_now, &road_now);
	snprintf(b + strlen(b), size - strlen(b), " | measured: RAM %d uV, INT %d uV at %d MHz, big cores %d MHz", mif, vint,
		 number("/sys/class/devfreq/17000020.devfreq_int/cur_freq") / 1000,
		 number(BIG_FREQ "scaling_cur_freq") / 1000);
	/* INT only has its top voltage at its top speed */
	return !mif || mif < a - 6250 || (vint < c - 6250 && !strstr(b, "at 400 MHz")) ||
		abs(ram_now - ram * 1000) > 1000 || abs(road_now - road * 1000) > 1000 ? -1 : 0;
}
static char before[200];		/* the setting from before the test, empty: leave it */

static void finish(void)
{
	hold(RAM_MAX, -1);
	hold(RAM, -1);
	cpu(0);
	if (*before)
		put(CTL, before);
	put(KG "gpu_min_clock", "0");
}
static void quit(int sig)
{
	finish();
	_exit(128 + sig);
}

/************************ CPU ************************/
static char *src[NT], *dst[NT];
static uint32_t *chain;
static volatile int go, stop, rest;
static struct { uint64_t n; char pad[120]; } done[NT];
static int op;

static void pin(int core)
{
	cpu_set_t s;
	CPU_ZERO(&s);
	CPU_SET(core, &s);
	sched_setaffinity(0, sizeof(s), &s);
}
#ifdef __aarch64__
static void rd(const char *p, size_t n)
{
	const char *e = p + n;
	__asm__ volatile(
		"1: ldp q0,q1,[%0]\n ldp q2,q3,[%0,#32]\n"
		"prfm pldl1strm,[%0,#512]\n"
		"add %0,%0,#64\n cmp %0,%1\n b.lo 1b\n"
		: "+r"(p) : "r"(e) : "v0", "v1", "v2", "v3", "cc", "memory");
}
static void wr(char *p, size_t n)
{
	char *e = p + n;
	__asm__ volatile(
		"movi v0.16b,#0x5a\n"
		"1: stp q0,q0,[%0]\n stp q0,q0,[%0,#32]\n"
		"add %0,%0,#64\n cmp %0,%1\n b.lo 1b\n"
		: "+r"(p) : "r"(e) : "v0", "cc", "memory");
}
static void cp(char *d, const char *s, size_t n)
{
	const char *e = s + n;
	__asm__ volatile(
		"1: ldp q0,q1,[%0]\n ldp q2,q3,[%0,#32]\n"
		"prfm pldl1strm,[%0,#512]\n"
		"stp q0,q1,[%1]\n stp q2,q3,[%1,#32]\n"
		"add %0,%0,#64\n add %1,%1,#64\n cmp %0,%2\n b.lo 1b\n"
		: "+r"(s), "+r"(d) : "r"(e)
		: "v0", "v1", "v2", "v3", "cc", "memory");
}
#else	/* only to try the program on a PC */
static void rd(const char *p, size_t n) { static volatile uint64_t x; uint64_t s = 0; for (size_t i = 0; i < n / 8; i++) s += ((const uint64_t *)p)[i]; x = s; }
static void wr(char *p, size_t n) { memset(p, 0x5a, n); }
static void cp(char *d, const char *s, size_t n) { memcpy(d, s, n); }
#endif
static void *worker(void *a)
{
	long id = (long)a;
	uint64_t n = 0;

	pin(id);
	while (!go)
		;
	while (!stop)
		for (size_t o = 0; o < SPD && !stop; o += MB / 4) {
			if (op == READ)
				rd(src[id] + o, MB / 4);
			else if (op == WRITE)
				wr(dst[id] + o, MB / 4);
			else
				cp(dst[id] + o, src[id] + o, MB / 4);
			n += MB / 4;
		}
	done[id].n = n;
	return 0;
}
static double gpu_speed(int k);
/* GB/s, with "gpu" the GPU reads at the same time. A copy counts what it copies. */
static double bandwidth(int t, int gpu)
{
	pthread_t th[NT];
	uint64_t s = 0;
	double a, b, g = 0;

	op = gpu ? READ : tests[t].op;
	go = stop = 0;
	for (long i = tests[t].first; i <= tests[t].last; i++)
		pthread_create(&th[i], 0, worker, (void *)i);
	usleep(20000);
	a = now();
	go = 1;
	if (gpu)
		g = gpu_speed(0);
	else
		usleep(SEC * 1e6);
	stop = 1;
	b = now();
	for (int i = tests[t].first; i <= tests[t].last; i++)
		pthread_join(th[i], 0), s += done[i].n;
	return g < 0 ? g : g + s / (b - a) / 1e9;
}
/* a chain of additions, each takes one clock: what a big core really runs at, MHz */
static void *counted(void *a)
{
	double best = 1;

	pin(6);
	for (int i = 0; i < 8; i++) {
		double t = now();
		long n = 20000, x = 0;
#ifdef __aarch64__
		__asm__ volatile("1:\n .rept 50\n add %0,%0,#1\n .endr\n subs %1,%1,#1\n b.ne 1b\n" : "+r"(x), "+r"(n) : : "cc");
#endif
		t = now() - t;
		best = t < best ? t : best;
	}
	*(int *)a = 1 / best;
	return 0;
}
static void *delay(void *a)
{
	uint32_t p = 0;
	long n = 0;
	double t0, t1;

	pin(5);
	t0 = now();
	do {
		for (int i = 0; i < 20000; i++)
			p = chain[p * 16UL];
		n += 20000;
		t1 = now();
	} while (t1 - t0 < 0.15);
	__asm__ volatile("" : : "r"(p));
	*(double *)a = (t1 - t0) / n * 1e9;
	return 0;
}

/************************ GPU ************************/
enum { FILL = 3, CHECK, PROGS };
static uint32_t gbits;
static int loops[3];
static unsigned int seen_clock;
#ifndef NOGPU
static const char *body[PROGS] = {
	"uvec4 v=a[i]^a[i+1u]^a[i+2u]^a[i+3u]; if(v==uvec4(k)) c[0]=1u;",
	"uvec4 v=uvec4(i,k,i,k); b[i]=v; b[i+1u]=v; b[i+2u]=v; b[i+3u]=v;",
	"b[i]=a[i]; b[i+1u]=a[i+1u]; b[i+2u]=a[i+2u]; b[i+3u]=a[i+3u];",
	"for(uint n=i;n<i+4u;n++) b[n]=f(n);",
	("for(uint n=i;n<i+4u;n++){ uvec4 x=a[n]^f(n);"
		"if(x!=uvec4(0)){ atomicAdd(c[1],1u); atomicOr(c[2],x.x|x.y|x.z|x.w); } }"),
};
static GLuint prog[PROGS], uk[PROGS], gsrc, gdst, cnt;

static int fail(const char *what, int code)
{
	printf("  GPU: %s (%x)\n", what, code);
	return -1;
}
static int gl_start(void)
{
	static const EGLint ca[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, 0x40, EGL_NONE };
	static const EGLint pa[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
	static const EGLint xa[] = { 0x3098, 3, 0x30FB, 1, EGL_NONE };
	static const char *head =
		"#version 310 es\nprecision highp float; precision highp int;\n"
		"layout(local_size_x=128) in; uniform uint k;\n"
		"layout(std430,binding=0) readonly buffer A{uvec4 a[];};\n"
		"layout(std430,binding=1) writeonly buffer B{uvec4 b[];};\n"
		"layout(std430,binding=2) buffer C{uint c[];};\n"
		/* k makes every round's data different */
		"uvec4 f(uint n){ uvec4 x=uvec4(n+k)*uvec4(0x9e3779b1u,0x85ebca77u,0xc2b2ae3du,0x27d4eb2fu); return x^(x>>15); }\n"
		"void main(){ uint i=gl_GlobalInvocationID.x*4u; %s }\n";
	EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	EGLConfig c;
	EGLContext x;
	EGLSurface s;
	EGLint n = 0;
	GLuint *bufs[] = { &gsrc, &gdst, &cnt };
	char text[2400], log[200];

	if (d == EGL_NO_DISPLAY || !eglInitialize(d, 0, 0))
		return fail("no display", eglGetError());
	eglBindAPI(EGL_OPENGL_ES_API);
	if (!eglChooseConfig(d, ca, &c, 1, &n) || n < 1)
		return fail("no configuration", eglGetError());
	s = eglCreatePbufferSurface(d, c, pa);
	x = eglCreateContext(d, c, EGL_NO_CONTEXT, xa);
	if (x == EGL_NO_CONTEXT || !eglMakeCurrent(d, s, s, x))
		return fail("no OpenGL ES 3.1", eglGetError());
	for (int i = 0; i < PROGS; i++) {
		GLuint sh = glCreateShader(GL_COMPUTE_SHADER);
		const char *t = text;
		GLint ok;

		snprintf(text, sizeof(text), head, body[i]);
		glShaderSource(sh, 1, &t, 0);
		glCompileShader(sh);
		prog[i] = glCreateProgram();
		glAttachShader(prog[i], sh);
		glLinkProgram(prog[i]);
		glGetProgramiv(prog[i], GL_LINK_STATUS, &ok);
		if (!ok) {
			glGetShaderInfoLog(sh, sizeof(log), 0, log);
			return printf("  %s\n", log), fail("program", i);
		}
		uk[i] = glGetUniformLocation(prog[i], "k");
	}
	for (int i = 0; i < 3; i++) {
		glGenBuffers(1, bufs[i]);
		glBindBuffer(GL_SHADER_STORAGE_BUFFER, *bufs[i]);
		glBufferData(GL_SHADER_STORAGE_BUFFER, i < 2 ? BUF : 16, 0, GL_DYNAMIC_COPY);
	}
	n = glGetError();
	return n ? fail("no memory", n) : 0;
}
/* runs one program over the whole buffer n times, returns seconds, < 0: hung */
static double work(int k, int n, GLuint a, GLuint b, unsigned int seed)
{
	GLsync f;
	GLenum r = GL_TIMEOUT_EXPIRED;
	double t0;
	int c;

	glFinish();
	glUseProgram(prog[k]);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, a);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, b);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, cnt);
	glUniform1ui(uk[k], seed);
	t0 = now();
	for (int i = 0; i < n; i++) {
		glDispatchCompute(ITEMS / 128, 1, 1);
		glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
	}
	f = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
	glFlush();
	c = n > 4 ? number(KG "gpu_clock") : 0;
	seen_clock = c ? c : seen_clock;		/* 0: it was asleep */
	for (int i = 0; i < 100 && r == GL_TIMEOUT_EXPIRED; i++)
		r = glClientWaitSync(f, GL_SYNC_FLUSH_COMMANDS_BIT, 100000000);
	glDeleteSync(f);
	if (r != GL_ALREADY_SIGNALED && r != GL_CONDITION_SATISFIED)
		return -1;
	return now() - t0;
}
static double gpu_speed(int k)
{
	double t = work(k, loops[k], gsrc, gdst, 12345);

	/* like the CPU's: a copy counts once */
	return t <= 0 ? -1 : (double)BUF * loops[k] / t / 1e9;
}
/* as many runs as fit in a fifth of a second */
static int gpu_loops(void)
{
	for (int k = 0; k < 3; k++) {
		double t;

		work(k, 2, gsrc, gdst, 1);
		t = work(k, 4, gsrc, gdst, 1);
		if (t <= 0)
			return fail("no answer", k);
		loops[k] = t < 0.004 ? 200 : SEC / (t / 4) + 1;
	}
	return 0;
}
/* number of wrong 16 byte pieces, -1: hung */
static long wrong(GLuint what, unsigned int seed)
{
	static const uint32_t zero[4];
	uint32_t *p, r;

	glBindBuffer(GL_SHADER_STORAGE_BUFFER, cnt);
	glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, 16, zero);
	if (work(CHECK, 1, what, gdst == what ? gsrc : gdst, seed) < 0)
		return -1;
	glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, cnt);
	p = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 16, GL_MAP_READ_BIT);
	if (!p)
		return -1;
	r = p[1];
	gbits |= p[2];
	glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
	return r;
}
/* writes, copies and checks both buffers once */
static long gpu_check(unsigned int seed)
{
	long a, b;

	if (work(FILL, 1, gdst, gsrc, seed) < 0 || work(GCOPY - GREAD, 1, gsrc, gdst, seed) < 0)
		return -1;
	a = wrong(gsrc, seed);
	b = wrong(gdst, seed);
	return a < 0 || b < 0 ? -1 : a + b;
}
#else	/* only to try the program in an emulator */
static int fail(const char *what, int code) { return printf("  GPU: %s (%x)\n", what, code), -1; }
static int gl_start(void) { return 0; }
static int gpu_loops(void) { return 0; }
static double gpu_speed(int k) { usleep(SEC * 1e6); return 1 + k; }
static long gpu_check(unsigned int seed) { usleep(20000); return 0; }
#endif

/************************ data check ************************/
static uint64_t bad, moved;
static pthread_mutex_t plock = PTHREAD_MUTEX_INITIALIZER;
static int printed;

static uint64_t compare(const uint64_t *b, uint64_t p, long id, const char *what)
{
	uint64_t n = 0, v, w, j, q;

	for (uint64_t i = 0; (i = data_wrong(b, i, CHK / 8, p, &v, &w)) < CHK / 8; i++) {
		n++;
		pthread_mutex_lock(&plock);
		if (printed++ < 12) {
			printf("  core %ld, %s, word %llu of pass %llu: %016llx, not %016llx, read again: %s", id, what,
			       (unsigned long long)i, (unsigned long long)p, (unsigned long long)v, (unsigned long long)w,
			       *(const volatile uint64_t *)&b[i] == w ? "right" : "wrong");
			if (data_whose(v, CHK / 8, &j, &q))
				printf(", belongs to word %llu of pass %llu", (unsigned long long)j, (unsigned long long)q);
			puts("");
		}
		pthread_mutex_unlock(&plock);
	}
	return n;
}
static void *checker(void *a)
{
	long id = (long)a;
	uint64_t *s = (uint64_t *)src[id], *d = (uint64_t *)dst[id], n = 0, m = 0;

	pin(id);
	for (uint64_t p = id * 7; !stop; p++) {
		while (rest && !stop)
			usleep(20000);
		data_fill(s, CHK / 8, p);
		data_copy(d, s, CHK / 8);
		/* far more than the caches hold, so both come from the RAM */
		n += compare(s, p, id, "original");
		n += compare(d, p, id, "copy");
		m += 5 * CHK;
		if (n)			/* Android uses the same RAM: no longer than needed */
			stop = 1;
	}
	__atomic_fetch_add(&bad, n, __ATOMIC_RELAXED);
	__atomic_fetch_add(&moved, m, __ATOMIC_RELAXED);
	return 0;
}
/* the RAM goes to 1014 MHz and back a few hundred times a second, as it does when Android is in charge */
static int flip, flips, looks, seen_low, seen_top;
static void *flipper(void *a)
{
	char b[400];
	int khz;

	while (!stop) {
		for (int top = 0; top < 2; top++) {
			hold(RAM, top ? RAM_KHZ : -1);
			hold(RAM_MAX, top ? -1 : RAM_LOW);
			usleep(1500);
			if (flips++ % 50 < 2 && get(CTL, b, sizeof(b)) > 0 && strstr(b, "now ram ")) {
				khz = atoi(strstr(b, "now ram ") + 8);
				looks++;
				seen_low += khz == RAM_LOW;
				seen_top += khz >= RAM_KHZ;
			}
		}
	}
	return 0;
}
static int hottest, breaks;
/* CPU and GPU at once, returns wrong pieces or -1. The time for cooling down doesn't count. */
static long both(double sec, uint64_t *bytes)
{
	pthread_t th[NT], f;
	unsigned int seed = 1;
	double busy = 0;
	long g = 0, w;

	bad = moved = 0;
	stop = rest = 0;
	for (long i = 0; i < NT; i++)
		pthread_create(&th[i], 0, checker, (void *)i);
	if (flip)
		pthread_create(&f, 0, flipper, 0);
	do {
		double t0 = now();
		int c;

		w = gpu_check(seed += 77777);
		g += w > 0 ? w : 0;
		*bytes += 5 * BUF;
		busy += now() - t0;
		c = temp();
		hottest = c > hottest ? c : hottest;
		if (c >= HOT && busy < sec) {
			rest = 1;
			breaks++;
			cpu(0);
			for (int i = 0; i < 60 && temp() > COOL + 10; i++)
				usleep(500000);
			cpu(1);
			rest = 0;
		}
	} while (!w && !stop && busy < sec);
	stop = 1;
	for (int i = 0; i < NT; i++)
		pthread_join(th[i], 0);
	if (flip)
		pthread_join(f, 0);
	*bytes += moved;
	return w < 0 ? -1 : g + (long)bad;
}

static int cmp(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return x < y ? -1 : x > y;
}
static double median(const double *v, int n)
{
	double s[MAXR];
	memcpy(s, v, n * sizeof(*s));
	qsort(s, n, sizeof(*s), cmp);
	return (s[(n - 1) / 2] + s[n / 2]) / 2;
}
static int prepare(void)
{
	uint32_t n = CHN / 64, *perm = malloc(n * 4UL);

	for (int i = 0; i < NT; i++) {
		src[i] = mmap(0, CHK, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		dst[i] = mmap(0, CHK, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (src[i] == MAP_FAILED || dst[i] == MAP_FAILED)
			return -1;
		memset(src[i], 1, CHK);
		memset(dst[i], 1, CHK);
	}
	chain = mmap(0, CHN, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (chain == MAP_FAILED || !perm)
		return -1;
	for (uint32_t i = 0; i < n; i++)
		perm[i] = i;
	srand(1);
	for (uint32_t i = n - 1; i > 0; i--) {
		uint32_t j = (((uint32_t)rand() << 8) ^ rand()) % i, t = perm[i];
		perm[i] = perm[j];
		perm[j] = t;
	}
	for (uint32_t i = 0; i < n; i++)
		chain[perm[i] * 16UL] = perm[(i + 1) % n];
	free(perm);
	return 0;
}

/************************ watchdog ************************/
static volatile int over;
static void end(int sig) { over = 1; }
static int watchdog(void)
{
	struct watchdog_info w;
	char b[32];
	int fd = -1, sec = 20;

	for (int i = 0; i < 4 && fd < 0; i++) {
		snprintf(b, sizeof(b), "/dev/watchdog%d", i);
		fd = open(path(b), O_WRONLY | O_CLOEXEC);
		if (fd < 0) {
			if (errno == EBUSY)
				return puts("watchdog: Android's own one is running"), 0;
			continue;
		}
		memset(&w, 0, sizeof(w));
		if (ioctl(fd, WDIOC_GETSUPPORT, &w) || strncmp((char *)w.identity, "S3C2410", 7)) {
			if (write(fd, "V", 1) != 1)	/* not the hardware one: off again */
				printf("watchdog: can't stop %s\n", b);
			close(fd);
			fd = -1;
		}
	}
	if (fd < 0)
		return puts("watchdog: none found, a frozen phone needs Volume Down + Power"), 1;
	signal(SIGTERM, end);
	signal(SIGINT, end);
	signal(SIGHUP, SIG_IGN);
	if (ioctl(fd, WDIOC_SETTIMEOUT, &sec))
		puts("watchdog: keeps its own time");
	printf("watchdog: on, a frozen phone restarts after %d s\n", sec);
	while (!over) {
		ioctl(fd, WDIOC_KEEPALIVE, 0);
		sleep(4);
	}
	if (write(fd, "V", 1) != 1)
		puts("watchdog: can't be stopped");
	close(fd);
	return 0;
}

static void cool(void)
{
	for (int i = 0; i < 60 && temp() > COOL; i++) {
		if (!i)
			cpu(0);
		usleep(500000);
	}
	cpu(1);
}

int main(int argc, char **argv)
{
	static double v[MAXS][TESTS][MAXR];
	static char seen[MAXS][400];
	static long wr_data[MAXS];
	static int low[MAXS], off[MAXS], mhz[MAXS];
	struct stat st;
	int stress = argc >= 3 && argc <= 4 && (!strcmp(argv[1], "stress") || !strcmp(argv[1], "flip"));
	int only_big = argc > 3 && !strcmp(argv[1], "big");
	int rails = argc == 2 && !strcmp(argv[1], "rails");
	int rounds = argc > 2 ? atoi(argv[2]) : 0, ns = argc - 3;
	uint64_t bytes = 0;

	setvbuf(stdout, 0, _IOLBF, 0);
	if (argc == 2 && !strcmp(argv[1], "watchdog"))
		return watchdog();
	if (!rails && !stress && (argc < 4 || (!only_big && strcmp(argv[1], "compare")) || ns > MAXS || rounds < 1 || rounds > MAXR))
		return puts("n9bw compare|big <rounds> \"<setting>\" ... | stress|flip <seconds> [\"<setting>\"] | rails | watchdog"), 1;

	for (int i = 0; i < HOLDS; i++) {
		qos[i] = open(path(dev[i]), O_RDWR);
		if (qos[i] < 0 && i != INT_MAX_)
			return printf("Can't open %s, this needs root.\n", dev[i]), 1;
	}
	if (get(KG "gpu_max_clock", gpu_max, sizeof(gpu_max)) <= 0)
		return puts("No GPU clock control"), 1;
	find(rail[0], sizeof(rail[0]), "/sys/class/regulator/regulator.", "name", "vdd_mif", "microvolts");
	find(rail[1], sizeof(rail[1]), "/sys/class/regulator/regulator.", "name", "vdd_int", "microvolts");
	find(zone[0], sizeof(zone[0]), "/sys/class/thermal/thermal_zone", "type", "BIG", "temp");
	find(zone[1], sizeof(zone[1]), "/sys/class/thermal/thermal_zone", "type", "G3D", "temp");
	if (!*rail[0] || !*rail[1] || !temp())
		return puts("Can't read the supplies or the temperature"), 1;
	if (get(BIG_FREQ "scaling_min_freq", big_min, sizeof(big_min)) > 0 && !stat(path(BIG_FREQ "scaling_min_freq"), &st))
		big_mode = st.st_mode & 0777;
	else
		*big_min = 0;
	signal(SIGINT, quit);
	signal(SIGTERM, quit);
	signal(SIGHUP, quit);
	signal(SIGPIPE, quit);

	if (rails) {
		set(0);
		usleep(200000);
		printf("%d %d\n", number(rail[0]), number(rail[1]));
		finish();
		return 0;
	}
	if (prepare())
		return puts("Not enough free memory"), 1;
	if (gl_start())
		return 1;

	if (stress) {
		long w;

		if (set(argc > 3 ? argv[3] : 0))
			return finish(), printf("  The module refused it: %s\n", strerror(errno)), 1;
		if (state(seen[0], sizeof(seen[0]))) {
			finish();
			return printf("  %s\n  The supply or the clock isn't what the setting asked for.\n", seen[0]), 3;
		}
		printf("  %s\n", seen[0]);
		flip = !strcmp(argv[1], "flip");
		w = both(rounds, &bytes);
		finish();
		if (w < 0)
			return puts("  the GPU hung"), 2;
		printf("  %.0f GB checked with plain registers, %ld wrong, hottest %d C", bytes / 1e9, w, hottest);
		if (breaks)
			printf(", %d breaks to cool down", breaks);
		if (gbits)
			printf(", GPU bits %08x", gbits);
		if (flip)
			printf(", %d RAM switches, looked %d times: %d at 1014 MHz, %d at the top", flips, looks, seen_low, seen_top);
		puts("");
		return w ? 2 : flip && (seen_low < 2 || seen_top < 2) ? 3 : 0;
	}

	strcpy(before, "stock");
	if (set(argv[3]) || gpu_loops())
		return finish(), 1;
	for (int r = 0; r < rounds; r++)
		for (int j = 0; j < ns; j++) {
			int s = (r + j) % ns;		/* takes turns at going first */
			long w;

			cool();
			if (set(argv[3 + s]))
				return finish(), printf("  The module refused '%s'.\n", argv[3 + s]), 1;
			for (int t = 0; t < TESTS; t++) {
				pthread_t th;

				if (only_big && (tests[t].first != 4 || tests[t].op == ALL))
					continue;
				if (tests[t].op == DELAY) {
					pthread_create(&th, 0, delay, &v[s][t][r]);
					pthread_join(th, 0);
				} else if (tests[t].op >= GREAD && tests[t].op <= GCOPY) {
					v[s][t][r] = gpu_speed(tests[t].op - GREAD);
				} else {
					v[s][t][r] = bandwidth(t, tests[t].op == ALL);
				}
				if (t == (only_big ? 3 : 0)) {
					low[s] |= state(seen[s], sizeof(seen[s]));
					off[s] += abs(number(BIG_FREQ "scaling_cur_freq") - big) > 1000;
					pthread_create(&th, 0, counted, &mhz[s]);
					pthread_join(th, 0);
				}
				if (v[s][t][r] < 0)
					return finish(), fail("no answer", t), 2;
			}
			w = both(0, &bytes);
			if (w < 0)
				return finish(), fail("no answer", CHECK), 2;
			wr_data[s] += w;
		}
	finish();

	for (int s = 0; s < ns; s++)
		printf("[%d] %s, wrong data: %ld%s%s\n    %s (counted %d)\n", s + 1, argv[3 + s], wr_data[s],
		       low[s] ? ", SUPPLY OR CLOCK NOT AS ASKED" : "", off[s] ? ", THE BIG CORES RAN AT ANOTHER CLOCK" : "",
		       seen[s], mhz[s]);
	printf("GPU %u, CPU %d MHz, hottest %d C\n%-20s", seen_clock, CPU_KHZ / 1000, hottest, "GB/s");
	for (int s = 0; s < ns; s++)
		printf(s ? "             [%d]" : "      [%d]", s + 1);
	puts("");
	for (int t = 0; t < TESTS; t++) {
		if (only_big && (tests[t].first != 4 || tests[t].op == ALL))
			continue;
		printf("%-20s", tests[t].name);
		for (int s = 0; s < ns; s++) {
			double d[MAXR];

			for (int r = 0; r < rounds; r++)
				d[r] = (v[s][t][r] / v[0][t][r] - 1) * 100;
			printf("%9.2f", median(v[s][t], rounds));
			if (s)
				printf(" %+5.1f%%", median(d, rounds));
		}
		puts("");
	}
	for (int s = 0; s < ns; s++)
		if (wr_data[s])
			return 2;
	return 0;
}
