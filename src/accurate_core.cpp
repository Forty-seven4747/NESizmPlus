// Cycle-stepped 6502, dot-stepped PPU, frame accurate APU.

#include "accurate_core.h"

// ---------------------------------------------------------------- state

static unsigned char ram[0x800];
static unsigned long long cycles;

static unsigned char A, X, Y, S, P;
static unsigned short PC;
static unsigned char cpu_open_bus;
static unsigned char ext_bus;
static bool nmi_pending;
static bool nmi_prev;
static bool jammed;
static unsigned char smp[16];
static int smp_n;
static unsigned char cycle_smp;
static unsigned char branch_poll;
static bool branch_inst;

static bool frame_done;
static long long last_dma_cycle = -100;

// inputs
static unsigned char pad_state[2];
static unsigned char pad_idx[2];
static unsigned char pad_strobe;

// ppu
static const int PPU_DOTS_PER_LINE = 341;
static const int PPU_SCANLINES = 262;
static const int PPU_VBLANK_LINE = 241;
static const int PPU_PRERENDER_LINE = 261;
static const unsigned long long PPU_WARMUP_DOTS = 29658ULL * 3ULL;
static const unsigned long long PPU_LATCH_TTL = 3221591ULL;
static const int PPU_DATA_SM_START = 5;
static const int PPU_DATA_SM_ALE = 2;
static const int PPU_ADDR_WRITE_DELAY = 3;
static const int PPU_MASK_WRITE_DELAY = 3;

enum { EVAL_COPY = 0, EVAL_OVERFLOW = 1, EVAL_IDLE = 2 };
enum { OP_NT = 0, OP_AT = 1, OP_BGLO = 2, OP_BGHI = 3, OP_SPNT = 4, OP_SPLO = 5, OP_SPHI = 6 };

static unsigned long long p_dots;
static unsigned long long p_reset_dot;
static unsigned long long p_frame;
static unsigned long long p_frame_seen;
static int p_sl;
static int p_dot;

static unsigned char p_ctrl, p_mask, p_status, p_oam_addr;
static unsigned short p_v, p_t;
static unsigned char p_x;
static bool p_w;
static unsigned char p_read_buf;
static unsigned char p_latch;
static unsigned long long p_latch_ref[8];
static unsigned char p_bus_latch;
static unsigned char p_ale_latch;
static int p_data_sm;
static unsigned short p_data_sm_addr;
static unsigned short p_v_pending;
static int p_v_delay;
static unsigned char p_oam[256];
static unsigned char p_sec_oam[32];
static unsigned char p_palette[32];
static unsigned char p_nt_latch, p_at_latch, p_bg_lo_latch, p_bg_hi_latch;
static unsigned short p_bg_lo_shift, p_bg_hi_shift, p_at_lo_shift, p_at_hi_shift;
static int p_eval_phase;
static unsigned char p_eval_n, p_eval_m, p_eval_sec, p_eval_found, p_eval_base, p_eval_latch;
static bool p_sprite_zero_next;
static unsigned char p_eval_copy_left;
static bool p_eval_wrote;
static unsigned char p_spr_lo[8], p_spr_hi[8], p_spr_attr[8], p_spr_x[8];
static unsigned char p_spr_halted, p_spr_count, p_sec_addr;
static int p_corrupt_row;
static bool p_sprite_zero_on;
static unsigned char p_sp_y_latch, p_sp_tile_latch, p_sp_attr_latch;
static bool p_sprite0_pending;
static unsigned char p_mask_pending;
static int p_mask_delay;
static bool p_suppress_set, p_suppress_nmi;
static bool p_rendered_last;
static unsigned char p_line_buf[256];


// apu
static unsigned char apu_reg[0x18];
static unsigned char ch_len[4];
static unsigned char ch_halt[4];
static unsigned char ch_enable[4];
static unsigned char fc_mode;
static bool fc_inhibit;
static unsigned int fc_counter;
static bool fc_irq_flag;
static int fc_reset_delay;
static bool fc_reset_clock;
static bool fc_clear_pending;

static bool dmc_irq_flag;
static int dmc_timer;
static int dmc_bits_left;
static unsigned char dmc_shift;
static int dmc_output;
static unsigned char dmc_buf;
static bool dmc_buf_full;
static bool dmc_silence;
static unsigned short dmc_addr;
static int dmc_bytes;

// dma
static bool oam_req;
static bool oam_active;
static bool oam_need_get;
static int oam_idx;
static unsigned char oam_byte;
static unsigned char oam_dma_page;
enum { DMC_NONE = 0, DMC_LOAD = 1, DMC_RELOAD = 2, DMC_ABORT = 3 };
static int dmc_kind;
static long long dmc_ready;
static bool dmc_halted;
static int dmc_noop;
static bool dmc_enabled;
static long long dmc_enable_at;
static long long dmc_last_fetch_at;
static long long dmc_stopped_at;
static const long long DMC_NO_STOP = -(1LL << 50);

static const unsigned char len_tbl[32] = {
	10,254,20,2,40,4,80,6,160,8,60,10,14,12,26,14,
	12,16,24,18,48,20,96,22,192,24,72,26,16,28,32,30
};
static const unsigned short dmc_period[16] = {
	428,380,340,320,286,254,226,214,190,160,142,128,106,84,72,54
};

// ---------------------------------------------------------------- forward declarations

static void p_tick();
static void sample_nmi();
static void apu_cycle();
static unsigned char ppu_reg_read(unsigned int r);
static void ppu_reg_write(unsigned int r, unsigned char v);
static void p_reset();

// ---------------------------------------------------------------- helpers

static void set_nz(unsigned char v) {
	P = (P & ~0x82) | (v ? 0 : 0x02) | (v & 0x80);
}

static bool irq_level();
static unsigned char irq_type_now() {
	if (nmi_pending) return 1;
	if (irq_level() && !(P & 0x04)) return 2;
	return 0;
}

static void sample_nmi() {
	bool now = (p_status & 0x80) != 0 && (p_ctrl & 0x80) != 0 && !p_suppress_nmi;
	if (now && !nmi_prev) {
		nmi_pending = true;
	}
	nmi_prev = now;
}

// ---------------------------------------------------------------- bus

static unsigned char apu_status_read();
static void apu_reg_write_internal(unsigned int r, unsigned char v);
static void apu_quarter();
static void apu_half();
static void dmc_fetch_complete(unsigned char v, bool conflict);
static void dmc_try_schedule(int kind);
static void dmc_schedule_abort();

static bool apu_reg_active(unsigned short core_addr) {
	return (core_addr & 0xFFE0) == 0x4000;
}

static unsigned char controller_bits(int p) {
	unsigned char bit;
	if (pad_strobe) {
		pad_state[p] = acc_pad_state(p);
		bit = (unsigned char)(pad_state[p] & 1);
	} else if (pad_idx[p] < 8) {
		bit = (unsigned char)((pad_state[p] >> pad_idx[p]) & 1);
		pad_idx[p]++;
	} else {
		bit = 1;
	}
	return bit;
}

static unsigned char bus_read(unsigned short addr) {
	if (addr < 0x2000) {
		unsigned char v = ram[addr & 0x7FF];
		cpu_open_bus = v;
		ext_bus = v;
		return v;
	}
	if (addr < 0x4000) {
		unsigned char v = ppu_reg_read(addr & 7);
		cpu_open_bus = v;
		ext_bus = v;
		return v;
	}
	if (addr < 0x4018) {
		if (addr == 0x4015) {
			unsigned char v = apu_status_read();
			cpu_open_bus = v;
			return v;
		}
		if (addr == 0x4016 || addr == 0x4017) {
			int p = addr - 0x4016;
			unsigned char v = (unsigned char)((ext_bus & 0xE0) | controller_bits(p));
			cpu_open_bus = v;
			ext_bus = v;
			return v;
		}
		cpu_open_bus = ext_bus;
		return ext_bus;
	}
	if (addr < 0x4020) {
		cpu_open_bus = ext_bus;
		return ext_bus;
	}
	{
		unsigned char driven = 0;
		unsigned char v = acc_cart_read(addr, &driven);
		if (driven) {
			cpu_open_bus = v;
			ext_bus = v;
			return v;
		}
		cpu_open_bus = ext_bus;
		return ext_bus;
	}
}

static void bus_write(unsigned short addr, unsigned char v) {
	cpu_open_bus = v;
	ext_bus = v;
	if (addr < 0x2000) {
		ram[addr & 0x7FF] = v;
		return;
	}
	if (addr < 0x4000) {
		ppu_reg_write(addr & 7, v);
		return;
	}
	if (addr < 0x4018) {
		if (addr == 0x4014) {
			oam_dma_page = v;
			oam_req = true;
			return;
		}
		if (addr == 0x4016) {
			pad_strobe = v & 1;
			return;
		}
		apu_reg_write_internal(addr - 0x4000, v);
		return;
	}
	if (addr < 0x4020) {
		return;
	}
	acc_cart_write(addr, v);
}

static void ppu_advance(int n) {
	for (int i = 0; i < n; i++) p_tick();
}

static void strobe_tick() {
	if ((cycles & 1) == 0 && pad_strobe) {
		pad_state[0] = acc_pad_state(0);
		pad_state[1] = acc_pad_state(1);
		pad_idx[0] = 0;
		pad_idx[1] = 0;
	}
}

static unsigned char raw_read_cycle(unsigned short addr) {
	strobe_tick();
	ppu_advance(2);
	unsigned char v = bus_read(addr);
	ppu_advance(1);
	sample_nmi();
	cycle_smp = irq_type_now();
	apu_cycle();
	cycles++;
	return v;
}

static void raw_write_cycle(unsigned short addr, unsigned char v) {
	strobe_tick();
	ppu_advance(2);
	bus_write(addr, v);
	ppu_advance(1);
	sample_nmi();
	cycle_smp = irq_type_now();
	apu_cycle();
	cycles++;
}

static unsigned char dma_ext_read(unsigned short daddr) {
	if (daddr < 0x2000) {
		unsigned char v = ram[daddr & 0x7FF];
		ext_bus = v;
		return v;
	}
	if (daddr < 0x4000) {
		unsigned char sav = cpu_open_bus;
		unsigned char v = bus_read(daddr);
		cpu_open_bus = sav;
		ext_bus = v;
		return v;
	}
	if (daddr < 0x4020) return ext_bus;
	{
		unsigned char sav = cpu_open_bus;
		unsigned char v = bus_read(daddr);
		cpu_open_bus = sav;
		ext_bus = v;
		return v;
	}
}

static unsigned char dma_get_cycle(unsigned short daddr, unsigned short core_addr, unsigned char* mem_out, bool is_oam) {
	strobe_tick();
	ppu_advance(2);
	unsigned char memv = dma_ext_read(daddr);
	ppu_advance(1);
	unsigned char busv = memv;
	if (apu_reg_active(core_addr)) {
		unsigned int r = daddr & 0x1F;
		if (r == 0x15) {
			if (is_oam) {
				cpu_open_bus = memv;
				unsigned char st = apu_status_read();
				busv = (unsigned char)((memv & 0x20) | (st & 0xDF));
				cpu_open_bus = st;
				ext_bus = busv;
			} else {
				unsigned char sav = cpu_open_bus;
				(void)apu_status_read();
				cpu_open_bus = sav;
				busv = memv;
				ext_bus = memv;
			}
		} else if (r == 0x16 || r == 0x17) {
			unsigned char bit = controller_bits((int)(r - 0x16));
			busv = (unsigned char)((memv & 0xE0) | (bit & 0x1F));
			ext_bus = busv;
		}
	}
	apu_cycle();
	cycles++;
	sample_nmi();
	if (mem_out) *mem_out = busv;
	return busv;
}

