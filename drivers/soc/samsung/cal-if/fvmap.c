#include <linux/types.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/io.h>
#include <linux/debugfs.h>
#include <linux/uaccess.h>
#include <linux/kobject.h>
#include <linux/mutex.h>
#include <dt-bindings/clock/exynos9810.h>
#include <soc/samsung/cal-if.h>

#include "fvmap.h"
#include "cmucal.h"
#include "vclk.h"
#include "ra.h"

#define FVMAP_SIZE		(SZ_8K)
#define STEP_UV			(6250)

void __iomem *fvmap_base;
void __iomem *sram_fvmap_base;

static int init_margin_table[MAX_MARGIN_ID];
static int volt_offset_percent = 0;
#if defined(CONFIG_SAMSUNG_VST_CAL)
static int volt_vst_cal;
int volt_vst_cal_bdata;
EXPORT_SYMBOL(volt_vst_cal_bdata);
#endif
static int percent_margin_table[MAX_MARGIN_ID];

static int __init get_mif_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_MIF] = volt;

	return 0;
}
early_param("mif", get_mif_volt);

static int __init get_int_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_INT] = volt;

	return 0;
}
early_param("int", get_int_volt);

static int __init get_big_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_BIG] = volt;

	return 0;
}
early_param("big", get_big_volt);

static int __init get_lit_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_LIT] = volt;

	return 0;
}
early_param("lit", get_lit_volt);

static int __init get_g3d_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_G3D] = volt;

	return 0;
}
early_param("g3d", get_g3d_volt);

static int __init get_intcam_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_INTCAM] = volt;

	return 0;
}
early_param("intcam", get_intcam_volt);

static int __init get_cam_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_CAM] = volt;

	return 0;
}
early_param("cam", get_cam_volt);

static int __init get_disp_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_DISP] = volt;

	return 0;
}
early_param("disp", get_disp_volt);

static int __init get_g3dm_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_G3DM] = volt;

	return 0;
}
early_param("g3dm", get_g3dm_volt);

static int __init get_cp_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_CP] = volt;

	return 0;
}
early_param("cp", get_cp_volt);

static int __init get_fsys0_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_FSYS0] = volt;

	return 0;
}
early_param("fsys0", get_fsys0_volt);

static int __init get_aud_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_AUD] = volt;

	return 0;
}
early_param("aud", get_aud_volt);

static int __init get_iva_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_IVA] = volt;

	return 0;
}
early_param("iva", get_iva_volt);

static int __init get_score_volt(char *str)
{
	int volt;

	get_option(&str, &volt);
	init_margin_table[MARGIN_SCORE] = volt;

	return 0;
}
early_param("score", get_score_volt);

static int __init get_percent_margin_volt(char *str)
{
	int percent;

	get_option(&str, &percent);
	volt_offset_percent = percent;

	return 0;
}
early_param("volt_offset_percent", get_percent_margin_volt);

#if defined(CONFIG_SAMSUNG_VST_CAL)
static int __init get_vst_margin_volt(char *str)
{
	unsigned int vst_volt;

	get_option(&str, &vst_volt);
	volt_vst_cal = vst_volt;

	return 0;
}
early_param("vst_adjust", get_vst_margin_volt);
#endif

int fvmap_set_raw_voltage_table(unsigned int id, int uV)
{
	struct fvmap_header *fvmap_header;
	struct rate_volt_header *fv_table;
	int num_of_lv;
	int idx, i;

	idx = GET_IDX(id);

	fvmap_header = sram_fvmap_base;
	fv_table = sram_fvmap_base + fvmap_header[idx].o_ratevolt;
	num_of_lv = fvmap_header[idx].num_of_lv;

	for (i = 0; i < num_of_lv; i++)
		fv_table->table[i].volt += uV;

	return 0;
}

int fvmap_get_voltage_table(unsigned int id, unsigned int *table)
{
	struct fvmap_header *fvmap_header = fvmap_base;
	struct rate_volt_header *fv_table;
	int idx, i;
	int num_of_lv;

	if (!IS_ACPM_VCLK(id))
		return 0;

	idx = GET_IDX(id);

	fvmap_header = fvmap_base;
	fv_table = fvmap_base + fvmap_header[idx].o_ratevolt;
	num_of_lv = fvmap_header[idx].num_of_lv;

	for (i = 0; i < num_of_lv; i++)
		table[i] = fv_table->table[i].volt;

	return num_of_lv;

}

int fvmap_get_raw_voltage_table(unsigned int id)
{
	struct fvmap_header *fvmap_header;
	struct rate_volt_header *fv_table;
	int idx, i;
	int num_of_lv;

	idx = GET_IDX(id);

	fvmap_header = sram_fvmap_base;
	fv_table = sram_fvmap_base + fvmap_header[idx].o_ratevolt;
	num_of_lv = fvmap_header[idx].num_of_lv;

	for (i = 0; i < num_of_lv; i++)
		printk("dvfs id : %d  %d Khz : %d uv\n", ACPM_VCLK_TYPE | id,
		       fv_table->table[i].rate, fv_table->table[i].volt);

	return 0;
}

static void check_percent_margin(struct rate_volt_header *head, unsigned int num_of_lv)
{
	int org_volt;
	int percent_volt;
	int i;

	if (!volt_offset_percent)
		return;

	for (i = 0; i < num_of_lv; i++) {
		org_volt = head->table[i].volt;
		percent_volt = org_volt * volt_offset_percent / 100;
		head->table[i].volt = org_volt + rounddown(percent_volt, STEP_UV);
	}
}

