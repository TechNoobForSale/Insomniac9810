/* gpu <SRAM image>: runs the kernel's own code on a copy of the phone's SRAM, and saves it also after each write to
 * the header of the table. Then tries every voltage for every row. */
#define TABLE 0x1d300
static u8 dump[0x30000], before[0x30000];
static int steps;
static void save(const char *name)
{
	FILE *f = fopen(name, "wb");

	fwrite(dump, 1, sizeof(dump), f);
	fclose(f);
}
static u32 sram_read(const void *p) { return *(volatile u32 *)p; }
static void sram_write(u32 v, void *p)
{
	char name[16];

	*(volatile u32 *)p = v;
	if (steps && (u8 *)p < dump + TABLE + FVMAP_SPARE) {
		snprintf(name, sizeof(name), "mid%d.bin", steps++);
		save(name);
	}
}
static int extend(void) { return fvmap_sram_extend(dump + TABLE, 4, gpu_extra, ARRAY_SIZE(gpu_extra), 0x3ff0007, 16, volt_max(ACPM_DVFS_G3D, 0)); }
int main(int argc, char **argv)
{
	static const struct { unsigned id, stock; const char *name; } row[] = {
		{ ACPM_DVFS_MIF, 737500, "RAM" }, { ACPM_DVFS_INT, 793750, "INT" }, { ACPM_DVFS_CPUCL0, 1118750, "little" },
		{ ACPM_DVFS_CPUCL1, 1237500, "big" }, { ACPM_DVFS_G3D, 718750, "GPU 598" }, { ACPM_DVFS_G3D, 1006250, "GPU 1053" }, { 0x0b040008, 700000, "display" } };
	FILE *f = fopen(argv[1], "rb");
	int ret, i, bad = 0, lo = 1 << 30, hi = 0;
	unsigned uv, top, low;

	if (!f || fread(dump, 1, sizeof(dump), f) != sizeof(dump))
		return puts("the SRAM image has to be 0x30000 bytes long"), 1;
	memcpy(before, dump, sizeof(dump));

	/* something else in the spare part: nothing may change */
	dump[TABLE + FVMAP_SPARE + 100] = 1;
	ret = extend();
	dump[TABLE + FVMAP_SPARE + 100] = 0;
	if (ret != -EBUSY || memcmp(dump, before, sizeof(dump)))
		bad++, puts("  FAILED: the spare part wasn't empty");
	for (i = 0; i < 4; i++) {	/* a clock with more than a PLL */
		ret = fvmap_sram_extend(dump + TABLE, i, gpu_extra, ARRAY_SIZE(gpu_extra), 0x3ff0007, 16, 1050000);
		if (ret >= 0 || memcmp(dump, before, sizeof(dump)))
			bad++, printf("  FAILED: clock %d was extended (%d)\n", i, ret);
	}

	steps = 1;
	ret = extend();
	printf("  %d speeds now, header written in %d steps\n", ret, steps - 1);
	steps = 0;
	save("extended.bin");
	for (i = 0; i < (int)sizeof(dump); i++)
		if (dump[i] != before[i] && !(i >= TABLE + 96 && i < TABLE + 120))
			lo = min(lo, i), hi = max(hi, i);
	printf("  bytes changed outside of the header: SRAM 0x%x to 0x%x\n", lo, hi);
	if (ret != 17 || lo < TABLE + FVMAP_SPARE || hi >= TABLE + FVMAP_SPARE_END)
		bad++, puts("  FAILED");
	if (extend() >= 0)
		bad++, puts("  FAILED: it was extended twice");

	for (i = 0; i < (int)ARRAY_SIZE(row); i++)
		for (int pc = -20; pc <= 10; pc += 10) {
			for (top = low = uv = 0; uv < 4000000; uv += 250)
				if (volt_allowed(row[i].id, row[i].stock, uv, pc)) {
					top = uv;
					if (!low)
						low = uv;
				}
			if (pc == 0 || pc == 10)
				printf("  %-8s stock %7.2f mV, margin %3d %%: apps can set %7.2f to %7.2f mV\n", row[i].name, row[i].stock / 1e3, pc, low / 1e3, top / 1e3);
			if (top > volt_max(row[i].id, row[i].stock) || (pc > 0 && top + top / 100 * pc > volt_max(row[i].id, row[i].stock)))
				bad++, puts("  FAILED: too high");
		}
	return bad;
}
