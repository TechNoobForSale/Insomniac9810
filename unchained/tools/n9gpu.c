// Unchained 9810: what does the GPU of the Galaxy Note 9 really get done?
//   n9gpu speed <rounds> <MHz> ...	calculation, textures, pixels, triangles, cache and RAM at each of these GPU steps.
//					The steps take turns, so heat and other apps hit each of them the same way.
//   n9gpu count [seconds]		the GPU's own event counters once a second while a game or 3DMark runs. Ends by itself
//					after the load, with a summary
// Both need root and lab kernel 4 (the GPU steps). Nothing stays changed, the GPU gets its old limits back.
// Exit code: 0 fine, 1 can't run, 2 the GPU hangs.
#define _GNU_SOURCE
#include <EGL/egl.h>
#include <GLES3/gl31.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "kbase/mali_kbase_ioctl.h"
#include "kbase/mali_kbase_hwcnt_reader.h"

#define MB (1024UL * 1024)
#define KG "/sys/kernel/gpu/"
#define MALI "/sys/devices/platform/17500000.mali/"
#define CTL "/proc/insomniac_n9step"
#define CORES 18
#define LANES 12			/* multiply-adds per core and clock */
#define SEC 0.2
#define COOL 60				/* C, before each measurement */
#define MAXS 8
#define MAXR 9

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
	return r;
}
static int number(const char *p)
{
	char b[64];
	return *p && get(p, b, sizeof(b)) > 0 ? atoi(b) : 0;
}
static char zone[96], zone_big[96];
static void find_zone(char *out, const char *name)
{
	char p[96], b[64];

	for (int i = 0; i < 40; i++) {
		snprintf(p, sizeof(p), "/sys/class/thermal/thermal_zone%d/type", i);
		if (get(p, b, sizeof(b)) > 0 && !strncmp(b, name, strlen(name)) && b[strlen(name)] <= ' ') {
			snprintf(out, 96, "/sys/class/thermal/thermal_zone%d/temp", i);
			return;
		}
	}
}
static int temp(void) { return number(zone) / 1000; }

/* real speed of RAM and crossbar in MHz, without the lab module what the kernel says */
static void ram(int *mhz, int *road)
{
	char b[1024], *p;
	int a = 0, c = 0;

	*road = 0;
	if (get(CTL, b, sizeof(b)) > 0 && (p = strstr(b, "now ram ")) && sscanf(p, "now ram %d road %d", &a, &c) == 2) {
		*mhz = a / 1000;
		*road = c / 1000;
		return;
	}
	*mhz = number("/sys/class/devfreq/17000010.devfreq_mif/cur_freq") / 1000;
}

/************************ limits ************************/
static char old_max[32], old_min[32];
static int qos[2] = { -1, -1 };

static void finish(void)
{
	if (!*old_max)
		return;
	put(KG "gpu_min_clock", "0");
	put(KG "gpu_max_clock", old_max);
	put(KG "gpu_min_clock", old_min);
	*old_max = 0;
}
static void quit(int sig)
{
	finish();
	_exit(128 + sig);
}
/* only this step */
static int step(int khz)
{
	char b[16];

	snprintf(b, sizeof(b), "%d", khz);
	/* the minimum first goes, so that the maximum can't end up below it */
	return put(KG "gpu_min_clock", "0") || put(KG "gpu_max_clock", b) || put(KG "gpu_min_clock", b);
}
/* the step's kHz, 0: there is none */
static int khz_of(int mhz)
{
	char b[1024], *p = b;
	int khz, n;

	get(MALI "volt_table", b, sizeof(b));
	while (sscanf(p, "%d %*d%n", &khz, &n) == 1) {
		if (khz / 1000 == mhz)
			return khz;
		p += n;
	}
	return 0;
}