#if defined(CONFIG_SAMSUNG_VST_CAL)
static void check_vst_margin(void)
{
	int i;
	int bit = 1;
	int tmp = 0;
	int crc = 0;
	int magic = 0;
	int margin = volt_vst_cal;

	/* initialize vst cal bdata before using it */
	volt_vst_cal_bdata = 0;

	if (!volt_vst_cal) {
		pr_info("[svst] no vst cal\n");
		return;
	}

	/* check magic */
	magic = margin & 0xffffffc0;
	if ((magic >> 6) != NAD_CRC_MAGIC) {
		pr_info("[svst] invalid magic = %d\n", magic);
		return;
	}

	/* check crc */
	crc = margin & 0x3;
	margin = margin >> 2;

	for (i = 0; i < 30; i++) {
		if (bit & margin)
			tmp++;
		bit = bit << 1;
	}
	tmp = (tmp % 4);
	if (tmp != 0)
		tmp = 4 - tmp;

	pr_info("[svst] crc = %d, tmp = %d\n", crc, tmp);

	if (crc != tmp) {
		pr_info("[svst] broken crc\n");
		return;
	}

	margin = margin & 0xf;
	volt_vst_cal_bdata = margin;
	pr_info("[svst] result = %d, bdata = %d\n", margin, volt_vst_cal_bdata);

	bit = 1;
	for (i = 0; i < 4; i++) {
		if (bit & margin) {
			if (i == 0) {
				pr_info("[svst] big[%d]\n", NAD_VST_CAL_VOLT);
				init_margin_table[MARGIN_BIG] += NAD_VST_CAL_VOLT;
			} else if (i == 1) {
				pr_info("[svst] lit[%d]\n", NAD_VST_CAL_VOLT);
				init_margin_table[MARGIN_LIT] += NAD_VST_CAL_VOLT;
			} else if (i == 2) {
				pr_info("[svst] g3d[%d]\n", NAD_VST_CAL_VOLT);
				init_margin_table[MARGIN_G3D] += NAD_VST_CAL_VOLT;
			} else {
				pr_info("[svst] mif[%d]\n", NAD_VST_CAL_VOLT);
				init_margin_table[MARGIN_MIF] += NAD_VST_CAL_VOLT;
			}
		}
		bit = bit << 1;
	}
}
#endif
static int get_vclk_id_from_margin_id(int margin_id)
{
	int size = cmucal_get_list_size(ACPM_VCLK_TYPE);
	int i;
	struct vclk *vclk;

	for (i = 0; i < size; i++) {
		vclk = cmucal_get_node(ACPM_VCLK_TYPE | i);

		if (vclk->margin_id == margin_id)
			return i;
	}

	return -EINVAL;
}

/*
 * Unchained: the power firmware (ACPM) keeps the speeds and voltages of every
 * clock in its SRAM. From here on: access to single rows, bounds for voltages
 * that come from apps, and extra rows above the fastest stock speed.
 */
static DEFINE_MUTEX(fvmap_lock);

/* the SRAM is device memory: only touch it with whole, aligned words */
#define sram_read(p)		__raw_readl(p)
#define sram_write(v, p)	__raw_writel(v, p)

/*
 * The highest voltage that an app may set, in uV. A row whose own voltage is
 * higher may keep that one. A clock that is not listed here can't get more than
 * the chip's own values at all.
 */
static const struct {
	unsigned int id;
	unsigned int max;
} volt_limit[] = {
	{ ACPM_DVFS_MIF,	 950000 },
	{ ACPM_DVFS_INT,	 900000 },
	{ ACPM_DVFS_CPUCL0,	1200000 },
	{ ACPM_DVFS_CPUCL1,	1256250 },
	{ ACPM_DVFS_G3D,	1050000 },
};
#define VOLT_BELOW_STOCK	200000
#define PERCENT_MIN		(-20)
#define PERCENT_MAX		10
#define FVMAP_MAX_DOMAIN	16

/* voltages before any app changed them, per clock and row */
static unsigned int *volt_stock[FVMAP_MAX_DOMAIN];

/*
 * A clock that runs an overclocked row (see unchained_ram.c). Its voltage belongs
 * to that driver then: an app's undervolt, made for the stock speed, must not get
 * below it. Percent margins are remembered and come back with the stock row.
 */
static struct {
	unsigned int rate;	/* kHz, 0: the clock is free */
	unsigned int volt;	/* uV of that row before */
} fvmap_taken[FVMAP_MAX_DOMAIN];

static struct rate_volt_header *fvmap_rows(unsigned int id, int *num_of_lv)
{
	struct fvmap_header *header = sram_fvmap_base;
	int idx = GET_IDX(id);

	if (!sram_fvmap_base || !fvmap_base || !IS_ACPM_VCLK(id) ||
	    idx >= cmucal_get_list_size(ACPM_VCLK_TYPE))
		return NULL;

	*num_of_lv = header[idx].num_of_lv;
	return sram_fvmap_base + header[idx].o_ratevolt;
}

/* unchained-bounds-begin (this part is also tested on a PC) */
static unsigned int volt_max(unsigned int id, unsigned int stock)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(volt_limit); i++)
		if (volt_limit[i].id == id)
			return max(volt_limit[i].max, stock);

	return stock;
}