static unsigned char cyc_read(unsigned short addr) {
	for (;;) {
		long long C = (long long)cycles;
		bool g = (C & 1) != 0;
		if (oam_active) {
			bool dmc_get_now = false;
			if (dmc_kind == DMC_LOAD || dmc_kind == DMC_RELOAD) {
				if (!dmc_halted) {
					if (C >= dmc_ready) {
						dmc_halted = true;
						dmc_noop = 1;
					}
				} else if (dmc_noop > 0) {
					dmc_noop--;
				} else if (g) {
					dmc_get_now = true;
				} else {
					/* alignment no-op overlaps the OAM cycle */
				}
			}
			if (dmc_get_now) {
				unsigned char memv = 0;
				(void)dma_get_cycle(dmc_addr, addr, &memv, false);
				dmc_kind = DMC_NONE;
				dmc_halted = false;
				dmc_fetch_complete(memv, true);
			} else if (oam_need_get) {
				if (g) {
					unsigned short sa = (unsigned short)(((unsigned int)oam_dma_page << 8) | (unsigned int)oam_idx);
					unsigned char memv = 0;
					(void)dma_get_cycle(sa, addr, &memv, true);
					oam_byte = memv;
					oam_need_get = false;
				} else {
					(void)raw_read_cycle(addr);
				}
			} else {
				if (!g) {
					raw_write_cycle(0x2004, oam_byte);
					oam_idx++;
					if (oam_idx >= 256) {
						oam_active = false;
					} else {
						oam_need_get = true;
					}
				} else {
					(void)raw_read_cycle(addr);
				}
			}
			last_dma_cycle = (long long)cycles - 1;
			continue;
		}
		if (oam_req) {
			(void)raw_read_cycle(addr);
			oam_req = false;
			oam_active = true;
			oam_need_get = true;
			oam_idx = 0;
			if ((dmc_kind == DMC_LOAD || dmc_kind == DMC_RELOAD) && !dmc_halted && C >= dmc_ready) {
				dmc_halted = true;
				dmc_noop = 1;
			}
			last_dma_cycle = (long long)cycles - 1;
			continue;
		}
		if (dmc_kind == DMC_ABORT && C >= dmc_ready) {
			dmc_kind = DMC_NONE;
			(void)raw_read_cycle(addr);
			last_dma_cycle = (long long)cycles - 1;
			continue;
		}
		if ((dmc_kind == DMC_LOAD || dmc_kind == DMC_RELOAD) && C >= dmc_ready) {
			if (!dmc_halted) {
				(void)raw_read_cycle(addr);
				dmc_halted = true;
				dmc_noop = 1;
				last_dma_cycle = (long long)cycles - 1;
				continue;
			}
			if (dmc_noop > 0) {
				(void)raw_read_cycle(addr);
				dmc_noop--;
				last_dma_cycle = (long long)cycles - 1;
				continue;
			}
			if (!g) {
				(void)raw_read_cycle(addr);
				last_dma_cycle = (long long)cycles - 1;
				continue;
			}
			unsigned char memv = 0;
			(void)dma_get_cycle(dmc_addr, addr, &memv, false);
			dmc_kind = DMC_NONE;
			dmc_halted = false;
			dmc_fetch_complete(memv, true);
			last_dma_cycle = (long long)cycles - 1;
			continue;
		}
		unsigned char rv = raw_read_cycle(addr);
		if (smp_n < 16) smp[smp_n++] = cycle_smp;
		return rv;
	}
}

static void cyc_write(unsigned short addr, unsigned char v) {
	if (dmc_kind == DMC_ABORT && (long long)cycles >= dmc_ready) dmc_kind = DMC_NONE;
	raw_write_cycle(addr, v);
	if (smp_n < 16) smp[smp_n++] = cycle_smp;
}

// ---------------------------------------------------------------- ppu

static void pal_sync() {
	acc_palette_sync();
}

static unsigned char reverse8(unsigned char b) {
	b = (unsigned char)(((b & 0xF0) >> 4) | ((b & 0x0F) << 4));
	b = (unsigned char)(((b & 0xCC) >> 2) | ((b & 0x33) << 2));
	b = (unsigned char)(((b & 0xAA) >> 1) | ((b & 0x55) << 1));
	return b;
}

static bool p_rendering_enabled() {
	return (p_mask & 0x18) != 0;
}

static bool p_render_line() {
	return p_sl < 240 || p_sl == PPU_PRERENDER_LINE;
}

static int p_sprite_height() {
	return (p_ctrl & 0x20) ? 16 : 8;
}

static bool p_warm() {
	return p_dots - p_reset_dot >= PPU_WARMUP_DOTS;
}

static unsigned char p_bus_read(unsigned short addr) {
	unsigned short a = (unsigned short)(addr & 0x2FFF);
	unsigned char v = acc_ppu_mem_read(a);
	p_bus_latch = v;
	return v;
}

static void p_bus_write(unsigned short addr, unsigned char v) {
	unsigned short a = (unsigned short)(addr & 0x2FFF);
	acc_ppu_mem_write(a, v);
	p_bus_latch = v;
}

static int p_palette_index(unsigned short addr) {
	unsigned int a = addr & 0x1F;
	if ((a & 0x13) == 0x10) a &= 0x0F;
	return (int)a;
}

static unsigned char p_palette_read(unsigned short addr) {
	return (unsigned char)(p_palette[p_palette_index(addr)] & 0x3F);
}

static void p_palette_write(unsigned short addr, unsigned char v) {
	p_palette[p_palette_index(addr)] = (unsigned char)(v & 0x3F);
}

unsigned char acc_palette_entry(int index) {
	int i = index & 31;
	if ((i & 0x13) == 0x10) i &= 0x0F;
	unsigned char v = (unsigned char)(p_palette[i] & 0x3F);
	if (p_mask & 1) v &= 0x30;
	return v;
}

unsigned char acc_ram_peek(unsigned short a) {
	return ram[a & 0x7FF];
}

static unsigned char p_open_bus() {
	for (int i = 0; i < 8; i++) {
		if (p_dots - p_latch_ref[i] > PPU_LATCH_TTL) p_latch &= (unsigned char)~(1 << i);
	}
	return p_latch;
}

static void p_latch_refresh(unsigned char value, unsigned char mask) {
	p_latch = (unsigned char)((p_latch & ~mask) | (value & mask));
	for (int i = 0; i < 8; i++) {
		if (mask & (1 << i)) p_latch_ref[i] = p_dots;
	}
}

static void p_increment_coarse_x() {
	if ((p_v & 0x001F) == 31) {
		p_v &= (unsigned short)~0x001F;
		p_v ^= 0x0400;
	} else {
		p_v++;
	}
}

static void p_increment_y() {
	if ((p_v & 0x7000) != 0x7000) {
		p_v += 0x1000;
	} else {
		p_v &= (unsigned short)~0x7000;
		int y = (p_v & 0x03E0) >> 5;
		if (y == 29) {
			y = 0;
			p_v ^= 0x0800;
		} else if (y == 31) {
			y = 0;
		} else {
			y++;
		}
		p_v = (unsigned short)((p_v & ~0x03E0) | (y << 5));
	}
}

static void p_copy_horizontal() {
	p_v = (unsigned short)((p_v & ~0x041F) | (p_t & 0x041F));
}

static void p_copy_vertical() {
	p_v = (unsigned short)((p_v & ~0x7BE0) | (p_t & 0x7BE0));
}

static unsigned short p_pattern_addr(bool high) {
	unsigned short base = (p_ctrl & 0x10) ? 0x1000 : 0x0000;
	unsigned short fine_y = (unsigned short)((p_v >> 12) & 7);
	return (unsigned short)(base | ((unsigned short)p_nt_latch << 4) | fine_y | (high ? 8 : 0));
}

static unsigned short p_sprite_pattern_addr(bool high) {
	int height = p_sprite_height();
	int row = ((unsigned char)(p_sl - (int)p_sp_y_latch)) & (height - 1);
	if (p_sp_attr_latch & 0x80) row = (height - 1) - row;
	int plane = high ? 8 : 0;
	if (height == 16) {
		int bank = (p_sp_tile_latch & 1) << 12;
		int index = p_sp_tile_latch & 0xFE;
		if (row >= 8) {
			index++;
			row -= 8;
		}
		return (unsigned short)(bank | (index << 4) | row | plane);
	}
	int bank = (p_ctrl & 0x08) ? 0x1000 : 0x0000;
	return (unsigned short)(bank | ((int)p_sp_tile_latch << 4) | row | plane);
}

static void p_ale(unsigned short addr) {
	p_ale_latch = (unsigned char)(addr & 0xFF);
}

static unsigned char p_read_dot(unsigned short addr) {
	unsigned short full = (unsigned short)((addr & 0x3F00) | p_ale_latch);
	return p_bus_read(full);
}

static bool p_cadence_op(int dot, int* phase, int* op, int* slot) {
	*slot = 0;
	if (dot == 0) {
		*phase = 0;
		*op = OP_BGHI;
		return true;
	}
	if ((dot >= 1 && dot <= 256) || (dot >= 321 && dot <= 336)) {
		switch (dot & 7) {
		case 1: *phase = 0; *op = OP_NT; break;
		case 2: *phase = 1; *op = OP_NT; break;
		case 3: *phase = 0; *op = OP_AT; break;
		case 4: *phase = 1; *op = OP_AT; break;
		case 5: *phase = 0; *op = OP_BGLO; break;
		case 6: *phase = 1; *op = OP_BGLO; break;
		case 7: *phase = 0; *op = OP_BGHI; break;
		default: *phase = 1; *op = OP_BGHI; break;
		}
		return true;
	}
	if (dot >= 257 && dot <= 320) {
		*slot = (dot - 257) / 8;
		switch ((dot - 257) & 7) {
		case 0: *phase = 0; *op = OP_SPNT; break;
		case 1: *phase = 1; *op = OP_SPNT; break;
		case 2: *phase = 0; *op = OP_SPNT; break;
		case 3: *phase = 1; *op = OP_SPNT; break;
		case 4: *phase = 0; *op = OP_SPLO; break;
		case 5: *phase = 1; *op = OP_SPLO; break;
		case 6: *phase = 0; *op = OP_SPHI; break;
		default: *phase = 1; *op = OP_SPHI; break;
		}
		return true;
	}
	if (dot == 337 || dot == 339) {
		*phase = 0;
		*op = OP_NT;
		return true;
	}
	if (dot == 338 || dot == 340) {
		*phase = 1;
		*op = OP_NT;
		return true;
	}
	return false;
}

static unsigned short p_cadence_addr(int op) {
	switch (op) {
	case OP_NT:
	case OP_SPNT:
		return (unsigned short)(0x2000 | (p_v & 0x0FFF));
	case OP_AT:
		return (unsigned short)(0x23C0 | (p_v & 0x0C00) | ((p_v >> 4) & 0x38) | ((p_v >> 2) & 0x07));
	case OP_BGLO:
		return p_pattern_addr(false);
	case OP_BGHI:
		return p_pattern_addr(true);
	case OP_SPLO:
		return p_sprite_pattern_addr(false);
	default:
		return p_sprite_pattern_addr(true);
	}
}