/************************ speed ************************/
enum { CALC, TEX, PIX, TRI, CACHE, READ, WRITE, COPY, TESTS };
static const struct { const char *name; double unit; } tests[TESTS] = {
	{ "calculation, billion/s", 1e9 },
	{ "textures, billion/s", 1e9 },
	{ "pixels, billion/s", 1e9 },
	{ "triangles, million/s", 1e6 },
	{ "GPU cache read, GB/s", 1e9 },
	{ "RAM read, GB/s", 1e9 },
	{ "RAM write, GB/s", 1e9 },
	{ "RAM copy, GB/s", 1e9 },
};
#define BUF (48 * MB)
#define LAYERS 100
#define SIDE 1024			/* pixels */
#define GRID 256			/* corners */
#define DRAWS 40
/* one run does this much */
static const double amount[TESTS] = {
	4096.0 * 128 * 16 * 32 * 4, 1024.0 * 128 * 16 * 16, (double)SIDE * SIDE * LAYERS,
	(GRID - 1.0) * (GRID - 1) * 2 * DRAWS, 4096.0 * 128 * 16 * 64, BUF, BUF, BUF,
};
static GLuint prog[TESTS], uk[TESTS], buf[3], tex, fbo[2], vbo, ibo;
static int runs[TESTS];