/* @percent: the firmware adds this much to every row of the clock */
static bool volt_allowed(unsigned int id, unsigned int stock, unsigned int uV, int percent)
{
	unsigned int worst = uV;

	if (!stock || uV > 2000000 || uV + VOLT_BELOW_STOCK < stock)
		return false;
	if (percent > 0)
		worst += uV / 100 * percent;

	return worst <= volt_max(id, stock);
}
/* unchained-bounds-end */

/* what the firmware should add to every row of the clock now */
static int fvmap_percent(unsigned int id)
{
	struct vclk *vclk = cmucal_get_node(id);

	if (GET_IDX(id) < FVMAP_MAX_DOMAIN && fvmap_taken[GET_IDX(id)].rate)
		return 0;

	return vclk ? percent_margin_table[vclk->margin_id] : 0;
}

static int fvmap_percent_allowed(unsigned int id, int percent)
{
	struct rate_volt_header *fv;
	int i, num_of_lv, idx = GET_IDX(id);

	if (percent < PERCENT_MIN || percent > PERCENT_MAX)
		return -EINVAL;
	if (percent <= 0)
		return 0;

	fv = fvmap_rows(id, &num_of_lv);
	if (!fv || idx >= FVMAP_MAX_DOMAIN || !volt_stock[idx])
		return -ENODEV;
	for (i = 0; i < num_of_lv; i++)
		if (!volt_allowed(id, volt_stock[idx][i], sram_read(&fv->table[i].volt), percent))
			return -ERANGE;

	return 0;
}

/* with fvmap_lock */
static int __fvmap_write_volt(unsigned int id, unsigned int rate, unsigned int uV)
{
	struct rate_volt_header *fv, *copy;
	int i, num_of_lv, idx = GET_IDX(id), ret = -EINVAL;

	fv = fvmap_rows(id, &num_of_lv);
	if (!fv || idx >= FVMAP_MAX_DOMAIN || !volt_stock[idx])
		return -ENODEV;
	if (uV > 2000000)
		return -ERANGE;
	uV = DIV_ROUND_UP(uV, STEP_UV) * STEP_UV;

	copy = fvmap_base + ((struct fvmap_header *)fvmap_base)[idx].o_ratevolt;

	for (i = 0; i < num_of_lv; i++) {
		if (sram_read(&fv->table[i].rate) != rate)
			continue;
		if (!volt_allowed(id, volt_stock[idx][i], uV, fvmap_percent(id))) {
			pr_warn("unchained: %u uV for %u kHz is out of bounds (stock %u, limit %u)\n",
				uV, rate, volt_stock[idx][i], volt_max(id, volt_stock[idx][i]));
			ret = -ERANGE;
			break;
		}
		sram_write(uV, &fv->table[i].volt);
		copy->table[i].volt = uV;
		/* report what the SRAM really holds now */
		ret = sram_read(&fv->table[i].volt) == uV ? 0 : -EIO;
		/*
		 * The firmware only looks at the row when the speed changes. A
		 * margin makes it set the voltage again, so a clock that stays
		 * at this speed gets the new one too.
		 */
		cal_dfs_set_volt_margin(id, fvmap_percent(id));
		break;
	}

	return ret;
}

int fvmap_write_volt(unsigned int id, unsigned int rate, unsigned int uV)
{
	int ret = -EBUSY;

	mutex_lock(&fvmap_lock);
	if (GET_IDX(id) >= FVMAP_MAX_DOMAIN || fvmap_taken[GET_IDX(id)].rate != rate)
		ret = __fvmap_write_volt(id, rate, uV);
	mutex_unlock(&fvmap_lock);

	return ret;
}

/*
 * The row @rate runs faster than stock from now on and needs @uV. Call it again
 * for another voltage. Other rows of the clock stay free, but get no margin.
 */
int fvmap_take_row(unsigned int id, unsigned int rate, unsigned int uV)
{
	struct rate_volt_header *fv;
	int i, num_of_lv, idx = GET_IDX(id), ret;
	unsigned int volt = 0;

	fv = fvmap_rows(id, &num_of_lv);
	if (!fv || idx >= FVMAP_MAX_DOMAIN || !rate)
		return -ENODEV;

	mutex_lock(&fvmap_lock);
	if (!fvmap_taken[idx].rate) {
		for (i = 0; i < num_of_lv; i++)
			if (sram_read(&fv->table[i].rate) == rate)
				volt = sram_read(&fv->table[i].volt);
		fvmap_taken[idx].volt = volt;
		fvmap_taken[idx].rate = volt ? rate : 0;
	}
	ret = fvmap_taken[idx].rate == rate ? __fvmap_write_volt(id, rate, uV) : -EINVAL;
	mutex_unlock(&fvmap_lock);

	return ret;
}

/* the row is stock again: its voltage and the margin from before come back */
int fvmap_release_row(unsigned int id)
{
	int idx = GET_IDX(id), ret = 0;
	unsigned int rate;

	if (idx >= FVMAP_MAX_DOMAIN)
		return -ENODEV;

	mutex_lock(&fvmap_lock);
	rate = fvmap_taken[idx].rate;
	if (rate) {
		fvmap_taken[idx].rate = 0;
		ret = __fvmap_write_volt(id, rate, fvmap_taken[idx].volt);
	}
	mutex_unlock(&fvmap_lock);

	return ret;
}