static void p_cadence_store(int op, int slot, unsigned char byte) {
	switch (op) {
	case OP_NT:
	case OP_SPNT:
		p_nt_latch = byte;
		break;
	case OP_AT: {
		int shift = ((p_v >> 4) & 4) | (p_v & 2);
		p_at_latch = (unsigned char)((byte >> shift) & 3);
		break;
	}
	case OP_BGLO:
		p_bg_lo_latch = byte;
		break;
	case OP_BGHI:
		p_bg_hi_latch = byte;
		break;
	case OP_SPLO:
		if (p_sp_attr_latch & 0x40) byte = reverse8(byte);
		p_spr_lo[slot] = byte;
		break;
	default:
		if (p_sp_attr_latch & 0x40) byte = reverse8(byte);
		p_spr_hi[slot] = byte;
		break;
	}
}

static void p_increment_data_address() {
	if (p_rendering_enabled() && p_render_line()) {
		p_increment_coarse_x();
		p_increment_y();
	} else {
		int step = (p_ctrl & 4) ? 32 : 1;
		p_v = (unsigned short)((p_v + step) & 0x7FFF);
	}
}

static void p_memory_dot(bool has_cad, int cphase, int cop, int cslot) {
	int sm = 0;
	if (p_data_sm > 0) {
		p_data_sm--;
		if (p_data_sm == PPU_DATA_SM_ALE) sm = 1;
		else if (p_data_sm == 0) sm = 2;
	}
	if (!has_cad) {
		if (sm == 1) {
			p_ale(p_data_sm_addr);
		} else if (sm == 2) {
			p_read_buf = p_read_dot(p_data_sm_addr);
		}
	} else {
		unsigned short addr = p_cadence_addr(cop);
		if (cphase == 0) {
			if (sm == 0 || sm == 1) {
				p_ale(addr);
			} else {
				unsigned char b = p_read_dot(addr);
				p_read_buf = b;
				p_ale_latch = b;
			}
		} else {
			if (sm == 0) {
				unsigned char b = p_read_dot(addr);
				p_cadence_store(cop, cslot, b);
			} else if (sm == 1) {
				unsigned char b = p_read_dot(addr);
				p_cadence_store(cop, cslot, b);
				p_ale(p_data_sm_addr);
			} else {
				unsigned char b = p_read_dot(addr);
				p_cadence_store(cop, cslot, b);
				p_read_buf = b;
			}
		}
	}
	if (sm == 2) p_increment_data_address();
}

static void p_shift_background() {
	p_bg_lo_shift = (unsigned short)(p_bg_lo_shift << 1);
	p_bg_hi_shift = (unsigned short)((p_bg_hi_shift << 1) | 1);
	p_at_lo_shift = (unsigned short)(p_at_lo_shift << 1);
	p_at_hi_shift = (unsigned short)(p_at_hi_shift << 1);
}

static void p_reload_shifters() {
	p_bg_lo_shift = (unsigned short)((p_bg_lo_shift & 0xFF00) | p_bg_lo_latch);
	p_bg_hi_shift = (unsigned short)((p_bg_hi_shift & 0xFF00) | p_bg_hi_latch);
	p_at_lo_shift = (unsigned short)((p_at_lo_shift & 0xFF00) | ((p_at_latch & 1) ? 0x00FF : 0));
	p_at_hi_shift = (unsigned short)((p_at_hi_shift & 0xFF00) | ((p_at_latch & 2) ? 0x00FF : 0));
}

static bool p_sprite_in_range(unsigned char y, int scanline) {
	int delta = (scanline - (int)y) & 0xFFFF;
	return delta < p_sprite_height();
}

static int p_eval_oam_index() {
	return (int)((unsigned char)(p_eval_base + (unsigned char)(p_eval_n * 4) + p_eval_m));
}

static void p_enter_eval_idle() {
	p_eval_phase = EVAL_IDLE;
	p_eval_m = 0;
}

static void p_advance_eval_pointer() {
	p_eval_m = (unsigned char)(p_eval_m + 1);
	if (p_eval_m == 4) {
		p_eval_m = 0;
		p_eval_n = (unsigned char)((p_eval_n + 1) & 63);
	}
}

static void p_eval_copy(int scanline) {
	unsigned char latch = p_eval_latch;
	if (p_eval_found < 8) p_sec_oam[p_eval_sec & 31] = latch;
	if (p_eval_m == 0) {
		if (p_sprite_in_range(latch, scanline)) {
			if (p_eval_n == 0) p_sprite_zero_next = true;
			p_eval_m = 1;
			p_eval_sec = (unsigned char)(p_eval_sec + 1);
		} else {
			p_eval_n = (unsigned char)(p_eval_n + 1);
			if (p_eval_n == 64) {
				p_eval_n = 0;
				p_enter_eval_idle();
			}
		}
		return;
	}
	p_eval_sec = (unsigned char)(p_eval_sec + 1);
	p_eval_m = (unsigned char)(p_eval_m + 1);
	if (p_eval_m == 4) {
		p_eval_m = 0;
		p_eval_found = (unsigned char)(p_eval_found + 1);
		p_eval_n = (unsigned char)(p_eval_n + 1);
		if (p_eval_n == 64) {
			p_eval_n = 0;
			p_enter_eval_idle();
		} else if (p_eval_found == 8) {
			p_eval_phase = EVAL_OVERFLOW;
		}
	}
}

static void p_eval_overflow(int scanline) {
	if (p_eval_copy_left > 0) {
		p_eval_copy_left--;
		p_advance_eval_pointer();
		if (p_eval_copy_left == 0) p_enter_eval_idle();
		return;
	}
	if (p_sprite_in_range(p_eval_latch, scanline)) {
		p_status |= 0x20;
		p_eval_copy_left = 3;
		p_advance_eval_pointer();
		return;
	}
	p_eval_n = (unsigned char)(p_eval_n + 1);
	p_eval_m = (unsigned char)((p_eval_m + 1) & 3);
	if (p_eval_n == 64) {
		p_eval_n = 0;
		p_enter_eval_idle();
	}
}

static void p_secondary_clear_dot(int dot) {
	if ((dot & 1) == 0) p_sec_oam[dot / 2 - 1] = 0xFF;
	if (dot == 64) {
		p_eval_phase = EVAL_COPY;
		p_eval_n = 0;
		p_eval_m = 0;
		p_eval_sec = 0;
		p_eval_found = 0;
		p_eval_base = p_oam_addr;
		p_sprite_zero_next = false;
	}
}

static void p_sprite_eval_dot(int dot, int scanline) {
	if (dot & 1) {
		p_eval_latch = p_oam[p_eval_oam_index()];
		return;
	}
	p_eval_wrote = (p_eval_phase == EVAL_COPY);
	if (p_eval_phase == EVAL_COPY) p_eval_copy(scanline);
	else if (p_eval_phase == EVAL_OVERFLOW) p_eval_overflow(scanline);
	else p_eval_n = (unsigned char)((p_eval_n + 1) & 63);
}

static unsigned char p_secondary_addr(int dot) {
	if (dot >= 1 && dot <= 64) return (unsigned char)((dot - 1) / 2);
	if (dot >= 65 && dot <= 256) return (unsigned char)((p_eval_sec + 3) & 0x1C);
	if (dot >= 257 && dot <= 320) {
		int slot = (dot - 257) / 8;
		int byte = (dot - 257) % 8;
		if (byte > 3) byte = 3;
		return (unsigned char)((slot * 4 + byte) & 31);
	}
	return 0;
}

static void p_write_oam(unsigned char addr, unsigned char value) {
	if ((addr & 3) == 2) value &= 0xE3;
	p_oam[addr] = value;
}

static void p_write_oam_data(unsigned char value) {
	if (p_rendering_enabled() && p_render_line()) {
		p_oam_addr = (unsigned char)((p_oam_addr + 4) & 0xFC);
		return;
	}
	p_write_oam(p_oam_addr, value);
	p_oam_addr = (unsigned char)(p_oam_addr + 1);
}

static void p_corrupt_oam() {
	if (p_corrupt_row < 0) return;
	int row = p_corrupt_row;
	p_corrupt_row = -1;
	int dst = (row & 31) * 8;
	int src = p_oam_addr & 0xF8;
	if (dst == src) return;
	for (int i = 0; i < 8; i++) {
		unsigned char byte = p_oam[(src + i) & 0xFF];
		p_write_oam((unsigned char)((dst + i) & 0xFF), byte);
	}
	p_sec_oam[row & 31] = p_sec_oam[0];
}

static int p_oam_read_bus() {
	if (!p_rendering_enabled() || !p_render_line()) return -1;
	int dot = (p_dot == 0) ? (PPU_DOTS_PER_LINE - 1) : (p_dot - 1);
	if (dot >= 1 && dot <= 64) return 0xFF;
	if (dot >= 65 && dot <= 256) {
		if ((dot & 1) || p_eval_wrote) return p_eval_latch;
		return p_sec_oam[p_eval_sec & 31];
	}
	if (dot >= 257 && dot <= 320) {
		int slot = (dot - 257) / 8;
		int byte = (dot - 257) % 8;
		if (byte > 3) byte = 3;
		return p_sec_oam[(slot * 4 + byte) & 31];
	}
	return p_sec_oam[0];
}

static void p_sprite_fetch_dot(int dot) {
	int slot = (dot - 257) / 8;
	int base = slot * 4;
	switch ((dot - 257) & 7) {
	case 0: p_sp_y_latch = p_sec_oam[base]; break;
	case 1: p_sp_tile_latch = p_sec_oam[base + 1]; break;
	case 2: p_sp_attr_latch = p_sec_oam[base + 2]; p_spr_attr[slot] = p_sp_attr_latch; break;
	case 3: p_spr_x[slot] = p_sec_oam[base + 3]; break;
	default: break;
	}
}

static void p_sprite_output_dot(bool rendering) {
	for (int slot = 0; slot < 8; slot++) {
		if (p_spr_halted & (1 << slot)) {
			if (rendering) {
				p_spr_lo[slot] = (unsigned char)(p_spr_lo[slot] << 1);
				p_spr_hi[slot] = (unsigned char)(p_spr_hi[slot] << 1);
			}
		} else {
			p_spr_x[slot] = (unsigned char)(p_spr_x[slot] - 1);
		}
	}
}

static void p_sprite_arm() {
	for (int slot = 0; slot < 8; slot++) {
		if (p_spr_x[slot] == 0) p_spr_halted |= (unsigned char)(1 << slot);
	}
}

static unsigned char p_render_pixel(int x) {
	bool bg_visible = (p_mask & 0x08) != 0 && (x >= 8 || (p_mask & 0x02) != 0);
	unsigned char bg_pixel = 0, bg_pal = 0;
	if (bg_visible) {
		int bit = 15 - (int)p_x;
		unsigned char lo = (unsigned char)((p_bg_lo_shift >> bit) & 1);
		unsigned char hi = (unsigned char)((p_bg_hi_shift >> bit) & 1);
		unsigned char pa_lo = (unsigned char)((p_at_lo_shift >> bit) & 1);
		unsigned char pa_hi = (unsigned char)((p_at_hi_shift >> bit) & 1);
		bg_pixel = (unsigned char)((hi << 1) | lo);
		bg_pal = (unsigned char)((pa_hi << 1) | pa_lo);
	}
	bool sp_visible = (p_mask & 0x10) != 0 && (x >= 8 || (p_mask & 0x04) != 0);
	unsigned char sp_pixel = 0, sp_pal = 0;
	bool sp_behind = false, sp_is_zero = false;
	if (sp_visible) {
		for (int slot = 0; slot < (int)p_spr_count; slot++) {
			if (!(p_spr_halted & (1 << slot))) continue;
			unsigned char lo = (unsigned char)((p_spr_lo[slot] >> 7) & 1);
			unsigned char hi = (unsigned char)((p_spr_hi[slot] >> 7) & 1);
			unsigned char pixel = (unsigned char)((hi << 1) | lo);
			if (!pixel) continue;
			sp_pixel = pixel;
			sp_pal = (unsigned char)(p_spr_attr[slot] & 3);
			sp_behind = (p_spr_attr[slot] & 0x20) != 0;
			sp_is_zero = (slot == 0) && p_sprite_zero_on;
			break;
		}
	}
	if (sp_is_zero && bg_pixel && !(p_status & 0x40) && x != 255 &&
		(x >= 8 || ((p_mask & 0x02) && (p_mask & 0x04)))) {
		p_sprite0_pending = true;
	}
	if (!bg_pixel && !sp_pixel) return p_palette_read(0);
	if (!bg_pixel) return p_palette_read((unsigned short)(0x10 | (sp_pal << 2) | sp_pixel));
	if (!sp_pixel || sp_behind) return p_palette_read((unsigned short)((bg_pal << 2) | bg_pixel));
	return p_palette_read((unsigned short)(0x10 | (sp_pal << 2) | sp_pixel));
}