static int fail(const char *what, int code)
{
	printf("  GPU: %s (%x)\n", what, code);
	return -1;
}
static GLuint shader(GLenum type, const char *text)
{
	GLuint s = glCreateShader(type);
	char log[300] = "";
	GLint ok;

	glShaderSource(s, 1, &text, 0);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		glGetShaderInfoLog(s, sizeof(log), 0, log);
		printf("  %s\n", log);
	}
	return s;
}
static int link2(int t, GLuint a, GLuint b)
{
	GLint ok;

	prog[t] = glCreateProgram();
	glAttachShader(prog[t], a);
	if (b)
		glAttachShader(prog[t], b);
	glLinkProgram(prog[t]);
	glGetProgramiv(prog[t], GL_LINK_STATUS, &ok);
	uk[t] = glGetUniformLocation(prog[t], "k");
	return ok ? 0 : fail("program", t);
}
#define M4 "a=a*k+b; b=b*k+a; a=a*k+b; b=b*k+a;"
#define M16 M4 M4 M4 M4
#define T4 "x+=textureLod(s,p,0.0); x+=textureLod(s,p+k.xy,0.0); x+=textureLod(s,p+k.zw,0.0); x+=textureLod(s,p-k.xy,0.0); p+=k.yx;"
static int gl_start(void)
{
	static const EGLint ca[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, 0x40, EGL_NONE };
	static const EGLint pa[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
	static const EGLint xa[] = { 0x3098, 3, 0x30FB, 1, EGL_NONE };
	static const char *head =
		"#version 310 es\nprecision highp float; precision highp int;\n"
		"layout(local_size_x=128) in; uniform vec4 k;\n"
		"layout(std430,binding=0) readonly buffer A{uvec4 v[];};\n"
		"layout(std430,binding=1) writeonly buffer B{uvec4 w[];};\n"
		"layout(std430,binding=2) buffer C{vec4 c[];};\n"
		"layout(binding=0) uniform sampler2D s;\n"
		"void main(){ uint i=gl_GlobalInvocationID.x*4u; %s }\n";
	static const char *body[TESTS] = {
		/* each step waits for the one before, so the compiler can't leave anything out */
		[CALC] = "vec4 a=k+float(gl_LocalInvocationID.x)*0.001, b=a.yzwx;"
			"for(int n=0;n<16;n++){ " M16 M16 " } if(a.x+b.y==7.0) c[0]=a+b;",
		[TEX] = "vec2 p=vec2(float(gl_LocalInvocationID.x)*0.0078,float(gl_WorkGroupID.x&127u)*0.0078); vec4 x=vec4(0);"
			"for(int n=0;n<16;n++){ " T4 T4 T4 T4 " } if(x.x==7.5) c[0]=x;",
		/* 256 KB, too much for a core's own cache */
		[CACHE] = "uvec4 x=uvec4(0); for(uint n=0u;n<16u;n++){ uint j=(i+n*1028u)&0x3ffcu; x^=v[j]^v[j+1u]^v[j+2u]^v[j+3u]; }"
			"if(x==uvec4(12345)) c[0]=vec4(1);",
		[READ] = "uvec4 x=v[i]^v[i+1u]^v[i+2u]^v[i+3u]; if(x==uvec4(12345)) c[0]=vec4(1);",
		[WRITE] = "uvec4 x=uvec4(i,7,i,9); w[i]=x; w[i+1u]=x; w[i+2u]=x; w[i+3u]=x;",
		[COPY] = "w[i]=v[i]; w[i+1u]=v[i+1u]; w[i+2u]=v[i+2u]; w[i+3u]=v[i+3u];",
	};
	EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	EGLConfig c;
	EGLContext x;
	EGLSurface s;
	EGLint n = 0;
	static float pos[GRID * GRID][2];
	static uint16_t idx[(GRID - 1) * (GRID - 1) * 6];
	uint32_t *pic;
	GLuint target[2], *q;
	char text[3000];

	if (d == EGL_NO_DISPLAY || !eglInitialize(d, 0, 0))
		return fail("no display", eglGetError());
	eglBindAPI(EGL_OPENGL_ES_API);
	if (!eglChooseConfig(d, ca, &c, 1, &n) || n < 1)
		return fail("no configuration", eglGetError());
	s = eglCreatePbufferSurface(d, c, pa);
	x = eglCreateContext(d, c, EGL_NO_CONTEXT, xa);
	if (x == EGL_NO_CONTEXT || !eglMakeCurrent(d, s, s, x))
		return fail("no OpenGL ES 3.1", eglGetError());
	for (int i = 0; i < TESTS; i++) {
		if (!body[i])
			continue;
		snprintf(text, sizeof(text), head, body[i]);
		if (link2(i, shader(GL_COMPUTE_SHADER, text), 0))
			return -1;
	}
	if (link2(PIX, shader(GL_VERTEX_SHADER, "#version 310 es\nvoid main(){ int i=gl_VertexID%3;"
				"gl_Position=vec4(i==1?3.0:-1.0,i==2?3.0:-1.0,0,1); }"),
			shader(GL_FRAGMENT_SHADER, "#version 310 es\nprecision mediump float; uniform vec4 k; out vec4 o; void main(){ o=k; }")) ||
	    link2(TRI, shader(GL_VERTEX_SHADER, "#version 310 es\nlayout(location=0) in highp vec2 p; void main(){ gl_Position=vec4(p,0,1); }"),
			shader(GL_FRAGMENT_SHADER, "#version 310 es\nprecision mediump float; uniform vec4 k; out vec4 o; void main(){ o=k; }")))
		return -1;
	for (int i = 0; i < 3; i++) {
		glGenBuffers(1, &buf[i]);
		glBindBuffer(GL_SHADER_STORAGE_BUFFER, buf[i]);
		glBufferData(GL_SHADER_STORAGE_BUFFER, i < 2 ? BUF : 16, 0, GL_DYNAMIC_COPY);
	}
	pic = malloc(128 * 128 * 4);
	for (int i = 0; i < 128 * 128; i++)
		pic[i] = i * 2654435761u;
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 128, 128);
	glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 128, 128, GL_RGBA, GL_UNSIGNED_BYTE, pic);
	free(pic);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glGenFramebuffers(2, fbo);
	glGenRenderbuffers(2, target);
	for (int i = 0; i < 2; i++) {
		glBindRenderbuffer(GL_RENDERBUFFER, target[i]);
		glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, SIDE, SIDE);
		glBindFramebuffer(GL_FRAMEBUFFER, fbo[i]);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, target[i]);
		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
			return fail("no picture", i);
	}
	for (int i = 0; i < GRID * GRID; i++) {
		pos[i][0] = (i % GRID) * 2.0f / (GRID - 1) - 1;
		pos[i][1] = (i / GRID) * 2.0f / (GRID - 1) - 1;
	}
	n = 0;
	for (int j = 0; j < GRID - 1; j++)
		for (int i = 0; i < GRID - 1; i++) {
			int a = j * GRID + i, e = a + GRID;
			uint16_t six[] = { a, a + 1, e, e, a + 1, e + 1 };
			memcpy(&idx[n], six, sizeof(six));
			n += 6;
		}
	q = &vbo;
	glGenBuffers(1, q);
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(pos), pos, GL_STATIC_DRAW);
	glGenBuffers(1, &ibo);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
	glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(idx), idx, GL_STATIC_DRAW);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
	glEnableVertexAttribArray(0);
	glViewport(0, 0, SIDE, SIDE);
	n = glGetError();
	return n ? fail("no memory", n) : 0;
}
static void submit(int t, int n)
{
	static const int groups[TESTS] = { [CALC] = 4096, [TEX] = 1024, [CACHE] = 4096,
		[READ] = BUF / 64 / 128, [WRITE] = BUF / 64 / 128, [COPY] = BUF / 64 / 128 };

	glUseProgram(prog[t]);
	glUniform4f(uk[t], t == PIX ? 0.01f : -0.43f, t == PIX ? 0.01f : 0.31f, t == PIX ? 0.01f : 0.27f, t == PIX ? 0.01f : -0.19f);
	if (t != PIX && t != TRI) {
		for (int i = 0; i < 3; i++)
			glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, buf[i]);
		glBindTexture(GL_TEXTURE_2D, tex);
		for (int i = 0; i < n; i++) {
			glDispatchCompute(groups[t], 1, 1);
			glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
		}
		return;
	}
	for (int i = 0; i < n; i++) {
		glBindFramebuffer(GL_FRAMEBUFFER, fbo[i & 1]);
		glClear(GL_COLOR_BUFFER_BIT);
		if (t == PIX) {		/* blending, so no layer hides the one below */
			glEnable(GL_BLEND);
			glBlendFunc(GL_ONE, GL_ONE);
			glDrawArrays(GL_TRIANGLES, 0, 3 * LAYERS);
			glDisable(GL_BLEND);
		} else {		/* thrown away after the corners are known */
			glEnable(GL_CULL_FACE);
			glCullFace(GL_FRONT_AND_BACK);
			for (int k = 0; k < DRAWS; k++)
				glDrawElements(GL_TRIANGLES, (GRID - 1) * (GRID - 1) * 6, GL_UNSIGNED_SHORT, 0);
			glDisable(GL_CULL_FACE);
		}
	}
}
static int seen[3];			/* asked, PLL, counted, in MHz, under load */
/* seconds, < 0: hung */
static double work(int t, int n, int look)
{
	GLsync f;
	GLenum r = GL_TIMEOUT_EXPIRED;
	double t0;
	char b[64];

	glFinish();
	t0 = now();
	submit(t, n);
	f = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
	glFlush();
	if (look && get(KG "gpu_real_clock", b, sizeof(b)) > 0)
		sscanf(b, "%d %d %d", &seen[0], &seen[1], &seen[2]);
	for (int i = 0; i < 100 && r == GL_TIMEOUT_EXPIRED; i++)
		r = glClientWaitSync(f, GL_SYNC_FLUSH_COMMANDS_BIT, 100000000);
	glDeleteSync(f);
	if (r != GL_ALREADY_SIGNALED && r != GL_CONDITION_SATISFIED)
		return -1;
	return now() - t0;
}
static int cmp(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return x < y ? -1 : x > y;
}
static double median(const double *v, int n)
{
	double s[MAXR];

	memcpy(s, v, n * sizeof(*v));
	qsort(s, n, sizeof(*s), cmp);
	return n & 1 ? s[n / 2] : (s[n / 2 - 1] + s[n / 2]) / 2;
}
static int speed(int rounds, int ns, char **list)
{
	static double v[MAXS][TESTS][MAXR];
	int khz[MAXS], clock[MAXS][3] = {{ 0 }}, volt[MAXS] = { 0 }, heat[MAXS] = { 0 }, hz, road;
	const int want[2] = { 1794000, 534000 };

	for (int s = 0; s < ns; s++) {
		khz[s] = khz_of(atoi(list[s]));
		if (!khz[s])
			return printf("There is no step with %s MHz.\n", list[s]), 1;
	}
	if (get(KG "gpu_max_clock", old_max, sizeof(old_max)) <= 0 || get(KG "gpu_min_clock", old_min, sizeof(old_min)) <= 0)
		return puts("This kernel has no GPU steps, it needs lab kernel 4."), *old_max = 0, 1;
	if (gl_start())
		return *old_max = 0, 1;
	signal(SIGINT, quit);
	signal(SIGTERM, quit);
	signal(SIGHUP, quit);
	signal(SIGPIPE, quit);
	/* RAM and crossbar stay at their top step, only the GPU changes */
	qos[0] = open(path("/dev/bus_throughput"), O_RDWR);
	qos[1] = open(path("/dev/device_throughput"), O_RDWR);
	for (int i = 0; i < 2; i++)
		if (qos[i] < 0 || write(qos[i], &want[i], 4) != 4)
			printf("  can't hold the %s\n", i ? "INT clock" : "RAM");

	for (int t = 0; t < TESTS; t++) {	/* as many runs as fit in a fifth of a second */
		double a;

		work(t, 1, 0);
		a = work(t, 3, 0);
		if (a <= 0)
			return finish(), fail("no answer", t), 2;
		runs[t] = a < 0.003 ? 200 : SEC / (a / 3) + 1;
	}
	for (int r = 0; r < rounds; r++)
		for (int j = 0; j < ns; j++) {
			int s = (r + j) % ns;	/* takes turns at going first */

			for (int i = 0; i < 60 && temp() > COOL; i++)
				usleep(500000);
			if (step(khz[s]))
				return finish(), printf("The kernel refused %d MHz.\n", khz[s] / 1000), 1;
			work(CALC, 2, 0);	/* until the speed is there */
			for (int t = 0; t < TESTS; t++) {
				double a = work(t, runs[t], t == CALC);

				if (a <= 0)
					return finish(), fail("no answer", t), 2;
				v[s][t][r] = amount[t] * runs[t] / a;
				if (t == CALC) {
					memcpy(clock[s], seen, sizeof(seen));
					volt[s] = number(KG "gpu_volt") / 1000;
				}
			}
			heat[s] = temp() > heat[s] ? temp() : heat[s];
			fprintf(stderr, ".");
		}
	ram(&hz, &road);
	finish();
	fprintf(stderr, "\n");

	printf("RAM %d MHz", hz);
	if (road)
		printf(", crossbar %d MHz", road);
	printf(" the whole time\n%-26s", "GPU step");
	for (int s = 0; s < ns; s++)
		printf(s ? "%15d" : "%8d", khz[s] / 1000);
	printf("\n%-26s", "counted under load");
	for (int s = 0; s < ns; s++)
		printf(s ? "%15d" : "%8d", clock[s][2] / 1000);
	printf("\n%-26s", "voltage, hottest");
	for (int s = 0; s < ns; s++) {
		char b[32];
		snprintf(b, sizeof(b), "%d/%d C", volt[s], heat[s]);
		printf(s ? "%15s" : "%8s", b);
	}
	printf("\n");
	for (int t = 0; t < TESTS; t++) {
		printf("%-26s", tests[t].name);
		for (int s = 0; s < ns; s++) {
			double d[MAXR];

			for (int r = 0; r < rounds; r++)
				d[r] = (v[s][t][r] / v[0][t][r] - 1) * 100;
			printf(s ? "%8.1f" : "%8.1f", median(v[s][t], rounds) / tests[t].unit);
			if (s)
				printf(" %+5.1f%%", median(d, rounds));
		}
		printf("\n");
		if (t == CALC) {
			printf("%-26s", "  = clock of the cores, MHz");
			for (int s = 0; s < ns; s++)
				printf(s ? "%15.0f" : "%7.0f", median(v[s][t], rounds) / CORES / LANES / 1e6);
			printf("\n");
		}
	}
	return 0;
}