static void fvmap_keep_stock(void)
{
	int i, k, num_of_lv, size = cmucal_get_list_size(ACPM_VCLK_TYPE);
	struct rate_volt_header *fv;

	for (i = 0; i < size && i < FVMAP_MAX_DOMAIN; i++) {
		fv = fvmap_rows(ACPM_VCLK_TYPE | i, &num_of_lv);
		if (!fv || !num_of_lv)
			continue;
		volt_stock[i] = kcalloc(num_of_lv, sizeof(**volt_stock), GFP_KERNEL);
		for (k = 0; volt_stock[i] && k < num_of_lv; k++)
			volt_stock[i][k] = sram_read(&fv->table[k].volt);
	}
}

/*
 * Extra speeds above the fastest one of a clock that is made by a PLL alone
 * (the GPU). The firmware's tables have no room for more rows, so a longer
 * copy goes into a part of the SRAM that the firmware leaves empty, and the
 * clock's header is pointed at it. The firmware reads the header on every
 * switch and searches the row by its rate, so nothing else has to know. It
 * then switches to the new speeds in the same way as between the stock ones:
 * voltage first, GPU on the switch clock while the PLL locks.
 *
 * SRAM offsets from the start of the table: the RAM's parameters end at 0x1598
 * and the saved RAM training starts at 0x1900.
 */
#define FVMAP_SPARE		0x15c0
#define FVMAP_SPARE_END		0x1900
#define FVMAP_MAX_LV		24

struct fvmap_extra {
	u32 rate;		/* kHz, fastest first */
	u32 volt;		/* uV above the chip's own voltage for its fastest stock speed */
	u32 mdiv;		/* the divider P stays, S is 0 */
};

/*
 * 26 MHz x M / 4. The idea of GPU steps above 598 MHz on this phone, and the
 * proof that 650 MHz works, are RestlessGoose's (Cadenza kernel).
 */
static const struct fvmap_extra gpu_extra[] = {
	{ 1053000, 287500, 162 },
	{  949000, 193750, 146 },
	{  910000, 168750, 140 },
	{  851500, 125000, 131 },
	{  812500, 106250, 125 },
	{  767000,  81250, 118 },
	{  728000,  62500, 112 },
	{  682500,  37500, 105 },
	{  650000,  25000, 100 },
};
#define GPU_TOP_KHZ		1053000

/* unchained-sram-begin (this part is also built against a copy of the SRAM) */
static int fvmap_sram_extend(void __iomem *sram, int idx,
			     const struct fvmap_extra *extra, int num,
			     u32 pms_mask, u32 m_shift, u32 max_uV)
{
	void __iomem *hdr = sram + idx * sizeof(struct fvmap_header);
	u32 h[6], old[6], area[(FVMAP_SPARE_END - FVMAP_SPARE) / 4];
	u32 *pll, *rows, top_uV;
	u8 *tab;
	int lv, npms, size, i, o_mem, o_pll, o_rv, o_tab;

	for (i = 0; i < 6; i++)
		h[i] = old[i] = sram_read(hdr + 4 * i);

	/* one member, and that is a PLL: no muxes, dividers or gates */
	lv = (h[0] >> 8) & 0xff;
	if ((h[0] >> 16) != 0x0101 || (h[1] & 0xffff) || (h[2] & 0xff00) ||
	    lv < 3 || lv + num > FVMAP_MAX_LV || (h[2] & 0xff) >= lv)
		return -EOPNOTSUPP;

	o_mem = h[4] >> 16;
	o_rv = h[5] & 0xffff;
	o_tab = h[5] >> 16;
	if ((o_mem | o_rv | o_tab) & 3 || o_mem >= FVMAP_SPARE ||
	    o_rv >= FVMAP_SPARE || o_tab >= FVMAP_SPARE)
		return -EOPNOTSUPP;
	o_pll = sram_read(sram + o_mem) & 0xffff;
	if ((o_pll & 3) || o_pll >= FVMAP_SPARE)
		return -EOPNOTSUPP;
	npms = sram_read(sram + o_pll + 4) >> 16;
	if (npms < 3 || npms + num > FVMAP_MAX_LV)
		return -EOPNOTSUPP;

	/* member list, PLL, rates with voltages, PLL setting of each level */
	memset(area, 0, sizeof(area));
	area[0] = FVMAP_SPARE + 4;
	pll = area + 1;
	pll[0] = sram_read(sram + o_pll);
	pll[1] = (sram_read(sram + o_pll + 4) & 0xffff) | (npms + num) << 16;
	for (i = 0; i < npms; i++)
		pll[2 + i] = sram_read(sram + o_pll + 8 + 4 * i);
	for (i = 0; i < num; i++)
		pll[2 + npms + i] = (pll[2] & ~pms_mask) | extra[i].mdiv << m_shift;

	rows = pll + 2 + npms + num;
	for (i = 0; i < 2 * lv; i++)
		rows[2 * num + i] = sram_read(sram + o_rv + 4 * i);
	top_uV = rows[2 * num + 1];
	if (rows[2 * num] >= extra[num - 1].rate || top_uV < 500000 || top_uV >= max_uV)
		return -EOPNOTSUPP;
	for (i = 0; i < num; i++) {
		rows[2 * i] = extra[i].rate;
		rows[2 * i + 1] = min(top_uV + extra[i].volt, max_uV);
	}

	tab = (u8 *)(rows + 2 * (lv + num));
	for (i = 0; i < num; i++)
		tab[i] = npms + i;
	for (i = 0; i < lv; i++) {
		tab[num + i] = sram_read(sram + o_tab + (i & ~3)) >> 8 * (i & 3);
		if (tab[num + i] >= npms)
			return -EOPNOTSUPP;
	}

	size = DIV_ROUND_UP((tab + lv + num) - (u8 *)area, 4);
	if (size > ARRAY_SIZE(area))
		return -ENOSPC;

	for (i = 0; i < ARRAY_SIZE(area); i++)
		if (sram_read(sram + FVMAP_SPARE + 4 * i))
			return -EBUSY;
	for (i = 0; i < size; i++)
		sram_write(area[i], sram + FVMAP_SPARE + 4 * i);
	for (i = 0; i < size; i++)
		if (sram_read(sram + FVMAP_SPARE + 4 * i) != area[i])
			return -EIO;

	/*
	 * Now the header, in an order that is valid after each write: the new
	 * PLL list starts with the old one, and a search never gets to the
	 * rows after the slowest one.
	 */
	h[4] = (h[4] & 0xffff) | FVMAP_SPARE << 16;
	h[0] = (h[0] & ~0xff00) | (lv + num) << 8;
	h[5] = (FVMAP_SPARE + (u32)((u8 *)rows - (u8 *)area)) |
	       (FVMAP_SPARE + (u32)(tab - (u8 *)area)) << 16;
	h[2] += num;
	mb();
	sram_write(h[4], hdr + 16);
	sram_write(h[0], hdr);
	sram_write(h[5], hdr + 20);
	sram_write(h[2], hdr + 8);
	mb();

	for (i = 0; i < 6; i++)
		if (sram_read(hdr + 4 * i) != h[i])
			break;
	if (i == 6)
		return lv + num;

	sram_write(old[2], hdr + 8);
	sram_write(old[5], hdr + 20);
	sram_write(old[0], hdr);
	sram_write(old[4], hdr + 16);

	return -EIO;
}
/* unchained-sram-end */