static void p_output_pixel(int x, int scanline) {
	(void)scanline;
	unsigned char index;
	if (p_rendering_enabled()) index = p_render_pixel(x);
	else if ((p_v & 0x3F00) == 0x3F00) index = p_palette_read(p_v);
	else index = p_palette_read(0);
	if (p_mask & 1) index &= 0x30;
	p_line_buf[x] = index;
}

static void p_apply_status_read_race() {
	if (p_sl != PPU_VBLANK_LINE) return;
	if (p_dot == 1) {
		p_suppress_set = true;
		p_suppress_nmi = true;
	} else if (p_dot == 2 || p_dot == 3) {
		p_suppress_nmi = true;
	}
}

static void p_start_data_fetch(unsigned short addr) {
	if (p_data_sm != 0) {
		unsigned short stale = p_data_sm_addr;
		p_read_buf = p_bus_read(stale);
		p_increment_data_address();
	}
	p_data_sm = PPU_DATA_SM_START;
	p_data_sm_addr = addr;
}

static unsigned char p_read_data() {
	unsigned short addr = (unsigned short)(p_v & 0x3FFF);
	if (addr >= 0x3F00) {
		unsigned char entry = p_palette_read(addr);
		if (p_mask & 1) entry &= 0x30;
		unsigned char value = (unsigned char)((p_open_bus() & 0xC0) | entry);
		p_start_data_fetch((unsigned short)(addr & 0x2FFF));
		p_latch_refresh(value, 0x3F);
		return value;
	}
	unsigned char value = p_read_buf;
	p_start_data_fetch(addr);
	p_latch_refresh(value, 0xFF);
	return value;
}

static void p_write_data(unsigned char value) {
	unsigned short addr = (unsigned short)(p_v & 0x3FFF);
	if (addr >= 0x3F00) {
		p_palette_write(addr, value);
		pal_sync();
	} else {
		p_bus_write(addr, value);
	}
	p_increment_data_address();
}

static unsigned char p_read_register(int index) {
	switch (index & 7) {
	case 2: {
		unsigned char status = p_status;
		if (p_sl == PPU_PRERENDER_LINE && p_dot == 1) status &= (unsigned char)~0x60;
		unsigned char value = (unsigned char)((status & 0xE0) | (p_open_bus() & 0x1F));
		p_status &= (unsigned char)~0x80;
		p_w = false;
		p_apply_status_read_race();
		p_latch_refresh(value, 0xE0);
		return value;
	}
	case 4: {
		int ob = p_oam_read_bus();
		unsigned char value = (ob >= 0) ? (unsigned char)ob : p_oam[p_oam_addr];
		p_latch_refresh(value, 0xFF);
		return value;
	}
	case 7:
		return p_read_data();
	default:
		return p_open_bus();
	}
}

static void p_write_register(int index, unsigned char value) {
	p_latch_refresh(value, 0xFF);
	switch (index & 7) {
	case 0:
		if (p_warm()) {
			p_ctrl = value;
			p_t = (unsigned short)((p_t & 0xF3FF) | (((unsigned short)value & 3) << 10));
			acc_ctrl_written(value);
		}
		break;
	case 1:
		if (p_warm()) {
			p_mask_pending = value;
			p_mask_delay = PPU_MASK_WRITE_DELAY;
			acc_mask_written(value);
		}
		break;
	case 2:
		break;
	case 3:
		p_oam_addr = value;
		break;
	case 4:
		p_write_oam_data(value);
		break;
	case 5:
		if (p_warm()) {
			if (p_w) {
				p_t = (unsigned short)((p_t & 0x8FFF) | (((unsigned short)value & 7) << 12));
				p_t = (unsigned short)((p_t & 0xFC1F) | (((unsigned short)value & 0xF8) << 2));
			} else {
				p_t = (unsigned short)((p_t & 0xFFE0) | ((unsigned short)value >> 3));
				p_x = (unsigned char)(value & 7);
			}
			p_w = !p_w;
		}
		break;
	case 6:
		if (p_warm()) {
			if (p_w) {
				p_t = (unsigned short)((p_t & 0xFF00) | value);
				p_v_pending = p_t;
				p_v_delay = PPU_ADDR_WRITE_DELAY;
			} else {
				p_t = (unsigned short)((p_t & 0x00FF) | (((unsigned short)value & 0x3F) << 8));
			}
			p_w = !p_w;
		}
		break;
	default:
		p_write_data(value);
		break;
	}
}

static unsigned char ppu_reg_read(unsigned int r) {
	return p_read_register((int)(r & 7));
}

static void ppu_reg_write(unsigned int r, unsigned char v) {
	p_write_register((int)(r & 7), v);
}

static void p_render_dot(int scanline, int dot, bool visible, bool pre_render) {
	if ((dot >= 2 && dot <= 257) || (dot >= 322 && dot <= 337)) p_shift_background();
	if ((dot & 7) == 1 && ((dot >= 9 && dot <= 257) || dot == 329 || dot == 337) && p_rendered_last) {
		p_reload_shifters();
	}
	int cphase = 0, cop = 0, cslot = 0;
	bool has = p_cadence_op(dot, &cphase, &cop, &cslot);
	p_memory_dot(has, cphase, cop, cslot);
	if ((dot & 7) == 0 && ((dot >= 8 && dot <= 256) || dot == 328 || dot == 336)) p_increment_coarse_x();
	if (dot == 256) p_increment_y();
	if (dot == 257) p_copy_horizontal();
	if (pre_render && dot >= 280 && dot <= 304) p_copy_vertical();
	p_sec_addr = p_secondary_addr(dot);
	if (dot == 339) p_spr_halted = 0;
	if (dot >= 1 && dot <= 64) {
		p_secondary_clear_dot(dot);
	} else if (visible && dot >= 65 && dot <= 256) {
		p_sprite_eval_dot(dot, scanline);
	}
	if (dot == 257) {
		p_spr_count = p_eval_found;
		p_sprite_zero_on = p_sprite_zero_next;
	}
	if (dot >= 257 && dot <= 320) {
		p_oam_addr = 0;
		p_sprite_fetch_dot(dot);
	}
}

static void p_advance_position(bool pre_render, bool rendering) {
	p_dot++;
	if (pre_render && p_dot == PPU_DOTS_PER_LINE - 1 && rendering && (p_frame & 1)) {
		p_dot = 0;
		p_sl = 0;
		p_frame++;
		return;
	}
	if (p_dot >= PPU_DOTS_PER_LINE) {
		p_dot = 0;
		p_sl++;
		if (p_sl >= PPU_SCANLINES) {
			p_sl = 0;
			p_frame++;
		}
	}
}

static void p_tick() {
	if (p_mask_delay > 0) {
		p_mask_delay--;
		if (p_mask_delay == 0) {
			bool was = p_rendering_enabled();
			p_mask = p_mask_pending;
			if (was && !p_rendering_enabled() && p_render_line()) p_corrupt_row = p_sec_addr;
		}
	}
	if (p_v_delay > 0) {
		p_v_delay--;
		if (p_v_delay == 0) p_v = p_v_pending;
	}
	int scanline = p_sl;
	int dot = p_dot;
	bool rendering = p_rendering_enabled();
	bool visible = scanline < 240;
	bool pre_render = scanline == PPU_PRERENDER_LINE;
	if (p_sprite0_pending) {
		p_status |= 0x40;
		p_sprite0_pending = false;
	}
	if (scanline == PPU_VBLANK_LINE && dot == 0) p_suppress_nmi = false;
	if (scanline == PPU_VBLANK_LINE && dot == 1) {
		if (p_suppress_set) p_suppress_set = false;
		else p_status |= 0x80;
	}
	if (pre_render && dot == 1) {
		p_status &= (unsigned char)~0xE0;
		p_suppress_nmi = false;
		p_suppress_set = false;
	}
	if (pre_render && dot == 0 && rendering && p_corrupt_row < 0) p_corrupt_row = 0;
	if (rendering && (visible || pre_render)) p_corrupt_oam();
	if (rendering && (visible || pre_render)) p_render_dot(scanline, dot, visible, pre_render);
	else p_memory_dot(false, 0, 0, 0);
	if (visible && dot >= 1 && dot <= 256) p_sprite_arm();
	if (visible && dot >= 1 && dot <= 256) p_output_pixel(dot - 1, scanline);
	if (visible && dot >= 1 && dot <= 256) p_sprite_output_dot(rendering);
	if (visible && dot == 256) acc_present_line(scanline, p_line_buf);
	if (visible && dot == 260) acc_scanline_clock(scanline);
	p_rendered_last = rendering && (visible || pre_render);
	p_advance_position(pre_render, rendering);
	p_dots++;
	if (p_frame != p_frame_seen) {
		p_frame_seen = p_frame;
		frame_done = true;
	}
}

static void p_reset() {
	p_dots = 0;
	p_reset_dot = 0;
	p_frame = 0;
	p_frame_seen = 0;
	p_sl = 0;
	p_dot = 0;
	p_ctrl = p_mask = p_status = p_oam_addr = 0;
	p_v = p_t = 0;
	p_x = 0;
	p_w = false;
	p_read_buf = 0;
	p_latch = 0;
	for (int i = 0; i < 8; i++) p_latch_ref[i] = 0;
	p_bus_latch = 0;
	p_ale_latch = 0;
	p_data_sm = 0;
	p_data_sm_addr = 0;
	p_v_pending = 0;
	p_v_delay = 0;
	for (int i = 0; i < 256; i++) p_oam[i] = 0;
	for (int i = 0; i < 32; i++) {
		p_sec_oam[i] = 0xFF;
		p_palette[i] = 0;
	}
	p_nt_latch = p_at_latch = p_bg_lo_latch = p_bg_hi_latch = 0;
	p_bg_lo_shift = p_bg_hi_shift = p_at_lo_shift = p_at_hi_shift = 0;
	p_eval_phase = EVAL_COPY;
	p_eval_n = p_eval_m = p_eval_sec = p_eval_found = p_eval_base = p_eval_latch = 0;
	p_sprite_zero_next = false;
	p_eval_copy_left = 0;
	p_eval_wrote = false;
	for (int i = 0; i < 8; i++) {
		p_spr_lo[i] = p_spr_hi[i] = p_spr_attr[i] = p_spr_x[i] = 0;
	}
	p_spr_halted = 0;
	p_spr_count = 0;
	p_sec_addr = 0;
	p_corrupt_row = -1;
	p_sprite_zero_on = false;
	p_sp_y_latch = p_sp_tile_latch = p_sp_attr_latch = 0;
	p_sprite0_pending = false;
	p_mask_pending = 0;
	p_mask_delay = 0;
	p_suppress_set = false;
	p_suppress_nmi = false;
	p_rendered_last = false;
	for (int i = 0; i < 256; i++) p_line_buf[i] = 0;
}