/************************ counters ************************/
enum { FE, TILER, MEM, SC, BLOCKS };	/* = the driver's PRFCNT_BLOCK_TYPE_ */
#define NC 64
static double sum[BLOCKS][NC];		/* of the loaded seconds */
static int blocks[BLOCKS];
static volatile int over;
static void end(int sig) { over = 1; }

/* busiest CPU core and all eight together, in percent, since the last call */
static void cpu_load(int *top, int *all)
{
	static uint64_t was[8][2];
	static char b[8192];
	char *p = b;
	uint64_t busy = 0, total = 0;

	*top = *all = 0;
	get("/proc/stat", b, sizeof(b));
	while ((p = strstr(p, "\ncpu"))) {
		unsigned long long a[8] = { 0 };
		uint64_t i, s = 0;
		int c;

		p++;
		if (sscanf(p, "cpu%d %llu %llu %llu %llu %llu %llu %llu %llu", &c, a, a + 1, a + 2, a + 3, a + 4, a + 5, a + 6, a + 7) < 5 || c < 0 || c > 7)
			continue;
		for (int k = 0; k < 8; k++)
			s += a[k];
		i = a[3] + a[4];
		if (was[c][1] && s > was[c][1]) {
			uint64_t ds = s - was[c][1], db = ds - (i - was[c][0]);
			if ((int)(db * 100 / ds) > *top)
				*top = db * 100 / ds;
			busy += db;
			total += ds;
		}
		was[c][0] = i;
		was[c][1] = s;
	}
	if (total)
		*all = busy * 100 / total;
}
#define V(b, i) d[b][i]
static int count(int seconds)
{
	struct kbase_ioctl_version_check ver = { 11, 0 };
	struct kbase_ioctl_set_flags flags = { 2 };	/* only looks, sends no work */
	struct prfcnt_request_item req[7];
	union kbase_ioctl_kinstr_prfcnt_setup setup;
	struct prfcnt_control_cmd cmd = { .cmd = PRFCNT_CONTROL_CMD_START };
	int fd = open(path("/dev/mali0"), O_RDWR | O_CLOEXEC), c, loaded = 0, quiet = 0, n = 0;
	double sec = 0;
	uint8_t *map;

	if (fd < 0)
		return printf("Can't open the GPU: %s\n", strerror(errno)), 1;
	if (ioctl(fd, KBASE_IOCTL_VERSION_CHECK, &ver) || ioctl(fd, KBASE_IOCTL_SET_FLAGS, &flags))
		return printf("The GPU driver says no: %s\n", strerror(errno)), 1;
	memset(req, 0, sizeof(req));
	req[n].hdr.item_type = PRFCNT_REQUEST_TYPE_MODE;
	req[n++].u.req_mode.mode = PRFCNT_MODE_MANUAL;
	req[n].hdr.item_type = PRFCNT_REQUEST_TYPE_SCOPE;
	req[n++].u.req_scope.scope = PRFCNT_SCOPE_GLOBAL;
	for (int b = 0; b < BLOCKS; b++) {
		req[n].hdr.item_type = PRFCNT_REQUEST_TYPE_ENABLE;
		req[n].u.req_enable.block_type = b;
		req[n].u.req_enable.set = PRFCNT_SET_PRIMARY;
		req[n].u.req_enable.enable_mask[0] = ~0ULL;
		n++;
	}
	n++;			/* an empty one ends the list */
	memset(&setup, 0, sizeof(setup));
	setup.in.request_item_count = n;
	setup.in.request_item_size = sizeof(req[0]);
	setup.in.requests_ptr = (uintptr_t)req;
	c = ioctl(fd, KBASE_IOCTL_KINSTR_PRFCNT_SETUP, &setup);
	if (c < 0)
		return printf("The GPU driver gives no counters: %s\n", strerror(errno)), 1;
	map = mmap(0, setup.out.prfcnt_mmap_size_bytes, PROT_READ, MAP_PRIVATE, c, 0);
	if (map == MAP_FAILED)
		return printf("The counters can't be read: %s\n", strerror(errno)), 1;
	if (ioctl(c, KBASE_IOCTL_KINSTR_PRFCNT_CMD, &cmd))
		return printf("The counters don't start: %s\n", strerror(errno)), 1;
	signal(SIGINT, end);
	signal(SIGTERM, end);
	signal(SIGHUP, end);

	puts("Start the game or 3DMark now. This ends by itself after the load.");
	puts("              GPU                                RAM                          CPU");
	puts("time       MHz busy pixel vertex calc textures   MHz  read write GB/s waits  little  big MHz busiest core  heat");
	for (int s = 0; s < seconds && !over; s++) {
		struct prfcnt_sample_access at;
		struct prfcnt_metadata *m;
		double d[BLOCKS][NC], dt = 0, act, khz;
		int cores = 0, slices = 0, top, all, hz, road;
		char stamp[16];
		time_t t;

		sleep(1);
		cmd.cmd = PRFCNT_CONTROL_CMD_SAMPLE_SYNC;
		if (ioctl(c, KBASE_IOCTL_KINSTR_PRFCNT_CMD, &cmd) || ioctl(c, KBASE_IOCTL_KINSTR_PRFCNT_GET_SAMPLE, &at)) {
			printf("no sample: %s\n", strerror(errno));
			continue;
		}
		memset(d, 0, sizeof(d));
		memset(blocks, 0, sizeof(blocks));
		for (m = (void *)(map + at.sample_offset_bytes); m->hdr.item_type != FLEX_LIST_TYPE_NONE; m++) {
			if (m->hdr.item_type == PRFCNT_SAMPLE_META_TYPE_SAMPLE) {
				dt = (m->u.sample_md.timestamp_end - m->u.sample_md.timestamp_start) * 1e-9;
			} else if (m->hdr.item_type == PRFCNT_SAMPLE_META_TYPE_BLOCK && m->u.block_md.block_type < BLOCKS) {
				const uint64_t *v = (const void *)(map + m->u.block_md.values_offset);

				for (int i = 4; i < NC; i++)
					d[m->u.block_md.block_type][i] += v[i];
				blocks[m->u.block_md.block_type]++;
			}
		}
		ioctl(c, KBASE_IOCTL_KINSTR_PRFCNT_PUT_SAMPLE, &at);
		cores = blocks[SC] ? blocks[SC] : 1;
		slices = blocks[MEM] ? blocks[MEM] : 1;
		khz = number(KG "gpu_clock");
		khz = khz < 10000 ? khz * 1000 : khz;
		act = V(FE, 6);
		cpu_load(&top, &all);
		if (dt <= 0 || act <= 0)
			continue;
		ram(&hz, &road);	/* the real one with the lab module */
		t = time(0);
		strftime(stamp, sizeof(stamp), "%T", localtime(&t));
		printf("%s  %4.0f %3.0f%% %4.0f%% %5.0f%% %3.0f%%    %4.0f%%  %4d  %5.1f %5.1f      %4.0f%%    %4d %4d %10d%%   %4d C\n", stamp,
		       khz / 1000, khz > 0 ? act / dt / khz / 10 : 0, V(FE, 10) / act * 100, V(FE, 18) / act * 100,
		       V(SC, 27) / act / cores * 100, V(SC, 40) / act / cores * 100, hz,
		       V(MEM, 32) * 16 / dt / 1e9, V(MEM, 47) * 16 / dt / 1e9,
		       (V(MEM, 33) + V(MEM, 48)) / act / slices * 100,
		       number("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq") / 1000,
		       number("/sys/devices/system/cpu/cpu4/cpufreq/scaling_cur_freq") / 1000, top, temp());
		if (khz > 0 && act / dt / khz / 1000 > 0.8) {
			loaded++;
			quiet = 0;
			sec += dt;
			for (int b = 0; b < BLOCKS; b++)
				for (int i = 0; i < NC; i++)
					sum[b][i] += d[b][i];
		} else if (loaded >= 20 && ++quiet == 4) {
			break;
		}
	}
	cmd.cmd = PRFCNT_CONTROL_CMD_STOP;
	ioctl(c, KBASE_IOCTL_KINSTR_PRFCNT_CMD, &cmd);
	if (!loaded)
		return puts("There was no load."), 1;
	printf("\nSum of %d seconds with load (%.1f s), %d cores, %d cache slices, millions:\n", loaded, sec, blocks[SC], blocks[MEM]);
	for (int b = 0; b < BLOCKS; b++) {
		printf("%s", (const char *[]){ "FE", "TI", "L2", "SC" }[b]);
		for (int i = 4; i < NC; i++)
			if (sum[b][i] >= 5e4)
				printf(" %d:%.1f", i, sum[b][i] / 1e6);
		printf("\n");
	}
	return 0;
}

int main(int argc, char **argv)
{
	int rounds = argc > 3 ? atoi(argv[2]) : 0;

	setvbuf(stdout, 0, _IOLBF, 0);
	find_zone(zone, "G3D");
	find_zone(zone_big, "BIG");
	if (argc >= 2 && argc <= 3 && !strcmp(argv[1], "count"))
		return count(argc > 2 ? atoi(argv[2]) : 900);
	if (argc > 3 && !strcmp(argv[1], "speed") && rounds >= 1 && rounds <= MAXR && argc - 3 <= MAXS)
		return speed(rounds, argc - 3, argv + 3);
	puts("n9gpu speed <rounds> <MHz> ... | count [seconds]");
	return 1;
}
