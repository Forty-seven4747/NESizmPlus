// Binds the cycle-stepped core (accurate_core.cpp) to the NESizm+ machine state.

#include "platform.h"
#include "debug.h"
#include "nes.h"
#include "settings.h"
#include "frontend.h"
#include "accurate_core.h"
#include "snd/snd.h"

extern bool isDown[NES_MAX_KEYS];
extern bool shouldExit;

static bool cart_irq_pending = false;

static void bridgeClocks() {
	unsigned int now = (unsigned int)acc_cpu_cycles();
	mainCPU.clocks = now;
	mainCPU.ppuClocks = now;
}

void acc_glue_reset() {
	cart_irq_pending = false;
	mainCPU.clocks = 0;
	mainCPU.ppuClocks = 0;
	mainCPU.irqMask = 0;
	mainCPU.irqClock[0] = 0;
	mainCPU.irqClock[1] = 0;
	mainCPU.irqClock[2] = 0;
	mainCPU.irqClock[3] = 0;
}

unsigned char acc_cart_read(unsigned short addr, unsigned char* driven) {
	if (addr < 0x4020) {
		*driven = 0;
		return 0;
	}
	unsigned char* page = mainCPU._map[addr >> 8];
	if (page == 0 || page == openBus - ((addr >> 8) << 8)) {
		*driven = 0;
		return 0;
	}
	*driven = 1;
	unsigned char value = mainCPU.readNonIO(addr);
	if (nesCart.mapper == 5 && addr == 0x5204) {
		nesCart.MMC5_ReadLatch();
	}
	return value;
}

void acc_cart_write(unsigned short addr, unsigned char value) {
	if (addr < 0x4020) {
		return;
	}
	bridgeClocks();
	if (nesCart.writeSpecial) {
		nesCart.writeSpecial(addr, value);
	}
}

unsigned char acc_ppu_mem_read(unsigned short addr) {
	addr &= 0x3FFF;
	if (addr >= 0x3F00) {
		return 0;
	}
	if (addr < 0x2000 && nesCart.renderLatch && (addr & 0x03FF) >= 0x3D0) {
		nesCart.renderLatch(addr);
	}
	return *nesPPU.resolveMemoryAddress(addr, false);
}

void acc_ppu_mem_write(unsigned short addr, unsigned char value) {
	addr &= 0x3FFF;
	if (addr >= 0x3F00) {
		return;
	}
	if (addr < 0x2000 && nesCart.numCHRBanks) {
		return;
	}
	*nesPPU.resolveMemoryAddress(addr, false) = value;
}

void acc_ctrl_written(unsigned char value) {
	nesPPU.PPUCTRL = value;
	nesCart.MMC5_MonitorPPUCTRL(value);
}

void acc_mask_written(unsigned char value) {
	if (value != nesPPU.PPUMASK) {
		if ((value ^ nesPPU.PPUMASK) & (PPUMASK_EMPHRED | PPUMASK_EMPHGREEN | PPUMASK_EMPHBLUE)) {
			nesPPU.dirtyPalette = true;
		}
		nesPPU.PPUMASK = value;
		nesCart.MMC5_MonitorPPUMASK(value);
	}
}

void acc_palette_sync() {
	for (int i = 0; i < 0x20; i++) {
		nesPPU.palette[i] = acc_palette_entry(i);
	}
	nesPPU.resolveWorkingPalette();
}

void acc_present_line(int y, const unsigned char* pixels) {
	if (y < 0 || y >= 240) {
		return;
	}
	for (int i = 0; i < 0x20; i++) {
		nesPPU.palette[i] = acc_palette_entry(i);
	}
	nesPPU.resolveWorkingPalette();

	unsigned char colorSlot[64];
	memset(colorSlot, 0xFF, sizeof(colorSlot));
	for (int i = 0; i < 0x20; i++) {
		int src = (i & 3) ? i : 0;
		unsigned char c = nesPPU.palette[src] & 0x3F;
		if (colorSlot[c] == 0xFF) {
			colorSlot[c] = (unsigned char)i;
		}
	}

	unsigned char* buf = nesPPU.scanlineBuffer;
	memset(buf, 0, 256 + 32);
	for (int x = 0; x < 256; x++) {
		unsigned char s = colorSlot[pixels[x] & 0x3F];
		if (s == 0xFF) {
			s = 0;
		}
		buf[8 + x] = (unsigned char)(s << 1);
	}

	if (y >= 8 && y <= 231) {
		nesPPU.scanline = (unsigned int)(y + 1);
		nesPPU.resolveScanline(0);
	}
	condSoundUpdate();
}

void acc_scanline_clock(int y) {
	if (!nesCart.scanlineClock) {
		return;
	}
	bridgeClocks();
	nesPPU.scanline = (unsigned int)(y + 1);
	bool mmc3 = (nesCart.mapper == 64) || nes_cart::IsMmc3FamilyMapper(nesCart.mapper);
	if (mmc3) {
		memcpy(nesPPU.oam, acc_oam(), 0x100);
		nesPPU.dirtyOAM = true;
		if (nesPPU.PPUCTRL & PPUCTRL_SPRSIZE) {
			nesPPU.resolveOAMExternal();
		}
	}
	nesCart.scanlineClock();
}

bool acc_cart_irq() {
	bridgeClocks();
	if (cart_irq_pending) {
		return true;
	}
	if ((mainCPU.irqMask & 1) && (int)(mainCPU.clocks - mainCPU.irqClock[0]) >= 0) {
		if (nesCart.IRQReached()) {
			cart_irq_pending = true;
		}
	}
	return cart_irq_pending;
}

void acc_cart_irq_ack() {
	cart_irq_pending = false;
	mainCPU.ackIRQ(0);
}

void acc_audio_write(unsigned char reg, unsigned char value) {
	nesAPU.writeReg((unsigned int)reg, (uint8)value);
}

void acc_audio_frame(int half) {
	if (half) {
		nesAPU.step_half();
	} else {
		nesAPU.step_quarter();
	}
}

unsigned char acc_pad_state(int port) {
	int base = (port == 0) ? NES_P1_A : NES_P2_A;
	unsigned char v = 0;
	for (int b = 0; b < 8; b++) {
		if (isDown[base + b]) {
			v |= (unsigned char)(1 << b);
		}
	}
	return v;
}

bool acc_frame_end() {
	static bool volUpHeld = false;
	static bool volDownHeld = false;

	nesCart.FinishScreenshot();

	if (nesSettings.CheckCachedKey(NES_VOL_UP)) {
		if (!volUpHeld) {
			sndVolumeUp();
		}
		volUpHeld = true;
	} else {
		volUpHeld = false;
	}

	if (nesSettings.CheckCachedKey(NES_VOL_DOWN)) {
		if (!volDownHeld) {
			sndVolumeDown();
		}
		volDownHeld = true;
	} else {
		volDownHeld = false;
	}

	nesPPU.runFrameEnd(false);
	return !shouldExit;
}
