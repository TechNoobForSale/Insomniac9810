// Does the kernel leave a program's vector registers alone? One program keeps known values in all 32 of them and only looks at
// them, while another one on the same core starts programs all the time. Prints the first damage, or how long it was fine.
//   regs <seconds>
#define _GNU_SOURCE
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

// fills q0 to q31, then looks n times whether anything changed; the registers as found go to out
extern long hold(uint64_t *out, long n);
__asm__(
"	.text\n	.global hold\n	.type hold,%function\nhold:\n"
"	stp d8, d9, [sp, #-64]!\n	stp d10, d11, [sp, #16]\n	stp d12, d13, [sp, #32]\n	stp d14, d15, [sp, #48]\n"
"	.irp i,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
"	mov x9, #0x1100\n	add x9, x9, #\\i\n	dup v\\i\\().2d, x9\n"
"	.endr\n"
"1:	mov x10, #0\n"
"	.irp i,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
"	mov x9, #0x1100\n	add x9, x9, #\\i\n"
"	fmov x11, d\\i\n	eor x11, x11, x9\n	orr x10, x10, x11\n"
"	mov x11, v\\i\\().d[1]\n	eor x11, x11, x9\n	orr x10, x10, x11\n"
"	.endr\n"
"	cbnz x10, 2f\n	subs x1, x1, #1\n	b.ne 1b\n"
"2:\n"
"	stp q0, q1, [x0]\n	stp q2, q3, [x0, #32]\n	stp q4, q5, [x0, #64]\n	stp q6, q7, [x0, #96]\n"
"	stp q16, q17, [x0, #128]\n	str q18, [x0, #160]\n"
"	ldp d10, d11, [sp, #16]\n	ldp d12, d13, [sp, #32]\n	ldp d14, d15, [sp, #48]\n	ldp d8, d9, [sp], #64\n"
"	mov x0, x10\n	ret\n");

int main(int argc, char **argv)
{
	int sec = argc > 1 ? atoi(argv[1]) : 20, loops = 0;
	struct timespec a, b;
	uint64_t out[22];
	cpu_set_t s;
	pid_t p;

	if (argc > 2)
		return 0;	/* the program that is started all the time */
	CPU_ZERO(&s);
	CPU_SET(1, &s);
	sched_setaffinity(0, sizeof(s), &s);
	p = fork();
	if (!p) {
		for (;;) {
			pid_t q = fork();
			if (!q) {
				execl(argv[0], argv[0], "1", "x", (char *)0);
				_exit(1);
			}
			waitpid(q, 0, 0);
		}
	}
	clock_gettime(CLOCK_MONOTONIC, &a);
	do {
		if (hold(out, 20000)) {
			static const int which[] = { 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18 };
			kill(p, SIGKILL);
			printf("DAMAGED after %d rounds:", loops);
			for (int i = 0; i < 11; i++)
				if (out[i * 2] != 0x1100u + which[i] || out[i * 2 + 1] != 0x1100u + which[i]) {
					printf(" q%d ", which[i]);
					for (int k = 0; k < 16; k++) {
						unsigned char c = ((unsigned char *)&out[i * 2])[k];
						printf(c > 31 && c < 127 ? "%c" : "\\%02x", c);
					}
				}
			puts("");
			return 2;
		}
		loops++;
		clock_gettime(CLOCK_MONOTONIC, &b);
	} while (b.tv_sec - a.tv_sec < sec);
	kill(p, SIGKILL);
	printf("fine for %d s, %d rounds\n", sec, loops);
	return 0;
}
