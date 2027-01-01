// The data check of n9bw, in a file of its own because it is built with -mgeneral-regs-only:
// the kernel of xxTR (v46.0, and our lab kernel 1 made from it) searches file names with vector registers that it doesn't
// save (arch/arm64/lib/strrchr.S). A program that is started on the same core can so change them in the middle of a
// copy, and the copy then holds "////////////////" and a piece of a file name. That looks like a RAM error and isn't one.
#include "n9data.h"

/* what belongs at word i in pass p: random bits, or all wires flipping at once */
static inline uint64_t want(uint64_t i, uint64_t p)
{
	switch (p & 3) {
	case 0:
	case 2: {
		uint64_t x = (i + 1) * 0x9E3779B97F4A7C15ULL ^ p * 0xD1B54A32D192ED03ULL;
		return x ^ x >> 29;
	}
	case 1:
		return (i & 1) ? ~0ULL : 0;
	default:
		return (i & 1) ? 0xAAAA5555AAAA5555ULL : 0x5555AAAA5555AAAAULL;
	}
}
void data_fill(uint64_t *b, uint64_t words, uint64_t p)
{
	for (uint64_t i = 0; i < words; i++)
		b[i] = want(i, p);
}
/* a multiple of 64 bytes */
void data_copy(uint64_t *d, const uint64_t *s, uint64_t words)
{
#ifdef __aarch64__
	const uint64_t *e = s + words;

	__asm__ volatile(
		"1: ldp x8,x9,[%0]\n ldp x10,x11,[%0,#16]\n ldp x12,x13,[%0,#32]\n ldp x14,x15,[%0,#48]\n"
		"prfm pldl1strm,[%0,#512]\n"
		"stp x8,x9,[%1]\n stp x10,x11,[%1,#16]\n stp x12,x13,[%1,#32]\n stp x14,x15,[%1,#48]\n"
		"add %0,%0,#64\n add %1,%1,#64\n cmp %0,%2\n b.lo 1b\n"
		: "+r"(s), "+r"(d) : "r"(e)
		: "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "cc", "memory");
#else
	for (uint64_t i = 0; i < words; i++)
		d[i] = s[i];
#endif
}
/* the first wrong word from i on, or words if all are right */
uint64_t data_wrong(const uint64_t *b, uint64_t i, uint64_t words, uint64_t p, uint64_t *is, uint64_t *should)
{
	for (; i < words; i++) {
		uint64_t v = *(const volatile uint64_t *)&b[i], w = want(i, p);

		if (__builtin_expect(v == w, 1))
			continue;
		*is = v;
		*should = w;
		return i;
	}
	return words;
}
/* the place and pass that random data v belongs to: a block from the wrong place, or too old? */
int data_whose(uint64_t v, uint64_t words, uint64_t *i, uint64_t *p)
{
	uint64_t x = v ^ v >> 29 ^ v >> 58;

	for (*p = 0; *p < 500; *p += 2) {
		*i = (x ^ *p * 0xD1B54A32D192ED03ULL) * 0xF1DE83E19937733DULL - 1;
		if (*i < words)
			return 1;
	}
	return 0;
}