// ---------------------------------------------------------------- apu

static bool dmc_loop_flag() { return (apu_reg[0x10] & 0x40) != 0; }
static bool dmc_irq_enable() { return (apu_reg[0x10] & 0x80) != 0; }

static void dmc_restart() {
	dmc_addr = (unsigned short)(0xC000 | ((unsigned int)(apu_reg[0x12] & 0xFF) << 6));
	dmc_bytes = (apu_reg[0x13] << 4) + 1;
}

static void dmc_try_schedule(int kind) {
	if (dmc_kind != DMC_NONE) return;
	if (dmc_buf_full) return;
	long long now = (long long)cycles;
	bool has_bytes = (dmc_bytes > 0) || (dmc_stopped_at != DMC_NO_STOP && now < dmc_stopped_at);
	if (!has_bytes) return;
	long long nb;
	if (kind == DMC_LOAD) {
		nb = now + 3;
		if ((nb & 1) == 0) nb++;
	} else {
		nb = now + 1;
		if (nb & 1) nb++;
	}
	long long lb = dmc_last_fetch_at + 3;
	if (lb > nb) {
		nb = lb;
		if (kind == DMC_LOAD) {
			if ((nb & 1) == 0) nb++;
		} else {
			if (nb & 1) nb++;
		}
	}
	if (dmc_enable_at > nb) nb = dmc_enable_at;
	dmc_kind = kind;
	dmc_ready = nb;
	dmc_halted = false;
	dmc_noop = 0;
}

static void dmc_schedule_abort() {
	if (dmc_kind != DMC_NONE) return;
	if (dmc_bytes != 0) return;
	if (dmc_stopped_at == DMC_NO_STOP) return;
	long long now = (long long)cycles;
	if (now < dmc_stopped_at) return;
	if (now - dmc_stopped_at > 2) return;
	dmc_kind = DMC_ABORT;
	dmc_ready = now + 2;
	dmc_halted = false;
	dmc_noop = 0;
}

static void dmc_fetch_complete(unsigned char v, bool conflict) {
	(void)conflict;
	dmc_last_fetch_at = (long long)cycles;
	dmc_buf = v;
	dmc_buf_full = true;
	if (dmc_addr == 0xFFFF) dmc_addr = 0x8000; else dmc_addr++;
	if (dmc_bytes == 0) return;
	dmc_bytes--;
	if (dmc_bytes == 0) {
		if (dmc_loop_flag()) {
			dmc_restart();
		} else {
			dmc_stopped_at = (long long)cycles - 1;
			if (dmc_irq_enable()) dmc_irq_flag = true;
		}
	}
}

static bool apu_irq_level() {
	return (fc_irq_flag && !fc_inhibit) || dmc_irq_flag;
}

static void apu_length_clock() {
	for (int i = 0; i < 4; i++) if (!ch_halt[i] && ch_len[i]) ch_len[i]--;
}

static void apu_quarter() {
	acc_audio_frame(0);
}

static void apu_half() {
	apu_length_clock();
	acc_audio_frame(1);
}

static void apu_cycle() {
	if (fc_clear_pending && (cycles & 1) == 0) {
		fc_irq_flag = false;
		fc_clear_pending = false;
	}
	if (fc_reset_delay > 0) {
		fc_reset_delay--;
		if (fc_reset_delay == 0 && fc_reset_clock) {
			fc_reset_clock = false;
			apu_quarter();
			apu_half();
		}
	} else {
		fc_counter++;
		if (fc_mode == 0) {
			if (fc_counter == 7457) {
				apu_quarter();
			} else if (fc_counter == 14913) {
				apu_quarter();
				apu_half();
			} else if (fc_counter == 22371) {
				apu_quarter();
			} else if (fc_counter == 29828) {
				fc_irq_flag = true;
			} else if (fc_counter == 29829) {
				fc_irq_flag = true;
				apu_quarter();
				apu_half();
			} else if (fc_counter == 29830) {
				if (fc_inhibit) fc_irq_flag = false;
				else fc_irq_flag = true;
				fc_counter = 0;
			}
		} else {
			if (fc_counter == 7457) {
				apu_quarter();
			} else if (fc_counter == 14913) {
				apu_quarter();
				apu_half();
			} else if (fc_counter == 22371) {
				apu_quarter();
			} else if (fc_counter == 29829) {
				apu_quarter();
			} else if (fc_counter == 37281) {
				apu_quarter();
				apu_half();
				fc_counter = 0;
			}
		}
	}
	// dmc
	dmc_timer--;
	if (dmc_timer <= 0) {
		dmc_timer = dmc_period[apu_reg[0x10] & 0x0F];
		if (!dmc_silence) {
			if (dmc_shift & 1) {
				if (dmc_output <= 125) dmc_output += 2;
			} else if (dmc_output >= 2) {
				dmc_output -= 2;
			}
		}
		dmc_shift >>= 1;
		if (dmc_bits_left > 0) dmc_bits_left--;
		if (dmc_bits_left == 0) {
			dmc_bits_left = 8;
			if (dmc_buf_full) {
				dmc_shift = dmc_buf;
				dmc_buf_full = false;
				dmc_silence = false;
			} else {
				dmc_silence = true;
			}
			dmc_try_schedule(DMC_RELOAD);
			dmc_schedule_abort();
		}
	}
}

static unsigned char apu_status_read() {
	unsigned char v = (unsigned char)((cpu_open_bus & 0x20)
		| (ch_len[0] ? 1 : 0) | (ch_len[1] ? 2 : 0) | (ch_len[2] ? 4 : 0) | (ch_len[3] ? 8 : 0)
		| (dmc_bytes > 0 ? 0x10 : 0) | (fc_irq_flag ? 0x40 : 0) | (dmc_irq_flag ? 0x80 : 0));
	fc_clear_pending = true;
	return v;
}

static void apu_reg_write_internal(unsigned int r, unsigned char v) {
	if (r < 0x18) apu_reg[r] = v;
	switch (r) {
	case 0x00:
	case 0x04:
		ch_halt[(r >> 2) & 1] = (v & 0x20) ? 1 : 0;
		break;
	case 0x08:
		ch_halt[2] = (v & 0x80) ? 1 : 0;
		break;
	case 0x0C:
		ch_halt[3] = (v & 0x20) ? 1 : 0;
		break;
	case 0x03:
	case 0x07:
	case 0x0B:
	case 0x0F: {
		int ch = (r <= 0x03) ? 0 : (r <= 0x07) ? 1 : (r <= 0x0B) ? 2 : 3;
		if (ch_enable[ch]) {
			ch_len[ch] = len_tbl[(v >> 3) & 0x1F];
		}
		break;
	}
	case 0x10:
		if (!dmc_irq_enable()) dmc_irq_flag = false;
		break;
	case 0x11:
		break;
	case 0x13:
		break;
	case 0x15:
		dmc_irq_flag = false;
		ch_enable[0] = (v & 1) ? 1 : 0;
		ch_enable[1] = (v & 2) ? 1 : 0;
		ch_enable[2] = (v & 4) ? 1 : 0;
		ch_enable[3] = (v & 8) ? 1 : 0;
		if (!ch_enable[0]) ch_len[0] = 0;
		if (!ch_enable[1]) ch_len[1] = 0;
		if (!ch_enable[2]) ch_len[2] = 0;
		if (!ch_enable[3]) ch_len[3] = 0;
		if (v & 0x10) {
			if (!dmc_enabled || dmc_bytes == 0) {
				dmc_enabled = true;
				dmc_enable_at = (long long)cycles + 3;
				dmc_restart();
			}
			dmc_try_schedule(DMC_LOAD);
		} else {
			dmc_enabled = false;
			dmc_bytes = 0;
			dmc_irq_flag = false;
			dmc_stopped_at = (long long)cycles - 1;
		}
		break;
	case 0x17:
		if (fc_reset_delay == 1 && fc_reset_clock) {
			apu_quarter();
			apu_half();
		}
		fc_mode = (v & 0x80) ? 1 : 0;
		fc_inhibit = (v & 0x40) != 0;
		if (fc_inhibit) fc_irq_flag = false;
		fc_reset_delay = ((cycles & 1) == 0) ? 3 : 4;
		fc_reset_clock = (v & 0x80) != 0;
		fc_counter = 0;
		break;
	default:
		break;
	}
	if (r < 0x16 || r == 0x17) {
		acc_audio_write((unsigned char)r, v);
	}
}

// ---------------------------------------------------------------- cpu

enum {
	OP_ADC, OP_AND, OP_ASL, OP_BCC, OP_BCS, OP_BEQ, OP_BIT, OP_BMI, OP_BNE, OP_BPL, OP_BRK,
	OP_BVC, OP_BVS, OP_CLC, OP_CLD, OP_CLI, OP_CLV, OP_CMP, OP_CPX, OP_CPY, OP_DEC, OP_DEX,
	OP_DEY, OP_EOR, OP_INC, OP_INX, OP_INY, OP_JMP, OP_JSR, OP_LDA, OP_LDX, OP_LDY, OP_LSR,
	OP_NOP, OP_ORA, OP_PHA, OP_PHP, OP_PLA, OP_PLP, OP_ROL, OP_ROR, OP_RTI, OP_RTS, OP_SBC,
	OP_SEC, OP_SED, OP_SEI, OP_STA, OP_STX, OP_STY, OP_TAX, OP_TAY, OP_TSX, OP_TXA, OP_TXS,
	OP_TYA, OP_ALR, OP_ANC, OP_ANE, OP_ARR, OP_AXS, OP_DCP, OP_ISC, OP_JAM, OP_LAS, OP_LAX,
	OP_LXA, OP_RLA, OP_RRA, OP_SAX, OP_SHA, OP_SHX, OP_SHY, OP_SLO, OP_SRE, OP_TAS
};

enum {
	M_IMP, M_ACC, M_IMM, M_ZP, M_ZPX, M_ZPY, M_ABS, M_ABSX, M_ABSY, M_INDX, M_INDY, M_IND, M_REL
};

static unsigned char op_tab[256];
static unsigned char mode_tab[256];
static bool tables_ready;

#define T(code, o, m) case (code): op_tab[code] = (o); mode_tab[code] = (m); break;