/* same rows for the kernel: its copy of the table, the PLL's and the clock's */
static int fvmap_extend(unsigned int id, const struct fvmap_extra *extra, int num)
{
	struct fvmap_header *map = fvmap_base;
	struct cmucal_pll_table *pll_table;
	struct rate_volt_header *fv, *copy;
	struct vclk *vclk = cmucal_get_node(id);
	struct vclk_lut *lut;
	struct cmucal_clk *clk;
	struct cmucal_pll *pll;
	unsigned int *params;
	int idx = GET_IDX(id), i, lv, top;
	u32 mask;

	if (!vclk || !vclk->lut || !vclk->list || vclk->num_list != 1 ||
	    !IS_PLL(vclk->list[0]))
		return -EOPNOTSUPP;
	clk = cmucal_get_node(vclk->list[0]);
	if (!clk)
		return -EOPNOTSUPP;
	pll = to_pll_clk(clk);
	top = vclk->lut[0].params[0];
	if (!pll->rate_table || top < 0 || top >= pll->rate_count ||
	    vclk->num_rates != map[idx].num_of_lv)
		return -EOPNOTSUPP;

	/* the speeds have to be what the PLL makes of them, and none above the top one */
	for (i = 0; i < num; i++)
		if (26000 * extra[i].mdiv / pll->rate_table[top].pdiv != extra[i].rate ||
		    extra[i].rate > GPU_TOP_KHZ)
			return -ERANGE;

	lut = kcalloc(vclk->num_rates + num, sizeof(*lut), GFP_KERNEL);
	params = kcalloc(num, sizeof(*params), GFP_KERNEL);
	pll_table = kcalloc(pll->rate_count + num, sizeof(*pll_table), GFP_KERNEL);
	if (!lut || !params || !pll_table) {
		lv = -ENOMEM;
		goto err;
	}

	/* the PLL's fields are where they are expected? */
	if (pll->m_shift != 16 || pll->m_width != 10 || pll->p_shift != 8 ||
	    pll->s_shift != 0 || pll->s_width != 3) {
		lv = -EOPNOTSUPP;
		goto err;
	}
	mask = (BIT(pll->m_width) - 1) << pll->m_shift |
	       (BIT(pll->s_width) - 1) << pll->s_shift;
	lv = fvmap_sram_extend(sram_fvmap_base, idx, extra, num, mask, pll->m_shift,
			       volt_max(id, 0));
	if (lv < 0)
		goto err;

	memcpy(pll_table, pll->rate_table, pll->rate_count * sizeof(*pll_table));
	memcpy(lut + num, vclk->lut, vclk->num_rates * sizeof(*lut));
	for (i = 0; i < num; i++) {
		struct cmucal_pll_table *t = &pll_table[pll->rate_count + i];

		*t = pll->rate_table[top];
		t->rate = extra[i].rate * 1000;
		t->mdiv = extra[i].mdiv;
		t->sdiv = 0;
		params[i] = pll->rate_count + i;
		lut[i].rate = extra[i].rate;
		lut[i].params = &params[i];
	}
	pll->rate_table = pll_table;
	pll->rate_count += num;
	vclk->lut = lut;
	vclk->num_rates += num;
	vclk->max_freq = extra[0].rate;

	for (i = 0; i < 6; i++)
		((u32 *)&map[idx])[i] = sram_read((u32 *)sram_fvmap_base + 6 * idx + i);
	fv = sram_fvmap_base + map[idx].o_ratevolt;
	copy = fvmap_base + map[idx].o_ratevolt;
	for (i = 0; i < lv; i++) {
		copy->table[i].rate = sram_read(&fv->table[i].rate);
		copy->table[i].volt = sram_read(&fv->table[i].volt);
		pr_info("unchained: %s level %d: %u kHz %u uV\n", vclk->name, i,
			copy->table[i].rate, copy->table[i].volt);
	}

	return 0;
err:
	kfree(lut);
	kfree(params);
	kfree(pll_table);

	return lv;
}

