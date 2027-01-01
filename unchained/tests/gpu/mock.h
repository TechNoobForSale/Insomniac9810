/* just enough of the kernel to build the table code on a PC */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint32_t u32;

#define __iomem
#define ARRAY_SIZE(a)		(sizeof(a) / sizeof((a)[0]))
#define DIV_ROUND_UP(a, b)	(((a) + (b) - 1) / (b))
#define min(a, b)		((a) < (b) ? (a) : (b))
#define max(a, b)		((a) > (b) ? (a) : (b))
#define mb()			__sync_synchronize()
#define ACPM_DVFS_MIF		0x0b040000
#define ACPM_DVFS_INT		0x0b040001
#define ACPM_DVFS_CPUCL0	0x0b040002
#define ACPM_DVFS_CPUCL1	0x0b040003
#define ACPM_DVFS_G3D		0x0b040004

struct fvmap_header { u8 bytes[24]; };
static u32 sram_read(const void *p);
static void sram_write(u32 v, void *p);