static void build_tables() {
	if (tables_ready) return;
	tables_ready = true;
	for (int i = 0; i < 256; i++) {
		op_tab[i] = OP_JAM;
		mode_tab[i] = M_IMP;
	}
	{
		const int l[] = {
			// ADC
			0x69, OP_ADC, M_IMM, 0x65, OP_ADC, M_ZP, 0x75, OP_ADC, M_ZPX, 0x6D, OP_ADC, M_ABS,
			0x7D, OP_ADC, M_ABSX, 0x79, OP_ADC, M_ABSY, 0x61, OP_ADC, M_INDX, 0x71, OP_ADC, M_INDY,
			// AND
			0x29, OP_AND, M_IMM, 0x25, OP_AND, M_ZP, 0x35, OP_AND, M_ZPX, 0x2D, OP_AND, M_ABS,
			0x3D, OP_AND, M_ABSX, 0x39, OP_AND, M_ABSY, 0x21, OP_AND, M_INDX, 0x31, OP_AND, M_INDY,
			// ASL
			0x0A, OP_ASL, M_ACC, 0x06, OP_ASL, M_ZP, 0x16, OP_ASL, M_ZPX, 0x0E, OP_ASL, M_ABS, 0x1E, OP_ASL, M_ABSX,
			// branches
			0x90, OP_BCC, M_REL, 0xB0, OP_BCS, M_REL, 0xF0, OP_BEQ, M_REL, 0x30, OP_BMI, M_REL, 0xD0, OP_BNE, M_REL,
			0x10, OP_BPL, M_REL, 0x50, OP_BVC, M_REL, 0x70, OP_BVS, M_REL,
			// BIT
			0x24, OP_BIT, M_ZP, 0x2C, OP_BIT, M_ABS,
			0x00, OP_BRK, M_IMP, 0x18, OP_CLC, M_IMP, 0xD8, OP_CLD, M_IMP, 0x58, OP_CLI, M_IMP, 0xB8, OP_CLV, M_IMP,
			// CMP
			0xC9, OP_CMP, M_IMM, 0xC5, OP_CMP, M_ZP, 0xD5, OP_CMP, M_ZPX, 0xCD, OP_CMP, M_ABS,
			0xDD, OP_CMP, M_ABSX, 0xD9, OP_CMP, M_ABSY, 0xC1, OP_CMP, M_INDX, 0xD1, OP_CMP, M_INDY,
			// CPX / CPY
			0xE0, OP_CPX, M_IMM, 0xE4, OP_CPX, M_ZP, 0xEC, OP_CPX, M_ABS,
			0xC0, OP_CPY, M_IMM, 0xC4, OP_CPY, M_ZP, 0xCC, OP_CPY, M_ABS,
			// DEC
			0xC6, OP_DEC, M_ZP, 0xD6, OP_DEC, M_ZPX, 0xCE, OP_DEC, M_ABS, 0xDE, OP_DEC, M_ABSX,
			0xCA, OP_DEX, M_IMP, 0x88, OP_DEY, M_IMP,
			// EOR
			0x49, OP_EOR, M_IMM, 0x45, OP_EOR, M_ZP, 0x55, OP_EOR, M_ZPX, 0x4D, OP_EOR, M_ABS,
			0x5D, OP_EOR, M_ABSX, 0x59, OP_EOR, M_ABSY, 0x41, OP_EOR, M_INDX, 0x51, OP_EOR, M_INDY,
			// INC
			0xE6, OP_INC, M_ZP, 0xF6, OP_INC, M_ZPX, 0xEE, OP_INC, M_ABS, 0xFE, OP_INC, M_ABSX,
			0xE8, OP_INX, M_IMP, 0xC8, OP_INY, M_IMP,
			0x4C, OP_JMP, M_ABS, 0x6C, OP_JMP, M_IND, 0x20, OP_JSR, M_ABS,
			// LDA
			0xA9, OP_LDA, M_IMM, 0xA5, OP_LDA, M_ZP, 0xB5, OP_LDA, M_ZPX, 0xAD, OP_LDA, M_ABS,
			0xBD, OP_LDA, M_ABSX, 0xB9, OP_LDA, M_ABSY, 0xA1, OP_LDA, M_INDX, 0xB1, OP_LDA, M_INDY,
			// LDX / LDY
			0xA2, OP_LDX, M_IMM, 0xA6, OP_LDX, M_ZP, 0xB6, OP_LDX, M_ZPY, 0xAE, OP_LDX, M_ABS, 0xBE, OP_LDX, M_ABSY,
			0xA0, OP_LDY, M_IMM, 0xA4, OP_LDY, M_ZP, 0xB4, OP_LDY, M_ZPX, 0xAC, OP_LDY, M_ABS, 0xBC, OP_LDY, M_ABSX,
			// LSR
			0x4A, OP_LSR, M_ACC, 0x46, OP_LSR, M_ZP, 0x56, OP_LSR, M_ZPX, 0x4E, OP_LSR, M_ABS, 0x5E, OP_LSR, M_ABSX,
			// NOP
			0xEA, OP_NOP, M_IMP, 0x1A, OP_NOP, M_IMP, 0x3A, OP_NOP, M_IMP, 0x5A, OP_NOP, M_IMP, 0x7A, OP_NOP, M_IMP,
			0xDA, OP_NOP, M_IMP, 0xFA, OP_NOP, M_IMP,
			0x80, OP_NOP, M_IMM, 0x82, OP_NOP, M_IMM, 0x89, OP_NOP, M_IMM, 0xC2, OP_NOP, M_IMM, 0xE2, OP_NOP, M_IMM,
			0x04, OP_NOP, M_ZP, 0x44, OP_NOP, M_ZP, 0x64, OP_NOP, M_ZP,
			0x14, OP_NOP, M_ZPX, 0x34, OP_NOP, M_ZPX, 0x54, OP_NOP, M_ZPX, 0x74, OP_NOP, M_ZPX, 0xD4, OP_NOP, M_ZPX, 0xF4, OP_NOP, M_ZPX,
			0x0C, OP_NOP, M_ABS,
			0x1C, OP_NOP, M_ABSX, 0x3C, OP_NOP, M_ABSX, 0x5C, OP_NOP, M_ABSX, 0x7C, OP_NOP, M_ABSX, 0xDC, OP_NOP, M_ABSX, 0xFC, OP_NOP, M_ABSX,
			// ORA
			0x09, OP_ORA, M_IMM, 0x05, OP_ORA, M_ZP, 0x15, OP_ORA, M_ZPX, 0x0D, OP_ORA, M_ABS,
			0x1D, OP_ORA, M_ABSX, 0x19, OP_ORA, M_ABSY, 0x01, OP_ORA, M_INDX, 0x11, OP_ORA, M_INDY,
			// stack
			0x48, OP_PHA, M_IMP, 0x08, OP_PHP, M_IMP, 0x68, OP_PLA, M_IMP, 0x28, OP_PLP, M_IMP,
			// ROL
			0x2A, OP_ROL, M_ACC, 0x26, OP_ROL, M_ZP, 0x36, OP_ROL, M_ZPX, 0x2E, OP_ROL, M_ABS, 0x3E, OP_ROL, M_ABSX,
			// ROR
			0x6A, OP_ROR, M_ACC, 0x66, OP_ROR, M_ZP, 0x76, OP_ROR, M_ZPX, 0x6E, OP_ROR, M_ABS, 0x7E, OP_ROR, M_ABSX,
			0x40, OP_RTI, M_IMP, 0x60, OP_RTS, M_IMP,
			// SBC
			0xE9, OP_SBC, M_IMM, 0xE5, OP_SBC, M_ZP, 0xF5, OP_SBC, M_ZPX, 0xED, OP_SBC, M_ABS,
			0xFD, OP_SBC, M_ABSX, 0xF9, OP_SBC, M_ABSY, 0xE1, OP_SBC, M_INDX, 0xF1, OP_SBC, M_INDY,
			0xEB, OP_SBC, M_IMM,
			0x38, OP_SEC, M_IMP, 0xF8, OP_SED, M_IMP, 0x78, OP_SEI, M_IMP,
			// STA
			0x85, OP_STA, M_ZP, 0x95, OP_STA, M_ZPX, 0x8D, OP_STA, M_ABS, 0x9D, OP_STA, M_ABSX,
			0x99, OP_STA, M_ABSY, 0x81, OP_STA, M_INDX, 0x91, OP_STA, M_INDY,
			// STX / STY
			0x86, OP_STX, M_ZP, 0x96, OP_STX, M_ZPY, 0x8E, OP_STX, M_ABS,
			0x84, OP_STY, M_ZP, 0x94, OP_STY, M_ZPX, 0x8C, OP_STY, M_ABS,
			// transfers
			0xAA, OP_TAX, M_IMP, 0xA8, OP_TAY, M_IMP, 0xBA, OP_TSX, M_IMP, 0x8A, OP_TXA, M_IMP,
			0x9A, OP_TXS, M_IMP, 0x98, OP_TYA, M_IMP,
			// SLO
			0x03, OP_SLO, M_INDX, 0x07, OP_SLO, M_ZP, 0x0F, OP_SLO, M_ABS, 0x13, OP_SLO, M_INDY,
			0x17, OP_SLO, M_ZPX, 0x1B, OP_SLO, M_ABSY, 0x1F, OP_SLO, M_ABSX,
			// RLA
			0x23, OP_RLA, M_INDX, 0x27, OP_RLA, M_ZP, 0x2F, OP_RLA, M_ABS, 0x33, OP_RLA, M_INDY,
			0x37, OP_RLA, M_ZPX, 0x3B, OP_RLA, M_ABSY, 0x3F, OP_RLA, M_ABSX,
			// SRE
			0x43, OP_SRE, M_INDX, 0x47, OP_SRE, M_ZP, 0x4F, OP_SRE, M_ABS, 0x53, OP_SRE, M_INDY,
			0x57, OP_SRE, M_ZPX, 0x5B, OP_SRE, M_ABSY, 0x5F, OP_SRE, M_ABSX,
			// RRA
			0x63, OP_RRA, M_INDX, 0x67, OP_RRA, M_ZP, 0x6F, OP_RRA, M_ABS, 0x73, OP_RRA, M_INDY,
			0x77, OP_RRA, M_ZPX, 0x7B, OP_RRA, M_ABSY, 0x7F, OP_RRA, M_ABSX,
			// SAX
			0x83, OP_SAX, M_INDX, 0x87, OP_SAX, M_ZP, 0x8F, OP_SAX, M_ABS, 0x97, OP_SAX, M_ZPY,
			// LAX
			0xA3, OP_LAX, M_INDX, 0xA7, OP_LAX, M_ZP, 0xAF, OP_LAX, M_ABS, 0xB3, OP_LAX, M_INDY,
			0xB7, OP_LAX, M_ZPY, 0xBF, OP_LAX, M_ABSY,
			// DCP
			0xC3, OP_DCP, M_INDX, 0xC7, OP_DCP, M_ZP, 0xCF, OP_DCP, M_ABS, 0xD3, OP_DCP, M_INDY,
			0xD7, OP_DCP, M_ZPX, 0xDB, OP_DCP, M_ABSY, 0xDF, OP_DCP, M_ABSX,
			// ISC
			0xE3, OP_ISC, M_INDX, 0xE7, OP_ISC, M_ZP, 0xEF, OP_ISC, M_ABS, 0xF3, OP_ISC, M_INDY,
			0xF7, OP_ISC, M_ZPX, 0xFB, OP_ISC, M_ABSY, 0xFF, OP_ISC, M_ABSX,
			// immediates
			0x0B, OP_ANC, M_IMM, 0x2B, OP_ANC, M_IMM, 0x4B, OP_ALR, M_IMM, 0x6B, OP_ARR, M_IMM,
			0xCB, OP_AXS, M_IMM, 0x8B, OP_ANE, M_IMM, 0xAB, OP_LXA, M_IMM,
			// weird stores / loads
			0xBB, OP_LAS, M_ABSY, 0x93, OP_SHA, M_INDY, 0x9F, OP_SHA, M_ABSY, 0x9E, OP_SHX, M_ABSY,
			0x9C, OP_SHY, M_ABSX, 0x9B, OP_TAS, M_ABSY,
			-1
		};
		for (int i = 0; l[i] >= 0; i += 3) {
			op_tab[l[i]] = (unsigned char)l[i + 1];
			mode_tab[l[i]] = (unsigned char)l[i + 2];
		}
	}
}

static void adc(unsigned char v) {
	unsigned int sum = (unsigned int)A + v + (P & 1);
	unsigned char flags = P & ~0x41;
	if (sum > 0xFF) flags |= 0x01;
	if ((~(A ^ v) & (A ^ sum)) & 0x80) flags |= 0x40;
	P = flags;
	A = (unsigned char)sum;
	set_nz(A);
}

static void cmp_reg(unsigned char reg, unsigned char v) {
	unsigned short d = (unsigned short)reg - v;
	P = (P & ~0x01) | (reg >= v ? 1 : 0);
	set_nz((unsigned char)d);
}