/*
 * Frequency that the PLL behind a clock is set to right now, in kHz. This
 * doesn't use ra_recalc_rate(): that counts in Hz with 32 bits, and the PLL of
 * the RAM runs faster than 4.29 GHz.
 */
unsigned int fvmap_read_pll(unsigned int id)
{
	struct vclk *vclk = cmucal_get_node(id);
	unsigned int con0, m, p, s;
	struct cmucal_clk *clk;
	struct cmucal_pll *pll;
	int i;

	if (!vclk || !vclk->list)
		return 0;

	for (i = 0; i < vclk->num_list; i++) {
		if (vclk->list[i] == EMPTY_CLK_ID || !IS_PLL(vclk->list[i]))
			continue;

		clk = cmucal_get_node(vclk->list[i]);
		if (!clk || !clk->pll_con0)
			return 0;
		pll = to_pll_clk(clk);
		con0 = readl(clk->pll_con0);
		m = (con0 >> pll->m_shift) & (BIT(pll->m_width) - 1);
		p = (con0 >> pll->p_shift) & (BIT(pll->p_width) - 1);
		s = (con0 >> pll->s_shift) & (BIT(pll->s_width) - 1);
		return p ? 26000 * m / (p << s) : 0;
	}

	return 0;
}

#define attr_percent(margin_id, type)								\
static ssize_t show_##type##_percent								\
(struct kobject *kobj, struct kobj_attribute *attr, char *buf)					\
{												\
	return snprintf(buf, PAGE_SIZE, "%d\n", percent_margin_table[margin_id]);		\
}												\
												\
static ssize_t store_##type##_percent								\
(struct kobject *kobj, struct kobj_attribute *attr, const char *buf, size_t count)		\
{												\
	int input, vclk_id, ret;								\
												\
	if (sscanf(buf, "%d", &input) != 1)						\
		return -EINVAL;								\
												\
	vclk_id = get_vclk_id_from_margin_id(margin_id);					\
	if (vclk_id == -EINVAL)								\
		return vclk_id;								\
	ret = fvmap_percent_allowed(vclk_id | ACPM_VCLK_TYPE, input);			\
	if (ret)										\
		return ret;									\
	mutex_lock(&fvmap_lock);								\
	percent_margin_table[margin_id] = input;						\
	cal_dfs_set_volt_margin(vclk_id | ACPM_VCLK_TYPE,					\
				fvmap_percent(vclk_id | ACPM_VCLK_TYPE));			\
	mutex_unlock(&fvmap_lock);								\
												\
	return count;										\
}												\
												\