static void branch_op(unsigned char op) {
	signed char off = (signed char)cyc_read(PC++);
	bool take = false;
	switch (op) {
	case OP_BPL: take = !(P & 0x80); break;
	case OP_BMI: take = (P & 0x80) != 0; break;
	case OP_BVC: take = !(P & 0x40); break;
	case OP_BVS: take = (P & 0x40) != 0; break;
	case OP_BCC: take = !(P & 0x01); break;
	case OP_BCS: take = (P & 0x01) != 0; break;
	case OP_BNE: take = !(P & 0x02); break;
	case OP_BEQ: take = (P & 0x02) != 0; break;
	}
	bool cross = false;
	if (take) {
		cyc_read(PC);
		unsigned short target = (unsigned short)(PC + off);
		if ((target & 0xFF00) != (PC & 0xFF00)) {
			cross = true;
			cyc_read((unsigned short)((PC & 0xFF00) | (target & 0xFF)));
		}
		PC = target;
	}
	{
		unsigned char req = smp_n > 0 ? smp[0] : 0;
		if (cross && smp_n >= 3) {
			unsigned char b = smp[2];
			if (b == 1 || (b && req == 0)) req = b;
		}
		branch_poll = req;
		branch_inst = true;
	}
}

static void apply_read(unsigned char op, unsigned char v) {
	switch (op) {
	case OP_LDA: A = v; set_nz(A); break;
	case OP_LDX: X = v; set_nz(X); break;
	case OP_LDY: Y = v; set_nz(Y); break;
	case OP_ORA: A |= v; set_nz(A); break;
	case OP_AND: A &= v; set_nz(A); break;
	case OP_EOR: A ^= v; set_nz(A); break;
	case OP_ADC: adc(v); break;
	case OP_SBC: adc((unsigned char)~v); break;
	case OP_CMP: cmp_reg(A, v); break;
	case OP_CPX: cmp_reg(X, v); break;
	case OP_CPY: cmp_reg(Y, v); break;
	case OP_BIT:
		P = (P & ~0x02) | ((A & v) ? 0 : 0x02);
		P = (P & ~0xC0) | (v & 0xC0);
		break;
	case OP_LAX: A = v; X = v; set_nz(v); break;
	case OP_LAS: v = (unsigned char)(v & S); A = X = S = v; set_nz(v); break;
	case OP_ANE: A = (unsigned char)((A | 0xEE) & X & v); set_nz(A); break;
	case OP_LXA: A = X = (unsigned char)((A | 0xEE) & v); set_nz(A); break;
	case OP_ANC: A &= v; set_nz(A); P = (P & ~0x01) | ((A & 0x80) ? 1 : 0); break;
	case OP_ALR: A &= v; P = (P & ~0x01) | (A & 1); A >>= 1; set_nz(A); break;
	case OP_ARR: {
		unsigned char value = (unsigned char)(A & v);
		unsigned char result = (unsigned char)((value >> 1) | ((P & 1) << 7));
		P = (P & ~0x01) | ((result >> 6) & 1);
		if (((value >> 6) ^ (value >> 5)) & 1) P |= 0x40; else P &= ~0x40;
		A = result;
		set_nz(A);
		break;
	}
	case OP_AXS: {
		unsigned short value = (unsigned short)((A & X) - v);
		P = (P & ~0x01) | ((value & 0x100) ? 0 : 1);
		X = (unsigned char)value;
		set_nz(X);
		break;
	}
	default: break;
	}
}

static unsigned short fetch_abs() {
	unsigned short lo = cyc_read(PC++);
	unsigned short hi = cyc_read(PC++);
	return (unsigned short)(lo | (hi << 8));
}

static void read_op(unsigned char op, unsigned char mode) {
	switch (mode) {
	case M_IMM: {
		unsigned char v = cyc_read(PC++);
		apply_read(op, v);
		break;
	}
	case M_ZP: {
		unsigned char a = cyc_read(PC++);
		apply_read(op, cyc_read(a));
		break;
	}
	case M_ZPX: {
		unsigned char a = cyc_read(PC++);
		cyc_read(a);
		a = (unsigned char)(a + X);
		apply_read(op, cyc_read(a));
		break;
	}
	case M_ZPY: {
		unsigned char a = cyc_read(PC++);
		cyc_read(a);
		a = (unsigned char)(a + Y);
		apply_read(op, cyc_read(a));
		break;
	}
	case M_ABS: {
		unsigned short a = fetch_abs();
		apply_read(op, cyc_read(a));
		break;
	}
	case M_ABSX: {
		unsigned short base = fetch_abs();
		unsigned short ea = (unsigned short)(base + X);
		if ((base ^ ea) & 0x100) cyc_read((unsigned short)((base & 0xFF00) | (ea & 0xFF)));
		apply_read(op, cyc_read(ea));
		break;
	}
	case M_ABSY: {
		unsigned short base = fetch_abs();
		unsigned short ea = (unsigned short)(base + Y);
		if ((base ^ ea) & 0x100) cyc_read((unsigned short)((base & 0xFF00) | (ea & 0xFF)));
		apply_read(op, cyc_read(ea));
		break;
	}
	case M_INDX: {
		unsigned char p = cyc_read(PC++);
		cyc_read(p);
		p = (unsigned char)(p + X);
		unsigned short ea = (unsigned short)(cyc_read(p) | (cyc_read((unsigned char)(p + 1)) << 8));
		apply_read(op, cyc_read(ea));
		break;
	}
	case M_INDY: {
		unsigned char p = cyc_read(PC++);
		unsigned short base = (unsigned short)(cyc_read(p) | (cyc_read((unsigned char)(p + 1)) << 8));
		unsigned short ea = (unsigned short)(base + Y);
		if ((base ^ ea) & 0x100) cyc_read((unsigned short)((base & 0xFF00) | (ea & 0xFF)));
		apply_read(op, cyc_read(ea));
		break;
	}
	}
}

static unsigned char rmw_calc(unsigned char op, unsigned char v) {
	switch (op) {
	case OP_ASL:
		P = (P & ~0x01) | (v >> 7);
		v = (unsigned char)(v << 1);
		set_nz(v);
		return v;
	case OP_LSR:
		P = (P & ~0x01) | (v & 1);
		v >>= 1;
		set_nz(v);
		return v;
	case OP_ROL: {
		unsigned char c = P & 1;
		P = (P & ~0x01) | (v >> 7);
		v = (unsigned char)((v << 1) | c);
		set_nz(v);
		return v;
	}
	case OP_ROR: {
		unsigned char c = P & 1;
		P = (P & ~0x01) | (v & 1);
		v = (unsigned char)((v >> 1) | (c << 7));
		set_nz(v);
		return v;
	}
	case OP_INC:
		v++;
		set_nz(v);
		return v;
	case OP_DEC:
		v--;
		set_nz(v);
		return v;
	case OP_SLO:
		P = (P & ~0x01) | (v >> 7);
		v = (unsigned char)(v << 1);
		A |= v;
		set_nz(A);
		return v;
	case OP_RLA: {
		unsigned char c = P & 1;
		P = (P & ~0x01) | (v >> 7);
		v = (unsigned char)((v << 1) | c);
		A &= v;
		set_nz(A);
		return v;
	}
	case OP_SRE:
		P = (P & ~0x01) | (v & 1);
		v >>= 1;
		A ^= v;
		set_nz(A);
		return v;
	case OP_RRA: {
		unsigned char c = P & 1;
		P = (P & ~0x01) | (v & 1);
		v = (unsigned char)((v >> 1) | (c << 7));
		adc(v);
		return v;
	}
	case OP_DCP:
		v--;
		cmp_reg(A, v);
		return v;
	case OP_ISC:
		v++;
		adc((unsigned char)~v);
		return v;
	}
	return v;
}

static void rmw_at(unsigned char op, unsigned short ea) {
	unsigned char v = cyc_read(ea);
	cyc_write(ea, v);
	cyc_write(ea, rmw_calc(op, v));
}

static void rmw_op(unsigned char op, unsigned char mode) {
	switch (mode) {
	case M_ZP: {
		unsigned short a = cyc_read(PC++);
		rmw_at(op, a);
		break;
	}
	case M_ZPX: {
		unsigned short a = cyc_read(PC++);
		cyc_read((unsigned short)a);
		a = (unsigned short)((unsigned char)(a + X));
		rmw_at(op, a);
		break;
	}
	case M_ABS: {
		unsigned short a = fetch_abs();
		rmw_at(op, a);
		break;
	}
	case M_ABSX: {
		unsigned short base = fetch_abs();
		unsigned short ea = (unsigned short)(base + X);
		cyc_read((unsigned short)((base & 0xFF00) | (ea & 0xFF)));
		rmw_at(op, ea);
		break;
	}
	case M_ABSY: {
		unsigned short base = fetch_abs();
		unsigned short ea = (unsigned short)(base + Y);
		cyc_read((unsigned short)((base & 0xFF00) | (ea & 0xFF)));
		rmw_at(op, ea);
		break;
	}
	case M_INDX: {
		unsigned char p = cyc_read(PC++);
		cyc_read(p);
		p = (unsigned char)(p + X);
		unsigned short ea = (unsigned short)(cyc_read(p) | (cyc_read((unsigned char)(p + 1)) << 8));
		rmw_at(op, ea);
		break;
	}
	case M_INDY: {
		unsigned char p = cyc_read(PC++);
		unsigned short base = (unsigned short)(cyc_read(p) | (cyc_read((unsigned char)(p + 1)) << 8));
		unsigned short ea = (unsigned short)(base + Y);
		cyc_read((unsigned short)((base & 0xFF00) | (ea & 0xFF)));
		rmw_at(op, ea);
		break;
	}
	}
}

static unsigned char unstable_val(unsigned char op, unsigned short ea, unsigned char v) {
	unsigned char high = (unsigned char)((ea >> 8) + 1);
	switch (op) {
	case OP_SHA: return (unsigned char)(A & X & high);
	case OP_SHX: return (unsigned char)(X & high);
	case OP_SHY: return (unsigned char)(Y & high);
	case OP_TAS: S = (unsigned char)(A & X); return (unsigned char)(S & high);
	default: return v;
	}
}

static void store_write(unsigned char op, unsigned short ea) {
	unsigned char v;
	switch (op) {
	case OP_STA: v = A; break;
	case OP_STX: v = X; break;
	case OP_STY: v = Y; break;
	case OP_SAX: v = (unsigned char)(A & X); break;
	default: v = unstable_val(op, ea, 0); break;
	}
	cyc_write(ea, v);
}


static void unstable_store(unsigned char op, unsigned short base, unsigned char idx) {
	unsigned char h = (unsigned char)((base >> 8) + 1);
	unsigned char mask;
	switch (op) {
	case OP_SHA: mask = (unsigned char)(A & X); break;
	case OP_SHX: mask = X; break;
	case OP_SHY: mask = Y; break;
	default: mask = (unsigned char)(A & X); S = mask; break;
	}
	unsigned short ea = (unsigned short)(base + idx);
	if (((base & 0xFF) + idx) > 0xFF) {
		ea = (unsigned short)(((h & mask) << 8) | (ea & 0xFF));
	}
	unsigned char v = (last_dma_cycle == (long long)cycles - 2) ? mask : (unsigned char)(mask & h);
	cyc_write(ea, v);
}

static void store_indexed(unsigned char op, unsigned short base, unsigned char idx, bool unstable_ok) {
	if (unstable_ok && (op == OP_SHA || op == OP_SHX || op == OP_SHY || op == OP_TAS)) {
		unsigned short ea = (unsigned short)(base + idx);
		cyc_read((unsigned short)((base & 0xFF00) | (ea & 0xFF)));
		unstable_store(op, base, idx);
		return;
	}
	unsigned short ea = (unsigned short)(base + idx);
	cyc_read((unsigned short)((base & 0xFF00) | (ea & 0xFF)));
	store_write(op, ea);
}

static void store_op(unsigned char op, unsigned char mode) {
	switch (mode) {
	case M_ZP: {
		unsigned short a = cyc_read(PC++);
		store_write(op, a);
		break;
	}
	case M_ZPX: {
		unsigned short a = cyc_read(PC++);
		cyc_read(a);
		a = (unsigned short)((unsigned char)(a + X));
		store_write(op, a);
		break;
	}
	case M_ZPY: {
		unsigned short a = cyc_read(PC++);
		cyc_read(a);
		a = (unsigned short)((unsigned char)(a + Y));
		store_write(op, a);
		break;
	}
	case M_ABS: {
		unsigned short a = fetch_abs();
		store_write(op, a);
		break;
	}
	case M_ABSX: {
		unsigned short base = fetch_abs();
		store_indexed(op, base, X, true);
		break;
	}
	case M_ABSY: {
		unsigned short base = fetch_abs();
		store_indexed(op, base, Y, true);
		break;
	}
	case M_INDX: {
		unsigned char p = cyc_read(PC++);
		cyc_read(p);
		p = (unsigned char)(p + X);
		unsigned short ea = (unsigned short)(cyc_read(p) | (cyc_read((unsigned char)(p + 1)) << 8));
		store_write(op, ea);
		break;
	}
	case M_INDY: {
		unsigned char p = cyc_read(PC++);
		unsigned short base = (unsigned short)(cyc_read(p) | (cyc_read((unsigned char)(p + 1)) << 8));
		store_indexed(op, base, Y, true);
		break;
	}
	}
}


static void implied(unsigned char op, unsigned char mode) {
	cyc_read(PC);
	if (mode == M_ACC) {
		unsigned char v = A;
		switch (op) {
		case OP_ASL: P = (P & ~0x01) | (v >> 7); A = (unsigned char)(v << 1); break;
		case OP_LSR: P = (P & ~0x01) | (v & 1); A = (unsigned char)(v >> 1); break;
		case OP_ROL: { unsigned char c = P & 1; P = (P & ~0x01) | (v >> 7); A = (unsigned char)((v << 1) | c); break; }
		case OP_ROR: { unsigned char c = P & 1; P = (P & ~0x01) | (v & 1); A = (unsigned char)((v >> 1) | (c << 7)); break; }
		}
		set_nz(A);
		return;
	}
	switch (op) {
	case OP_CLC: P &= ~0x01; break;
	case OP_SEC: P |= 0x01; break;
	case OP_CLI: P &= ~0x04; break;
	case OP_SEI: P |= 0x04; break;
	case OP_CLD: P &= ~0x08; break;
	case OP_SED: P |= 0x08; break;
	case OP_CLV: P &= ~0x40; break;
	case OP_TAX: X = A; set_nz(X); break;
	case OP_TXA: A = X; set_nz(A); break;
	case OP_TAY: Y = A; set_nz(Y); break;
	case OP_TYA: A = Y; set_nz(A); break;
	case OP_TSX: X = S; set_nz(X); break;
	case OP_TXS: S = X; break;
	case OP_INX: X++; set_nz(X); break;
	case OP_DEX: X--; set_nz(X); break;
	case OP_INY: Y++; set_nz(Y); break;
	case OP_DEY: Y--; set_nz(Y); break;
	case OP_NOP: break;
	default: break;
	}
}

static void exec_inst() {
	unsigned char code = cyc_read(PC);
	PC++;
	unsigned char op = op_tab[code];
	unsigned char mode = mode_tab[code];
	if (op == OP_JAM) {
		jammed = true;
		return;
	}
	if (op == OP_BRK) {
		cyc_read(PC++);
		cyc_write((unsigned short)(0x100 | S), (unsigned char)(PC >> 8)); S--;
		cyc_write((unsigned short)(0x100 | S), (unsigned char)(PC & 0xFF)); S--;
		bool hijack = nmi_pending;
		cyc_write((unsigned short)(0x100 | S), (unsigned char)(P | 0x30)); S--;
		P |= 0x04;
		unsigned short vec = 0xFFFE;
		if (hijack) { vec = 0xFFFA; nmi_pending = false; }
		unsigned char lo = cyc_read(vec);
		unsigned char hi = cyc_read((unsigned short)(vec + 1));
		PC = (unsigned short)(lo | (hi << 8));
		smp_n = 0;
		return;
	}
	if (op == OP_JSR) {
		unsigned char lo = cyc_read(PC++);
		cyc_read((unsigned short)(0x100 | S));
		cyc_write((unsigned short)(0x100 | S), (unsigned char)(PC >> 8)); S--;
		cyc_write((unsigned short)(0x100 | S), (unsigned char)(PC & 0xFF)); S--;
		unsigned char hi = cyc_read(PC);
		PC = (unsigned short)(lo | (hi << 8));
		return;
	}
	if (op == OP_RTS) {
		cyc_read(PC);
		cyc_read((unsigned short)(0x100 | S));
		S++;
		unsigned char lo = cyc_read((unsigned short)(0x100 | S));
		S++;
		unsigned char hi = cyc_read((unsigned short)(0x100 | S));
		PC = (unsigned short)(lo | (hi << 8));
		cyc_read(PC);
		PC++;
		return;
	}
	if (op == OP_RTI) {
		cyc_read(PC);
		cyc_read((unsigned short)(0x100 | S));
		S++;
		P = (unsigned char)((cyc_read((unsigned short)(0x100 | S)) & ~0x10) | 0x20);
		S++;
		unsigned char lo = cyc_read((unsigned short)(0x100 | S));
		S++;
		unsigned char hi = cyc_read((unsigned short)(0x100 | S));
		PC = (unsigned short)(lo | (hi << 8));
		return;
	}
	if (op == OP_PHA || op == OP_PHP) {
		cyc_read(PC);
		unsigned char v = (op == OP_PHA) ? A : (unsigned char)(P | 0x30);
		cyc_write((unsigned short)(0x100 | S), v);
		S--;
		return;
	}
	if (op == OP_PLA || op == OP_PLP) {
		cyc_read(PC);
		cyc_read((unsigned short)(0x100 | S));
		S++;
		unsigned char v = cyc_read((unsigned short)(0x100 | S));
		if (op == OP_PLA) {
			A = v;
			set_nz(A);
		} else {
			P = (unsigned char)((v & ~0x10) | 0x20);
		}
		return;
	}
	if (op == OP_JMP) {
		if (mode == M_ABS) {
			unsigned short lo = cyc_read(PC++);
			unsigned short hi = cyc_read(PC);
			PC = (unsigned short)(lo | (hi << 8));
		} else {
			unsigned short p = fetch_abs();
			unsigned char lo = cyc_read(p);
			unsigned char hi = cyc_read((unsigned short)((p & 0xFF00) | ((p + 1) & 0xFF)));
			PC = (unsigned short)(lo | (hi << 8));
		}
		return;
	}
	if (mode == M_REL) {
		branch_op(op);
		return;
	}
	if (op == OP_STA || op == OP_STX || op == OP_STY || op == OP_SAX || op == OP_SHA || op == OP_SHX || op == OP_SHY || op == OP_TAS) {
		store_op(op, mode);
		return;
	}
	if (op == OP_ASL || op == OP_LSR || op == OP_ROL || op == OP_ROR || op == OP_INC || op == OP_DEC ||
		op == OP_SLO || op == OP_RLA || op == OP_SRE || op == OP_RRA || op == OP_DCP || op == OP_ISC) {
		if (mode == M_ACC) implied(op, mode);
		else rmw_op(op, mode);
		return;
	}
	if (mode == M_IMP) {
		implied(op, mode);
		return;
	}
	read_op(op, mode);
}

static bool irq_level() {
	return apu_irq_level() || acc_cart_irq();
}

static void take_interrupt(unsigned char v) {
	if (!v) return;
	if (v == 2) acc_cart_irq_ack();
	cyc_read(PC);
	cyc_read(PC);
	cyc_write((unsigned short)(0x100 | S), (unsigned char)(PC >> 8)); S--;
	cyc_write((unsigned short)(0x100 | S), (unsigned char)(PC & 0xFF)); S--;
	bool hijack = nmi_pending;
	cyc_write((unsigned short)(0x100 | S), (unsigned char)((P | 0x20) & ~0x10)); S--;
	P |= 0x04;
	unsigned short vec = hijack ? 0xFFFA : 0xFFFE;
	if (hijack) nmi_pending = false;
	unsigned char lo = cyc_read(vec);
	unsigned char hi = cyc_read((unsigned short)(vec + 1));
	PC = (unsigned short)(lo | (hi << 8));
}

// ---------------------------------------------------------------- public

void acc_reset() {
	build_tables();
	for (int i = 0; i < 0x800; i++) ram[i] = 0;
	for (int i = 0; i < 0x800; i += 8) {
		ram[i + 4] = 0xFF;
		ram[i + 5] = 0xFF;
		ram[i + 6] = 0xFF;
		ram[i + 7] = 0xFF;
	}
	cycles = 0;
	A = X = Y = 0;
	S = 0xFD;
	P = 0x24;
	jammed = false;
	smp_n = 0;
	branch_poll = 0;
	branch_inst = false;
	nmi_pending = false;
	nmi_prev = false;
	cpu_open_bus = 0;
	ext_bus = 0;
	frame_done = false;
	pad_state[0] = pad_state[1] = 0;
	pad_idx[0] = pad_idx[1] = 0;
	pad_strobe = 0;

	p_reset();

	for (int i = 0; i < 0x18; i++) apu_reg[i] = 0;
	for (int i = 0; i < 4; i++) { ch_len[i] = 0; ch_halt[i] = 0; ch_enable[i] = 0; }
	fc_mode = 0;
	fc_inhibit = false;
	fc_counter = 0;
	fc_irq_flag = false;
	fc_reset_delay = 0;
	fc_reset_clock = false;
	fc_clear_pending = false;
	dmc_irq_flag = false;
	dmc_kind = DMC_NONE;
	dmc_ready = 0;
	dmc_halted = false;
	dmc_noop = 0;
	dmc_enabled = false;
	dmc_enable_at = 0;
	dmc_last_fetch_at = DMC_NO_STOP;
	dmc_stopped_at = DMC_NO_STOP;
	dmc_timer = 0;
	dmc_bits_left = 8;
	dmc_output = 0;
	dmc_shift = 0;
	dmc_buf = 0;
	dmc_buf_full = false;
	dmc_silence = true;
	dmc_addr = 0;
	dmc_bytes = 0;
	oam_req = false;
	oam_active = false;
	oam_need_get = false;
	oam_idx = 0;
	oam_byte = 0;
	oam_dma_page = 0;

	PC = (unsigned short)(bus_read(0xFFFC) | (bus_read(0xFFFD) << 8));
	pal_sync();
}

bool acc_run_frame() {
	frame_done = false;
	while (!frame_done) {
		if (jammed) {
			cyc_read(PC);
		} else {
			smp_n = 0;
			branch_inst = false;
			branch_poll = 0;
			exec_inst();
			if (!jammed) {
				unsigned char req = 0;
				if (branch_inst) req = branch_poll;
				else if (smp_n >= 2) req = smp[smp_n - 2];
				take_interrupt(req);
			}
		}
	}
	return acc_frame_end();
}

unsigned long long acc_cpu_cycles() {
	return cycles;
}

const unsigned char* acc_oam() {
	return p_oam;
}