static struct kobj_attribute type##_percent =							\
__ATTR(type##_percent, 0600,									\
	show_##type##_percent, store_##type##_percent)

attr_percent(MARGIN_MIF, mif_margin);
attr_percent(MARGIN_INT, int_margin);
attr_percent(MARGIN_BIG, big_margin);
attr_percent(MARGIN_LIT, lit_margin);
attr_percent(MARGIN_G3D, g3d_margin);
attr_percent(MARGIN_INTCAM, intcam_margin);
attr_percent(MARGIN_CAM, cam_margin);
attr_percent(MARGIN_DISP, disp_margin);
attr_percent(MARGIN_CP, cp_margin);
attr_percent(MARGIN_FSYS0, fsys0_margin);
attr_percent(MARGIN_AUD, aud_margin);
attr_percent(MARGIN_IVA, iva_margin);
attr_percent(MARGIN_SCORE, score_margin);

static struct attribute *percent_margin_attrs[] = {
	&mif_margin_percent.attr,
	&int_margin_percent.attr,
	&big_margin_percent.attr,
	&lit_margin_percent.attr,
	&g3d_margin_percent.attr,
	&intcam_margin_percent.attr,
	&cam_margin_percent.attr,
	&disp_margin_percent.attr,
	&cp_margin_percent.attr,
	&fsys0_margin_percent.attr,
	&aud_margin_percent.attr,
	&iva_margin_percent.attr,
	&score_margin_percent.attr,
	NULL,
};

static const struct attribute_group percent_margin_group = {
	.attrs = percent_margin_attrs,
};

static void optimize_rate_volt_table(struct rate_volt_header *head, unsigned int num_of_lv) {
	bool changed;
	int i;

	/* optimize voltages */
	while (true) {
		changed = false;

		for (i = 1; i < num_of_lv; i++) {
			/* switch voltages if higher frequency uses less */
			if (head->table[i].volt > head->table[i-1].volt) {
				int temp_volt = head->table[i-1].volt;

				head->table[i-1].volt = head->table[i].volt;
				head->table[i].volt = temp_volt;

				changed = true;
			}
		}

		if (!changed)
			break;
	}
}

static inline ssize_t print_fvmap(char *buf, int start, int end)
{
	volatile struct fvmap_header *fvmap_header;
	struct rate_volt_header *cur;
	struct vclk *vclk;
	int size;
	int i, j;
	ssize_t len = 0;

	fvmap_header = fvmap_base;
	size = cmucal_get_list_size(ACPM_VCLK_TYPE);

	for (i = 0; i < size; i++) {
		vclk = cmucal_get_node(ACPM_VCLK_TYPE | i);
		if (vclk == NULL)
			continue;
		cur = fvmap_base + fvmap_header[i].o_ratevolt;

		pr_info("dvfs_type : %s - id : %x\n",
			vclk->name, fvmap_header[i].dvfs_type);
		pr_info("  num_of_lv      : %d\n", fvmap_header[i].num_of_lv);
		pr_info("  num_of_members : %d\n", fvmap_header[i].num_of_members);
		for (j = 0; j < fvmap_header[i].num_of_lv; j++)
			pr_info("  lv : [%7d], volt = %d uV (%d %%) \n",
				cur->table[j].rate, cur->table[j].volt,
				volt_offset_percent);

		if (buf != NULL && i >= start && i < end) {
			len += sprintf(buf + len, "dvfs_type : %s - id : %u\n",
				vclk->name, fvmap_header[i].dvfs_type);
			len += sprintf(buf + len, "  num_of_lv      : %d\n", fvmap_header[i].num_of_lv);

			for (j = 0; j < fvmap_header[i].num_of_lv; j++)
				len += sprintf(buf + len, "  rate : %7d Hz, volt : %d uV\n",
					cur->table[j].rate, cur->table[j].volt);
		}
	}

	return len;
}

ssize_t fvmap_print(char *buf, unsigned int dvfs_type)
{
	volatile struct fvmap_header *fvmap_header;
	struct rate_volt_header *cur;
	int size;
	int i, j;
	ssize_t len = 0;

	fvmap_header = fvmap_base;
	size = cmucal_get_list_size(ACPM_VCLK_TYPE);

	for (i = 0; i < size; i++) {
		if (fvmap_header[i].dvfs_type == dvfs_type) {
			cur = fvmap_base + fvmap_header[i].o_ratevolt;

			for (j = 0; j < fvmap_header[i].num_of_lv; j++)
				len += sprintf(buf + len, "%d %d\n",
					cur->table[j].rate, cur->table[j].volt);
		}
	}

	return len;
}

static void fvmap_copy_from_sram(void __iomem *map_base, void __iomem *sram_base)
{
	volatile struct fvmap_header *fvmap_header, *header;
	struct rate_volt_header *old, *new;
	struct clocks *clks;
	struct pll_header *plls;
	struct vclk *vclk;
	struct cmucal_clk *clk_node;
	unsigned int paddr_offset, fvaddr_offset;
	int size, margin;
	int i, j;

	fvmap_header = map_base;
	header = sram_base;

	size = cmucal_get_list_size(ACPM_VCLK_TYPE);

#if defined(CONFIG_SAMSUNG_VST_CAL)
	check_vst_margin();
#endif

	for (i = 0; i < size; i++) {
		/* load fvmap info */
		fvmap_header[i].dvfs_type = header[i].dvfs_type;
		fvmap_header[i].num_of_lv = header[i].num_of_lv;
		fvmap_header[i].num_of_members = header[i].num_of_members;
		fvmap_header[i].num_of_pll = header[i].num_of_pll;
		fvmap_header[i].num_of_mux = header[i].num_of_mux;
		fvmap_header[i].num_of_div = header[i].num_of_div;
		fvmap_header[i].gearratio = header[i].gearratio;
		fvmap_header[i].init_lv = header[i].init_lv;
		fvmap_header[i].num_of_gate = header[i].num_of_gate;
		fvmap_header[i].reserved[0] = header[i].reserved[0];
		fvmap_header[i].reserved[1] = header[i].reserved[1];
		fvmap_header[i].block_addr[0] = header[i].block_addr[0];
		fvmap_header[i].block_addr[1] = header[i].block_addr[1];
		fvmap_header[i].block_addr[2] = header[i].block_addr[2];
		fvmap_header[i].o_members = header[i].o_members;
		fvmap_header[i].o_ratevolt = header[i].o_ratevolt;
		fvmap_header[i].o_tables = header[i].o_tables;

		vclk = cmucal_get_node(ACPM_VCLK_TYPE | i);
		if (vclk == NULL)
			continue;

		old = sram_base + fvmap_header[i].o_ratevolt;
		new = map_base + fvmap_header[i].o_ratevolt;

		/*
		 * Unchained: never sort the RAM's voltages. Samsung leaves low
		 * dummy values in the unused 2002/2093 rows, so sorting moved the
		 * 1794 MHz voltage up to the top row and ran the RAM 25 mV too low.
		 */
		if (vclk->margin_id != MARGIN_MIF)
			optimize_rate_volt_table(old, fvmap_header[i].num_of_lv);

		check_percent_margin(old, fvmap_header[i].num_of_lv);

		margin = init_margin_table[vclk->margin_id];
		if (margin)
			cal_dfs_set_volt_margin(i | ACPM_VCLK_TYPE, margin);

		for (j = 0; j < fvmap_header[i].num_of_lv; j++) {
			new->table[j].rate = old->table[j].rate;
			new->table[j].volt = old->table[j].volt;
		}

		for (j = 0; j < fvmap_header[i].num_of_pll; j++) {
			clks = sram_base + fvmap_header[i].o_members;
			plls = sram_base + clks->addr[j];
			clk_node = cmucal_get_node(vclk->list[j]);
			if (clk_node == NULL)
				continue;
			paddr_offset = clk_node->paddr & 0xFFFF;
			fvaddr_offset = plls->addr & 0xFFFF;
			if (paddr_offset == fvaddr_offset)
				continue;

			clk_node->paddr += fvaddr_offset - paddr_offset;
			clk_node->pll_con0 += fvaddr_offset - paddr_offset;
			if (clk_node->pll_con1)
				clk_node->pll_con1 += (unsigned long long)(fvaddr_offset - paddr_offset);
		}
	}
}

/*
 * Voltage of one row, from an app or a script. xxTR's version also added and
 * removed rows: a new row has no PLL setting in the firmware, so that is gone.
 */
int fvmap_patch(unsigned int dvfs_type, unsigned int rate, unsigned int volt)
{
	struct fvmap_header *map = fvmap_base;
	int i, size = cmucal_get_list_size(ACPM_VCLK_TYPE);

	for (i = 0; i < size; i++)
		if (map[i].dvfs_type == dvfs_type && map[i].num_of_lv)
			return fvmap_write_volt(ACPM_VCLK_TYPE | i, rate, volt);

	return -EINVAL;
}

static unsigned int read_fvmap(void __iomem *map_base, unsigned int dvfs_type, int mode, unsigned int value)
{
	volatile struct fvmap_header *fvmap_header;
	struct rate_volt_header *rvh;
	int size, rest;
	int i, j;
	unsigned int ret = 0;

	fvmap_header = map_base;
	size = cmucal_get_list_size(ACPM_VCLK_TYPE);

	if (mode == READ_RATE)
		if ((rest = value % STEP_UV) != 0) 
				value += STEP_UV - rest;

	for (i = 0; i < size; i++) {
		if (fvmap_header[i].dvfs_type == dvfs_type) {
			rvh = map_base + fvmap_header[i].o_ratevolt;

			for (j = 0; j < fvmap_header[i].num_of_lv; j++) {
				if (mode == READ_VOLT && rvh->table[j].rate == value) {
					ret = rvh->table[j].volt;
					break;
				} else if (mode == READ_RATE && rvh->table[j].volt == value) {
					ret = rvh->table[j].rate;
					break;
				}
			}
		}
	}

	return ret;
}

unsigned int fvmap_read(unsigned int dvfs_type, int mode, unsigned int value)
{
	unsigned int ret;
	
	ret = read_fvmap(fvmap_base, dvfs_type, mode, value);
	if (!ret)
		ret = read_fvmap(sram_fvmap_base, dvfs_type, mode, value);

	return ret;
}
static ssize_t show_patch(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	return print_fvmap(buf, 2, 5); /* Only Print CL0/CL1/G3D to Buffer */
}

static ssize_t store_patch(struct kobject *kobj, struct kobj_attribute *attr, const char *buf, size_t count)
{
	int size = cmucal_get_list_size(ACPM_VCLK_TYPE);
	struct fvmap_header *map = fvmap_base;
	unsigned int dvfs, rate, volt;
	struct vclk *vclk;
	char text[64], name[32];
	int i, ret;

	strlcpy(text, buf, sizeof(text));
	strreplace(text, ':', ' ');
	if (sscanf(text, "%31s %u %u", name, &rate, &volt) != 3)
		return -EINVAL;

	if (kstrtouint(name, 0, &dvfs)) {
		for (i = 0; i < size; i++) {
			vclk = cmucal_get_node(ACPM_VCLK_TYPE | i);
			if (vclk && strstr(vclk->name, name))
				break;
		}
		if (i == size)
			return -EINVAL;
		dvfs = map[i].dvfs_type;
	}

	ret = fvmap_patch(dvfs, rate, volt);

	return ret ? ret : count;
}

static struct kobj_attribute patch =
__ATTR(patch, 0644, show_patch, store_patch);

static struct attribute *fvmap_attrs[] = {
	&patch.attr,
	NULL,
};

static const struct attribute_group fvmap_group = {
	.attrs = fvmap_attrs,
};

/* unchained_gpu_steps=0 on the command line: only Samsung's own GPU speeds */
static bool gpu_steps = true;

static int __init get_gpu_steps(char *s)
{
	return kstrtobool(s, &gpu_steps);
}
early_param("unchained_gpu_steps", get_gpu_steps);

int fvmap_init(void __iomem *sram_base)
{
	void __iomem *map_base;
	struct kobject *kobj;
	int ret;

	map_base = kzalloc(FVMAP_SIZE, GFP_KERNEL);

	fvmap_base = map_base;
	sram_fvmap_base = sram_base;
	pr_info("%s:fvmap initialize %pK\n", __func__, sram_base);
	fvmap_copy_from_sram(fvmap_base, sram_base);

	ret = gpu_steps ? fvmap_extend(ACPM_DVFS_G3D, gpu_extra, ARRAY_SIZE(gpu_extra)) : 0;
	if (ret)
		pr_err("unchained: no extra GPU speeds (%d)\n", ret);
	fvmap_keep_stock();

	print_fvmap(NULL, 0, 0);

	kobj = kobject_create_and_add("fvmap", power_kobj);
	if (!kobj)
		pr_err("Fail to create fvmap kboject\n");

	if (sysfs_create_group(kobj, &fvmap_group))
		pr_err("Fail to create fvmap group\n");

	/* percent margin for each doamin at runtime */
	kobj = kobject_create_and_add("percent_margin", power_kobj);
	if (!kobj)
		pr_err("Fail to create percent_margin kboject\n");

	if (sysfs_create_group(kobj, &percent_margin_group))
		pr_err("Fail to create percent_margin group\n");

	return 0;
}
