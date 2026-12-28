#include "mappers.h"

// Additional mapper implementations.
//
// Behaviour follows the register documentation on the NESdev wiki:
//   MMC5, INES Mapper 016 / Bandai FCG, VRC6, VRC2 and VRC4, VRC3, VRC1,
//   INES Mapper 185.
//
// Mapper state lives in nes_cart::registers[32] so the generic save state
// code stores it without mapper specific chunks:
//   slots 0..27  mapper registers (layout documented in each namespace)
//   slot 28      mapper scratch value (dot accumulator or status byte)
//   slot 30      ppuClocks stamp of the previous scanline callback
//   slot 31      mapper IRQ line held asserted
// Slots 30 and 31 are shared with nes_cart.cpp.

namespace {

const int kClockStampSlot = 30;
const int kIrqLineSlot = 31;

void allocateChrRam() {
	int bank = nesCart.cachedBankCount - 1;
	nesCart.cachedBankCount--;
	memset(nesCart.cache[bank].ptr, 0, 0x2000);
	nesPPU.chrPages[0] = nesCart.cache[bank].ptr;
	nesPPU.chrPages[1] = nesCart.cache[bank].ptr + 0x1000;
	nesCart.bDirtyChrBanks = false;
}

int wrapValue(int value, int count) {
	if (count <= 0) return 0;
	value %= count;
	return value < 0 ? value + count : value;
}

int prg8K(int bank) { return wrapValue(bank, nesCart.numPRGBanks * 2); }
int prg16K(int bank) { return wrapValue(bank, nesCart.numPRGBanks) * 2; }
int chr1K(int bank) { return wrapValue(bank, nesCart.numCHRBanks * 8); }

void setMirrorFrom2Bits(int bits) {
	switch (bits & 3) {
		case 0: nesPPU.setMirrorType(nes_mirror_type::MT_VERTICAL); break;
		case 1: nesPPU.setMirrorType(nes_mirror_type::MT_HORIZONTAL); break;
		case 2: nesPPU.setMirrorType(nes_mirror_type::MT_SINGLE); break;
		default: nesPPU.setMirrorType(nes_mirror_type::MT_SINGLE_UPPER); break;
	}
}

int cyclesSinceLastScanline() {
	uint32 stamp = nesCart.registers[kClockStampSlot];
	uint32 now = mainCPU.ppuClocks;
	int elapsed = (stamp != 0 && now > stamp) ? (int)(now - stamp) : (nesCart.isPAL ? 106 : 113);
	if (elapsed <= 0 || elapsed > 2000) elapsed = nesCart.isPAL ? 106 : 113;
	nesCart.registers[kClockStampSlot] = now;
	return elapsed;
}

void assertIrqLine() {
	nesCart.registers[kIrqLineSlot] = 1;
	mainCPU.setIRQ(0, mainCPU.clocks + 4);
}

void releaseIrqLine() {
	nesCart.registers[kIrqLineSlot] = 0;
	mainCPU.ackIRQ(0);
}

}

// ---------------------------------------------------------------------------
// MMC5 (iNES mapper 5)
//
// Register window: $5100-$5206.
// PRG banking: PRG_MODE selects 32 KB, 2x16 KB, 16+8+8 KB or 4x8 KB windows.
// A window whose bit 7 is set reads PRG ROM, otherwise one of the eight 8 KB
// PRG RAM banks. $5113 always maps PRG RAM at $6000.
// CHR banking: CHR_MODE selects 8/4/2/1 KB banks. The register index used
// depends on the selected size and the bank number is always in units of
// that size.
// Two CHR register sets exist ($5120-$5127 and $5128-$512B). With 8x16
// sprites and rendering enabled, set A supplies sprites and set B supplies
// background; otherwise set A supplies both and the last set written supplies
// PPUDATA reads. Extended attributes ($5104=1) override background CHR with
// per-tile 4 KB banks from ExRAM. $5105 selects CIRAM, ExRAM or fill-mode
// nametables, and $5200-$5202 provide a vertical split region.
// Scanline IRQ: 8-bit counter compared with $5203 while rendering is active.

namespace mmc5 {

enum Slot {
	PRG_SELECT = 0,        // $5114-$5117
	PRG_RAM_BANK = 4,      // $5113
	PRG_MODE = 5,          // $5100
	CHR_MODE = 6,          // $5101
	NT_LAYOUT = 7,         // $5105
	FILL_TILE = 8,         // $5106
	FILL_ATTR = 9,         // $5107
	CHR_B = 10,            // $5128-$512B
	CHR_A = 14,            // $5120-$5127
	IRQ_SCANLINE = 22,     // $5203
	IRQ_PERMIT = 23,       // $5204 write
	MUL_A = 24,            // $5205
	MUL_B = 25,            // $5206
	CHR_SET_IN_USE = 26,   // 0 = CHR_A, 1 = CHR_B
	CHR_UPPER = 27,        // $5130
	IRQ_STATUS = 28,       // $5204 read
	IRQ_LINE_COUNT = 29
};

const uint32 IN_FRAME = 0x40;
const uint32 PENDING = 0x80;

inline uint32& slot(int index) { return nesCart.registers[index]; }

void mapWindow8(int slotIndex, uint8 value) {
	if (value & 0x80) {
		nesCart.MapProgramBanks(slotIndex, value & 0x7F, 1);
	} else {
		nesCart.mapWRAMSlot(slotIndex, value & 7);
	}
}

void mapWindow16(int slotIndex, uint8 value) {
	if (value & 0x80) {
		nesCart.MapProgramBanks(slotIndex, value & 0x7E, 2);
	} else {
		nesCart.mapWRAMSlot(slotIndex, value & 6);
		nesCart.mapWRAMSlot(slotIndex + 1, (value & 6) + 1);
	}
}

void syncPrg() {
	const uint8 b0 = (uint8)slot(PRG_SELECT + 0);
	const uint8 b1 = (uint8)slot(PRG_SELECT + 1);
	const uint8 b2 = (uint8)slot(PRG_SELECT + 2);
	const uint8 b3 = (uint8)slot(PRG_SELECT + 3);
	switch (slot(PRG_MODE) & 3) {
		case 0:
			nesCart.MapProgramBanks(0, b3 & 0x7C, 4);
			break;
		case 1:
			mapWindow16(0, b1);
			nesCart.MapProgramBanks(2, b3 & 0x7E, 2);
			break;
		case 2:
			mapWindow16(0, b1);
			mapWindow8(2, b2);
			nesCart.MapProgramBanks(3, b3 & 0x7F, 1);
			break;
		default:
			mapWindow8(0, b0);
			mapWindow8(1, b1);
			mapWindow8(2, b2);
			nesCart.MapProgramBanks(3, b3 & 0x7F, 1);
			break;
	}
	nesCart.mapWRAMSlot(4, slot(PRG_RAM_BANK) & 7);
}

int chrBankForSet(int baseSlot, int registerCount, int ppuSlot) {
	const uint32* regs = &nesCart.registers[baseSlot];
	switch (slot(CHR_MODE) & 3) {
		case 0:
			return (int)(regs[registerCount - 1] << 3) + ppuSlot;
		case 1: {
			uint32 bank4k = (ppuSlot < 4) ? regs[3] : regs[registerCount - 1];
			return (int)(bank4k << 2) + (ppuSlot & 3);
		}
		case 2: {
			int group = ppuSlot >> 1;
			uint32 bank2k = regs[(group * 2 + 1) % registerCount];
			return (int)(bank2k << 1) + (ppuSlot & 1);
		}
		default:
			return (int)regs[ppuSlot % registerCount];
	}
}

void refreshExramMap() {
	if (nesCart.mmc5.exramMode >= 2) {
		mainCPU.setMap(0x5C, 4, nesCart.mmc5.exram);
	} else {
		mainCPU.setMapOpenBus(0x5C, 4);
	}
}

void syncChr() {
	if (!nesCart.numCHRBanks) {
		for (int i = 0; i < 8; i++) {
			nesCart.mmc5.chrA[i] = (int16)i;
			nesCart.mmc5.chrB[i] = (int16)i;
			nesCart.mmc5.chrData[i] = (int16)i;
		}
		return;
	}
	for (int i = 0; i < 8; i++) {
		nesCart.mmc5.chrA[i] = (int16)chr1K(chrBankForSet(CHR_A, 8, i));
		nesCart.mmc5.chrB[i] = (int16)chr1K(chrBankForSet(CHR_B, 4, i));
	}
	nesCart.MMC5_SyncChrSets();
}

void syncNametables() {
	uint8 map = (uint8)slot(NT_LAYOUT);
	int n0 = map & 3;
	int n1 = (map >> 2) & 3;
	int n2 = (map >> 4) & 3;
	int n3 = (map >> 6) & 3;
	if (n0 == 0 && n1 == 0 && n2 == 1 && n3 == 1) {
		nesPPU.setMirrorType(nes_mirror_type::MT_HORIZONTAL);
	} else if (n0 == 0 && n1 == 1 && n2 == 0 && n3 == 1) {
		nesPPU.setMirrorType(nes_mirror_type::MT_VERTICAL);
	} else if (n0 == n1 && n1 == n2 && n2 == n3) {
		nesPPU.setMirrorType(n0 == 1 ? nes_mirror_type::MT_SINGLE_UPPER : nes_mirror_type::MT_SINGLE);
	} else {
		nesPPU.setMirrorType(nes_mirror_type::MT_4PANE);
	}
}

void refreshReadBuffer() {
	const uint32 product = (slot(MUL_A) & 0xFF) * (slot(MUL_B) & 0xFF);
	nesCart.ioReadBuf[4] = (uint8)(slot(IRQ_STATUS) & (IN_FRAME | PENDING));
	nesCart.ioReadBuf[5] = (uint8)(product & 0xFF);
	nesCart.ioReadBuf[6] = (uint8)((product >> 8) & 0xFF);
	mainCPU.setMap(0x52, 1, nesCart.ioReadBuf);
}

void syncAll() {
	syncPrg();
	syncNametables();
	syncChr();
	refreshReadBuffer();
	refreshExramMap();
}

void onCpuWrite(unsigned int address, unsigned char value) {
	if (address >= 0x5C00 && address <= 0x5FFF) {
		uint8 mode = nesCart.mmc5.exramMode;
		if (mode != 3) {
			nesCart.mmc5.exram[address - 0x5C00] =
				(mode == 2 || nesCart.MMC5_SubstitutionsEnabled()) ? value : 0;
		}
		return;
	}
	if (address >= 0x8000) {
		if (address < 0xE000) {
			const int window = (int)((address - 0x8000) >> 13);
			if (nesCart.ramMappedSlots & (1 << window)) mainCPU.writeDirect(address, value);
		}
		return;
	}
	if (address >= 0x6000) {
		if (nesCart.ramMappedSlots & (1 << 4)) mainCPU.writeDirect(address, value);
		return;
	}
	if (address < 0x5100) return;

	switch (address) {
		case 0x5100:
			slot(PRG_MODE) = value & 3;
			syncPrg();
			break;
		case 0x5101:
			slot(CHR_MODE) = value & 3;
			syncChr();
			break;
		case 0x5104:
			nesCart.mmc5.exramMode = value & 3;
			refreshExramMap();
			break;
		case 0x5105:
			slot(NT_LAYOUT) = value;
			syncNametables();
			break;
		case 0x5106:
			slot(FILL_TILE) = value;
			break;
		case 0x5107:
			slot(FILL_ATTR) = value;
			break;
		case 0x5113:
			slot(PRG_RAM_BANK) = value & 7;
			nesCart.mapWRAMSlot(4, value & 7);
			break;
		case 0x5114:
		case 0x5115:
		case 0x5116:
		case 0x5117:
			slot(PRG_SELECT + (int)(address - 0x5114)) = value;
			syncPrg();
			break;
		case 0x5120:
		case 0x5121:
		case 0x5122:
		case 0x5123:
		case 0x5124:
		case 0x5125:
		case 0x5126:
		case 0x5127:
			slot(CHR_SET_IN_USE) = 0;
			slot(CHR_A + (int)(address & 7)) = (uint32)value | ((slot(CHR_UPPER) & 3) << 8);
			syncChr();
			break;
		case 0x5128:
		case 0x5129:
		case 0x512A:
		case 0x512B:
			slot(CHR_SET_IN_USE) = 1;
			slot(CHR_B + (int)(address & 3)) = (uint32)value | ((slot(CHR_UPPER) & 3) << 8);
			syncChr();
			break;
		case 0x5130:
			slot(CHR_UPPER) = value & 3;
			break;
		case 0x5200:
			nesCart.mmc5.splitControl = value;
			break;
		case 0x5201:
			nesCart.mmc5.splitScroll = value;
			break;
		case 0x5202:
			nesCart.mmc5.splitBank = value;
			break;
		case 0x5203:
			slot(IRQ_SCANLINE) = value;
			break;
		case 0x5204:
			slot(IRQ_PERMIT) = value & 0x80;
			mainCPU.ackIRQ(0);
			mainCPU.accessTable[2] = 0;
			break;
		case 0x5205:
			slot(MUL_A) = value;
			refreshReadBuffer();
			mainCPU.accessTable[2] = 0;
			break;
		case 0x5206:
			slot(MUL_B) = value;
			refreshReadBuffer();
			mainCPU.accessTable[2] = 0;
			break;
		default:
			break;
	}
}

void onStatusRead() {
	slot(IRQ_STATUS) &= ~PENDING;
	mainCPU.ackIRQ(0);
	nesCart.ioReadBuf[4] = (uint8)(slot(IRQ_STATUS) & (IN_FRAME | PENDING));
}

void onScanline() {
	const bool rendering = (nesPPU.PPUMASK & (PPUMASK_SHOWBG | PPUMASK_SHOWOBJ)) != 0;
	if (!rendering || nesPPU.scanline == 0 || nesPPU.scanline >= 241) {
		slot(IRQ_STATUS) &= ~(IN_FRAME | PENDING);
		slot(IRQ_LINE_COUNT) = 0;
		mainCPU.ackIRQ(0);
	} else if ((slot(IRQ_STATUS) & IN_FRAME) == 0) {
		slot(IRQ_STATUS) |= IN_FRAME;
		slot(IRQ_STATUS) &= ~PENDING;
		slot(IRQ_LINE_COUNT) = 0;
		mainCPU.ackIRQ(0);
	} else {
		slot(IRQ_LINE_COUNT)++;
		if (slot(IRQ_LINE_COUNT) == slot(IRQ_SCANLINE)) {
			slot(IRQ_STATUS) |= PENDING;
			if (slot(IRQ_PERMIT) & 0x80) mainCPU.setIRQ(0, mainCPU.clocks + 4);
		}
	}
	nesCart.ioReadBuf[4] = (uint8)(slot(IRQ_STATUS) & (IN_FRAME | PENDING));
}

void powerOn() {
	slot(PRG_MODE) = 3;
	slot(CHR_MODE) = 3;
	slot(NT_LAYOUT) = 0xFF;
	for (int i = 0; i < 4; i++) slot(PRG_SELECT + i) = 0xFF;
	for (int i = 0; i < 8; i++) slot(CHR_A + i) = 0xFF;
	for (int i = 0; i < 4; i++) slot(CHR_B + i) = 0xFF;
	slot(CHR_SET_IN_USE) = 0;
	slot(CHR_UPPER) = 0;
	slot(IRQ_SCANLINE) = 0;
	slot(IRQ_PERMIT) = 0;
	slot(IRQ_STATUS) = 0;
	slot(IRQ_LINE_COUNT) = 0;
	slot(MUL_A) = 0;
	slot(MUL_B) = 0;
	slot(PRG_RAM_BANK) = 0;
	slot(FILL_TILE) = 0;
	slot(FILL_ATTR) = 0;
	nesCart.mmc5.exramMode = 0;
	nesCart.mmc5.splitControl = 0;
	nesCart.mmc5.splitScroll = 0;
	nesCart.mmc5.splitBank = 0;
	nesCart.mmc5.ppuMask = 0;
	nesCart.mmc5.ppuCtrl = 0;
}

}

// ---------------------------------------------------------------------------
// Bandai FCG (iNES mappers 16 and 159)
//
// Ports mirrored at $6000-$FFFF with the low four address bits selecting the
// register:
//   $xxx0-$xxx7  1 KB CHR banks
//   $xxx8        16 KB PRG bank at $8000 ($C000 fixed to the last bank)
//   $xxx9        nametable arrangement (0: vertical, 1: horizontal, 2: one
//                screen lower, 3: one screen upper)
//   $xxxA        IRQ control (bit 0 enables the counter, write acknowledges)
//   $xxxB/C      IRQ counter / latch, low and high byte
//   $xxxD        serial EEPROM port (bit 7 read enable, bit 6 data, bit 5 clock)
// Reads of $6000-$7FFF return the EEPROM data bit on bit 4.
// The counter counts down once per CPU cycle after loading from the latch.
// Mapper 16 carries a 24C02 (256 bytes, word address byte); mapper 159
// carries a 24C01 (128 bytes, seven address bits used as byte address).

namespace bandai {

enum Slot {
	CHR_BANK = 0,      // $6000-$6007
	PRG_BANK = 8,      // $6008
	MIRROR = 9,        // $6009
	IRQ_LATCH = 10,    // $600B low, $600C high
	IRQ_COUNT = 11,    // 32-bit signed down counter; bit pattern stored in the slot
	IRQ_ENABLE = 12    // $600A bit 0
};

enum Phase {
	PHASE_IDLE,
	PHASE_DEVICE,
	PHASE_WORD_ADDRESS,
	PHASE_WRITE,
	PHASE_READ
};

uint8 eepromData[256];
uint8 eepromReadPage[256];

uint8 phase;
uint8 clocksInFrame;
uint8 addressBits;
uint8 wordAddress;
uint8 shiftRegister;
uint8 serialOut;
uint8 lineSda;
uint8 lineScl;

inline uint32& slot(int index) { return nesCart.registers[index]; }

int32 counterValue() {
	int32 value;
	memcpy(&value, &nesCart.registers[IRQ_COUNT], sizeof(value));
	return value;
}

void setCounterValue(int32 value) {
	memcpy(&nesCart.registers[IRQ_COUNT], &value, sizeof(value));
}

void resetBus() {
	phase = PHASE_IDLE;
	clocksInFrame = 0;
	addressBits = 0;
	wordAddress = 0;
	shiftRegister = 0;
	serialOut = 0;
	lineSda = 0;
	lineScl = 0;
}

void publishReadPage() {
	const uint8 driven = (uint8)((serialOut & 1) << 4);
	for (int i = 0; i < 256; i++) {
		eepromReadPage[i] = (uint8)((openBus[i] & 0xEF) | driven);
	}
}

void advanceClock(uint8 sda) {
	switch (phase) {
		case PHASE_DEVICE:
			if (clocksInFrame < 7) {
				addressBits = (uint8)((addressBits << 1) | sda);
			} else {
				if (nesCart.mapper != 16) wordAddress = addressBits;
				if (sda) phase = PHASE_READ;
				else phase = (nesCart.mapper == 16) ? PHASE_WORD_ADDRESS : PHASE_WRITE;
			}
			clocksInFrame++;
			break;
		case PHASE_WORD_ADDRESS:
			if (clocksInFrame == 8) {
				wordAddress = 0;
				serialOut = 0;
			} else {
				wordAddress = (uint8)((wordAddress << 1) | sda);
				if (clocksInFrame == 16) {
					clocksInFrame = 7;
					phase = PHASE_WRITE;
				}
			}
			clocksInFrame++;
			break;
		case PHASE_READ:
			if (clocksInFrame == 8) {
				serialOut = 0;
				shiftRegister = eepromData[wordAddress];
				clocksInFrame = 0;
			} else {
				serialOut = (uint8)(shiftRegister >> 7);
				shiftRegister <<= 1;
				clocksInFrame++;
				if (clocksInFrame == 8) wordAddress = (uint8)(wordAddress + 1);
			}
			break;
		case PHASE_WRITE:
			if (clocksInFrame == 8) {
				serialOut = 0;
				shiftRegister = 0;
				clocksInFrame = 0;
			} else {
				shiftRegister = (uint8)((shiftRegister << 1) | sda);
				clocksInFrame++;
				if (clocksInFrame == 8) {
					eepromData[wordAddress] = shiftRegister;
					wordAddress = (uint8)(wordAddress + 1);
				}
			}
			break;
		default:
			break;
	}
}

void onEepromPortWrite(uint8 control) {
	const uint8 sda = (uint8)((control >> 6) & 1);
	const uint8 scl = (uint8)((control >> 5) & 1);

	if (lineScl && scl) {
		if (lineSda && !sda) {
			phase = PHASE_DEVICE;
			clocksInFrame = 0;
			addressBits = 0;
		} else if (!lineSda && sda) {
			phase = PHASE_IDLE;
		}
	} else if (!lineScl && scl) {
		advanceClock(sda);
	}

	lineSda = sda;
	lineScl = scl;
	publishReadPage();
}

void sync() {
	if (nesCart.numCHRBanks) {
		for (int i = 0; i < 8; i++) {
			nesCart.MapCharacterBanks(i, chr1K((int)slot(CHR_BANK + i)), 1);
		}
	}
	nesCart.MapProgramBanks(0, prg16K((int)slot(PRG_BANK)), 2);
	nesCart.MapProgramBanks(2, prg16K(nesCart.numPRGBanks - 1), 2);
	setMirrorFrom2Bits((int)slot(MIRROR));
}

void attachReadWindow() {
	for (int i = 0; i < 32; i++) {
		mainCPU.setMap(0x60 + i, 1, eepromReadPage);
	}
	nesCart.ramMappedSlots |= 0x10;
	nesCart.programBanks[4] = -1;
}

void onCpuWrite(unsigned int address, unsigned char value) {
	if (address < 0x6000) return;
	const unsigned int reg = address & 0x0F;
	switch (reg) {
		case 0x0A:
			slot(IRQ_ENABLE) = value & 1;
			setCounterValue((int32)(slot(IRQ_LATCH) & 0xFFFF));
			releaseIrqLine();
			break;
		case 0x0B:
			slot(IRQ_LATCH) = (slot(IRQ_LATCH) & 0xFF00) | value;
			break;
		case 0x0C:
			slot(IRQ_LATCH) = (slot(IRQ_LATCH) & 0x00FF) | ((uint32)(value & 0xFF) << 8);
			break;
		case 0x0D:
			onEepromPortWrite(value);
			break;
		default:
			if (reg < 0x0A) {
				slot((int)reg) = value;
				sync();
			}
			break;
	}
}

void onScanline() {
	if (!slot(IRQ_ENABLE)) return;
	int32 remaining = counterValue() - cyclesSinceLastScanline();
	if (remaining < 0) {
		slot(IRQ_ENABLE) = 0;
		remaining = -1;
		assertIrqLine();
	}
	setCounterValue(remaining);
}

void powerOn() {
	for (int i = 0; i < 13; i++) slot(i) = 0;
	resetBus();
	publishReadPage();
}

void stateRestore() {
	sync();
	publishReadPage();
	attachReadWindow();
}

}

// ---------------------------------------------------------------------------
// VRC6 (iNES mappers 24 and 26)
//
// $8000  16 KB PRG bank at $8000
// $C000  8 KB PRG bank at $C000 ($E000 fixed to the last bank)
// $D000-$E003  1 KB CHR banks 0-7
// $B003  bits 3:2 nametable arrangement
// $F000  IRQ latch
// $F001  IRQ control: bit 1 enable, bit 0 enable after acknowledge,
//        bit 2 cycle mode (timing approximation uses scanline scaling)
// $F002  IRQ acknowledge
// Mapper 26 swaps address bits 0 and 1.
// The IRQ counter advances once per scanline (341 PPU dots, three dots per
// CPU cycle) and reloads the latch on overflow.

namespace vrc6 {

enum Slot {
	PRG_16K = 0,            // $8000
	PRG_8K = 1,             // $C000
	CHR_BANK = 2,           // $D000-$E003
	MIRROR = 10,            // $B003
	IRQ_LATCH = 11,         // $F000
	IRQ_ENABLE = 12,        // $F001 bit 1
	IRQ_ENABLE_ON_ACK = 13, // $F001 bit 0
	IRQ_COUNTER = 14,       // 8-bit counter
	DOT_ACC = 28
};

inline uint32& slot(int index) { return nesCart.registers[index]; }

void sync() {
	nesCart.MapProgramBanks(0, prg16K((int)slot(PRG_16K)), 2);
	nesCart.MapProgramBanks(2, prg8K((int)slot(PRG_8K)), 1);
	nesCart.MapProgramBanks(3, prg8K(nesCart.numPRGBanks * 2 - 1), 1);
	if (nesCart.numCHRBanks) {
		for (int i = 0; i < 8; i++) {
			nesCart.MapCharacterBanks(i, chr1K((int)slot(CHR_BANK + i)), 1);
		}
	}
	setMirrorFrom2Bits((int)slot(MIRROR));
}

void onCpuWrite(unsigned int address, unsigned char value) {
	if (address < 0x8000) {
		if (address >= 0x6000 && (nesCart.ramMappedSlots & 0x10)) mainCPU.writeDirect(address, value);
		return;
	}

	if (nesCart.mapper == 26) {
		address = (address & 0xFFFC) | ((address & 1) << 1) | ((address & 2) >> 1);
	}

	switch (address & 0xF003) {
		case 0x8000:
			slot(PRG_16K) = value;
			sync();
			break;
		case 0xC000:
			slot(PRG_8K) = value;
			sync();
			break;
		case 0xB003:
			slot(MIRROR) = (value >> 2) & 3;
			sync();
			break;
		case 0xD000:
		case 0xD001:
		case 0xD002:
		case 0xD003:
		case 0xE000:
		case 0xE001:
		case 0xE002:
		case 0xE003: {
			if (!nesCart.numCHRBanks) break;
			const int index = (int)((address - 0xD000) & 3) + (address >= 0xE000 ? 4 : 0);
			slot(CHR_BANK + index) = value;
			nesCart.MapCharacterBanks(index, chr1K(value), 1);
			break;
		}
		case 0xF000:
			slot(IRQ_LATCH) = value;
			releaseIrqLine();
			break;
		case 0xF001:
			slot(IRQ_ENABLE) = (value >> 1) & 1;
			slot(IRQ_ENABLE_ON_ACK) = value & 1;
			if (value & 2) slot(IRQ_COUNTER) = slot(IRQ_LATCH);
			slot(DOT_ACC) = 0;
			releaseIrqLine();
			break;
		case 0xF002:
			slot(IRQ_ENABLE) = slot(IRQ_ENABLE_ON_ACK);
			releaseIrqLine();
			break;
		default:
			break;
	}
}

void onScanline() {
	if (!slot(IRQ_ENABLE)) return;
	uint32 dots = slot(DOT_ACC) + (uint32)cyclesSinceLastScanline() * 3;
	while (dots >= 341) {
		dots -= 341;
		slot(IRQ_COUNTER)++;
		if (slot(IRQ_COUNTER) >= 0x100) {
			slot(IRQ_COUNTER) = slot(IRQ_LATCH) & 0xFF;
			assertIrqLine();
		}
	}
	slot(DOT_ACC) = dots;
}

void powerOn() {
	slot(PRG_16K) = 0;
	slot(PRG_8K) = 0;
	for (int i = 0; i < 8; i++) slot(CHR_BANK + i) = 0;
	slot(MIRROR) = 0;
	slot(IRQ_LATCH) = 0;
	slot(IRQ_ENABLE) = 0;
	slot(IRQ_ENABLE_ON_ACK) = 0;
	slot(IRQ_COUNTER) = 0;
	slot(DOT_ACC) = 0;
}

}

// ---------------------------------------------------------------------------
// VRC2 / VRC4 (iNES mappers 21, 22, 23 and 25)
//
// Address lines A0/A1 (or A0..A3 on some PCBs) are scrambled before decoding
// to eight 1 KB CHR registers, two 8 KB PRG registers, mirroring and IRQ.
// $8000 PRG 0, $A000 PRG 1, $9000 mirroring, $9002 PRG swap mode,
// $B000-$E003 CHR banks (two nibbles per bank), $F000/F001 IRQ latch,
// $F002 IRQ control (bit 1 enable, bit 0 enable after acknowledge, bit 2
// cycle mode), $F003 IRQ acknowledge.
// Mappers 23 and 25 add bank bit 5 (256 KB PRG); mapper 22 shifts CHR banks
// right by one (VRC2a). $6000 PRG RAM is mapped when the board has RAM.

namespace vrc24 {

enum Slot {
	PRG_0 = 0,             // $8000/$C000 window
	PRG_1 = 1,             // $A000 window
	CHR_BANK = 2,          // eight 1 KB registers
	MIRROR = 10,           // $9000
	SWAP_MODE = 11,        // $9002
	IRQ_LATCH = 12,
	IRQ_COUNTER = 13,
	IRQ_ENABLE = 14,
	IRQ_ENABLE_ON_ACK = 15,
	HIGH_BANK = 16,        // bit 5 of PRG banks for mappers 23/25
	CHR_SHIFT = 17,        // one for mapper 22
	DOT_ACC = 28
};

inline uint32& slot(int index) { return nesCart.registers[index]; }

void sync() {
	const uint32 high = slot(HIGH_BANK);
	if (slot(SWAP_MODE) & 2) {
		nesCart.MapProgramBanks(2, prg8K((int)(slot(PRG_0) | high)), 1);
		nesCart.MapProgramBanks(0, prg8K((int)(0x1E | high)), 1);
	} else {
		nesCart.MapProgramBanks(0, prg8K((int)(slot(PRG_0) | high)), 1);
		nesCart.MapProgramBanks(2, prg8K((int)(0x1E | high)), 1);
	}
	nesCart.MapProgramBanks(1, prg8K((int)(slot(PRG_1) | high)), 1);
	nesCart.MapProgramBanks(3, prg8K((int)(0x1F | high)), 1);

	if (nesCart.numCHRBanks) {
		const int shift = (int)slot(CHR_SHIFT);
		for (int i = 0; i < 8; i++) {
			nesCart.MapCharacterBanks(i, chr1K((int)slot(CHR_BANK + i) >> shift), 1);
		}
	}
	setMirrorFrom2Bits((int)slot(MIRROR));
}

unsigned int decodeAddress(unsigned int address) {
	switch (nesCart.mapper) {
		case 21:
			return (address & 0xF000) | ((address >> 1) & 3);
		case 22:
		case 25:
			address |= (address >> 2) & 3;
			return (address & 0xF000) | ((address >> 1) & 1) | ((address << 1) & 2);
		case 23:
		default:
			return address | ((address >> 2) & 3) | ((address >> 4) & 3) | ((address >> 6) & 3);
	}
}

void coreWrite(unsigned int address, unsigned char value) {
	address &= 0xF003;
	if (address >= 0xB000 && address <= 0xE003) {
		if (!nesCart.numCHRBanks) return;
		const int index = (int)(((address >> 1) & 1) | ((address - 0xB000) >> 11));
		const int shiftBits = (int)((address & 1) << 2);
		uint32& reg = slot(CHR_BANK + index);
		reg = (reg & ~(0xFu << shiftBits)) | ((uint32)(value & 0xF) << shiftBits);
		nesCart.MapCharacterBanks(index, chr1K((int)reg >> (int)slot(CHR_SHIFT)), 1);
		return;
	}

	switch (address) {
		case 0x8000:
		case 0x8001:
		case 0x8002:
		case 0x8003:
			slot(PRG_0) = value & 0x1F;
			sync();
			break;
		case 0xA000:
		case 0xA001:
		case 0xA002:
		case 0xA003:
			slot(PRG_1) = value & 0x1F;
			sync();
			break;
		case 0x9000:
		case 0x9001:
			if (value != 0xFF) slot(MIRROR) = value;
			sync();
			break;
		case 0x9002:
		case 0x9003:
			slot(SWAP_MODE) = value;
			sync();
			break;
		case 0xF000:
			slot(IRQ_LATCH) = (slot(IRQ_LATCH) & 0xF0) | (value & 0xF);
			releaseIrqLine();
			break;
		case 0xF001:
			slot(IRQ_LATCH) = (slot(IRQ_LATCH) & 0x0F) | ((uint32)(value & 0xF) << 4);
			releaseIrqLine();
			break;
		case 0xF002:
			slot(DOT_ACC) = 0;
			slot(IRQ_COUNTER) = slot(IRQ_LATCH);
			slot(IRQ_ENABLE) = (value & 2) ? 1 : 0;
			slot(IRQ_ENABLE_ON_ACK) = value & 1;
			releaseIrqLine();
			break;
		case 0xF003:
			slot(IRQ_ENABLE) = slot(IRQ_ENABLE_ON_ACK);
			releaseIrqLine();
			break;
		default:
			break;
	}
}

void onCpuWrite(unsigned int address, unsigned char value) {
	if (address < 0x8000) {
		if (address >= 0x6000 && (nesCart.ramMappedSlots & 0x10)) mainCPU.writeDirect(address, value);
		return;
	}
	coreWrite(decodeAddress(address), value);
}

void onScanline() {
	if (!slot(IRQ_ENABLE)) return;
	uint32 dots = slot(DOT_ACC) + (uint32)cyclesSinceLastScanline() * 3;
	while (dots >= 341) {
		dots -= 341;
		uint32 count = (slot(IRQ_COUNTER) + 1) & 0xFFFF;
		if (count & 0x100) {
			count = slot(IRQ_LATCH) & 0xFF;
			assertIrqLine();
		}
		slot(IRQ_COUNTER) = count;
	}
	slot(DOT_ACC) = dots;
}

void powerOn() {
	slot(PRG_0) = 0;
	slot(PRG_1) = 0;
	for (int i = 0; i < 8; i++) slot(CHR_BANK + i) = 0;
	slot(MIRROR) = 0;
	slot(SWAP_MODE) = 0;
	slot(IRQ_LATCH) = 0;
	slot(IRQ_COUNTER) = 0;
	slot(IRQ_ENABLE) = 0;
	slot(IRQ_ENABLE_ON_ACK) = 0;
	slot(HIGH_BANK) = (nesCart.mapper == 23 || nesCart.mapper == 25) ? 0x20 : 0;
	slot(CHR_SHIFT) = (nesCart.mapper == 22) ? 1 : 0;
	slot(DOT_ACC) = 0;
}

}

// ---------------------------------------------------------------------------
// VRC3 (iNES mapper 73)
//
// $8000-$B000 hold nibbles 0-3 of the 16-bit IRQ latch.
// $C000 IRQ control: bit 0 enable after acknowledge, bit 1 enable (reloads
// counter from latch), bit 2 eight-bit counter mode; any write acknowledges.
// $D000 acknowledge: copies bit 0 to bit 1, counter unchanged.
// $F000 selects the 16 KB PRG bank at $8000 ($C000 fixed to the last bank).
// The counter increments once per CPU cycle; overflow reloads from the latch.

namespace vrc3 {

enum Slot {
	PRG_16K = 0,        // $F000
	IRQ_LATCH = 1,      // $8000-$B000
	IRQ_COUNTER = 2,    // 16-bit
	IRQ_CONTROL = 3     // $C000
};

const uint32 ENABLE_ON_ACK = 1;
const uint32 ENABLE = 2;
const uint32 EIGHT_BIT = 4;

inline uint32& slot(int index) { return nesCart.registers[index]; }

void sync() {
	nesCart.MapProgramBanks(0, prg16K((int)slot(PRG_16K)), 2);
	nesCart.MapProgramBanks(2, prg16K(nesCart.numPRGBanks - 1), 2);
}

void onCpuWrite(unsigned int address, unsigned char value) {
	if (address < 0x8000) {
		if (address >= 0x6000 && (nesCart.ramMappedSlots & 0x10)) mainCPU.writeDirect(address, value);
		return;
	}
	switch (address & 0xF000) {
		case 0x8000:
			slot(IRQ_LATCH) = (slot(IRQ_LATCH) & 0xFFF0) | (value & 0xF);
			break;
		case 0x9000:
			slot(IRQ_LATCH) = (slot(IRQ_LATCH) & 0xFF0F) | ((uint32)(value & 0xF) << 4);
			break;
		case 0xA000:
			slot(IRQ_LATCH) = (slot(IRQ_LATCH) & 0xF0FF) | ((uint32)(value & 0xF) << 8);
			break;
		case 0xB000:
			slot(IRQ_LATCH) = (slot(IRQ_LATCH) & 0x0FFF) | ((uint32)(value & 0xF) << 12);
			break;
		case 0xC000:
			slot(IRQ_CONTROL) = value & 7;
			if (value & ENABLE) slot(IRQ_COUNTER) = slot(IRQ_LATCH) & 0xFFFF;
			releaseIrqLine();
			break;
		case 0xD000: {
			uint32 control = slot(IRQ_CONTROL);
			control = (control & ~ENABLE) | ((control & ENABLE_ON_ACK) ? ENABLE : 0);
			slot(IRQ_CONTROL) = control;
			releaseIrqLine();
			break;
		}
		case 0xF000:
			slot(PRG_16K) = value;
			sync();
			break;
		default:
			break;
	}
}

void onScanline() {
	const uint32 control = slot(IRQ_CONTROL);
	int cycles = cyclesSinceLastScanline();
	if (!(control & ENABLE)) return;
	if (control & EIGHT_BIT) {
		uint32 counter = slot(IRQ_COUNTER);
		for (int i = 0; i < cycles; i++) {
			uint32 low = counter & 0xFF;
			if (low == 0xFF) {
				counter = (counter & 0xFF00) | (slot(IRQ_LATCH) & 0xFF);
				assertIrqLine();
			} else {
				counter = (counter & 0xFF00) | (low + 1);
			}
		}
		slot(IRQ_COUNTER) = counter;
	} else {
		uint32 counter = slot(IRQ_COUNTER) & 0xFFFF;
		for (int i = 0; i < cycles; i++) {
			if (counter == 0xFFFF) {
				counter = slot(IRQ_LATCH) & 0xFFFF;
				assertIrqLine();
			} else {
				counter++;
			}
		}
		slot(IRQ_COUNTER) = counter;
	}
}

void powerOn() {
	slot(PRG_16K) = 0;
	slot(IRQ_LATCH) = 0;
	slot(IRQ_COUNTER) = 0;
	slot(IRQ_CONTROL) = 0;
}

}

// ---------------------------------------------------------------------------
// VRC1 (iNES mapper 75)
//
// $8000/$A000/$C000 select 8 KB PRG banks (last bank fixed at $E000).
// $9000: bit 0 mirroring (0 vertical, 1 horizontal), bit 1 high bit of the
// 4 KB CHR bank at PPU $0000, bit 2 high bit of the CHR bank at PPU $1000.
// $E000/$F000 hold the low nibbles of those two 4 KB CHR banks.

namespace vrc1 {

enum Slot {
	PRG_BANK = 0,     // $8000, $A000, $C000
	CHR_LOW = 3,      // $E000, $F000
	MIRROR_CHR = 5    // $9000
};

inline uint32& slot(int index) { return nesCart.registers[index]; }

void sync() {
	for (int i = 0; i < 3; i++) {
		nesCart.MapProgramBanks(i, prg8K((int)slot(PRG_BANK + i)), 1);
	}
	nesCart.MapProgramBanks(3, prg8K(nesCart.numPRGBanks * 2 - 1), 1);

	if (nesCart.numCHRBanks) {
		const uint32 mode = slot(MIRROR_CHR);
		const int bank0 = (int)(((slot(CHR_LOW) & 0xF) | ((mode & 2) << 3)) * 4);
		const int bank1 = (int)(((slot(CHR_LOW + 1) & 0xF) | ((mode & 4) << 2)) * 4);
		nesCart.MapCharacterBanks(0, chr1K(bank0), 4);
		nesCart.MapCharacterBanks(4, chr1K(bank1), 4);
	}

	nesPPU.setMirrorType((slot(MIRROR_CHR) & 1) ? nes_mirror_type::MT_HORIZONTAL : nes_mirror_type::MT_VERTICAL);
}

void onCpuWrite(unsigned int address, unsigned char value) {
	if (address < 0x8000) return;
	switch (address & 0xF000) {
		case 0x8000:
			slot(PRG_BANK + 0) = value & 0xF;
			sync();
			break;
		case 0x9000:
			slot(MIRROR_CHR) = value;
			sync();
			break;
		case 0xA000:
			slot(PRG_BANK + 1) = value & 0xF;
			sync();
			break;
		case 0xC000:
			slot(PRG_BANK + 2) = value & 0xF;
			sync();
			break;
		case 0xE000:
			slot(CHR_LOW + 0) = value & 0xF;
			sync();
			break;
		case 0xF000:
			slot(CHR_LOW + 1) = value & 0xF;
			sync();
			break;
		default:
			break;
	}
}

void powerOn() {
	for (int i = 0; i < 6; i++) slot(i) = 0;
}

}

// ---------------------------------------------------------------------------
// CNROM with copy protection (iNES mapper 185)
//
// $8000-$FFFF writes latch the value. The CHR ROM is readable only when the
// latch holds a value whose low two bits are non-zero and which is not $13;
// otherwise CHR fetches return $FF. PRG is fixed: 32 KB at $8000 when the
// ROM has one 16 KB bank, else bank 0 at $8000 and the last bank at $C000.
// CHR RAM boards keep a separate 8 KB CHR RAM that is shown while unlocked.

namespace mapper185 {

enum Slot {
	DATAREG = 0,
	DUMMY_BANK = 1,
	CHR_RAM_BANK = 2
};

inline uint32& slot(int index) { return nesCart.registers[index]; }

bool readsChrRom(uint8 value) {
	return ((value & 3) != 0) && value != 0x13;
}

void sync() {
	if (nesCart.numPRGBanks == 1) {
		nesCart.MapProgramBanks(0, 0, 4);
	} else {
		nesCart.MapProgramBanks(0, 0, 2);
		nesCart.MapProgramBanks(2, nesCart.numPRGBanks * 2 - 2, 2);
	}

	const uint8 value = (uint8)slot(DATAREG);
	if (readsChrRom(value)) {
		if (nesCart.numCHRBanks) {
			nesCart.MapCharacterBanks(0, 0, 8);
			nesCart.CommitChrBanks();
		} else if (slot(CHR_RAM_BANK)) {
			uint8* ram = nesCart.cache[slot(CHR_RAM_BANK)].ptr;
			nesPPU.chrPages[0] = ram;
			nesPPU.chrPages[1] = ram + 0x1000;
			nesCart.bDirtyChrBanks = false;
		}
	} else if (slot(DUMMY_BANK)) {
		uint8* dummy = nesCart.cache[slot(DUMMY_BANK)].ptr;
		nesPPU.chrPages[0] = dummy;
		nesPPU.chrPages[1] = dummy + 0x1000;
		nesCart.bDirtyChrBanks = false;
	}
}

void onCpuWrite(unsigned int address, unsigned char value) {
	if (address >= 0x8000) {
		slot(DATAREG) = value;
		sync();
	}
}

}

// ---------------------------------------------------------------------------
// nes_cart entry points

void nes_cart::setupMapper5_MMC5() {
	writeSpecial = mmc5::onCpuWrite;
	scanlineClock = mmc5::onScanline;
	cachedBankCount = availableROMBanks;
	memset(&mmc5, 0, sizeof(mmc5));
	mmc5.active = 1;
	mmc5::powerOn();
	if (numCHRBanks == 0) allocateChrRam();
	else MapCharacterBanks(0, 0, 8);
	mmc5::syncAll();
}

void nes_cart::MMC5_SyncChrSets() {
	const bool useB = (registers[26] != 0);
	for (int i = 0; i < 8; i++) {
		mmc5.chrData[i] = useB ? mmc5.chrB[i] : mmc5.chrA[i];
	}
	if (numCHRBanks) {
		for (int i = 0; i < 8; i++) MapCharacterBanks(i, mmc5.chrData[i], 1);
	} else {
		bDirtyChrBanks = false;
	}
}

void nes_cart::MMC5_Sync() {
	mmc5::syncAll();
}

void nes_cart::MMC5_StateLoaded() {
	mmc5.ppuMask = nesPPU.PPUMASK;
	mmc5.ppuCtrl = nesPPU.PPUCTRL;
	mmc5::syncAll();
}

void nes_cart::MMC5_ReadLatch() {
	mmc5::onStatusRead();
}

void nes_cart::setupMapper16_Bandai() {
	writeSpecial = bandai::onCpuWrite;
	scanlineClock = bandai::onScanline;
	cachedBankCount = availableROMBanks;
	bandai::powerOn();
	if (numCHRBanks == 0) allocateChrRam();
	else MapCharacterBanks(0, 0, 8);
	MapProgramBanks(0, 0, 2);
	MapProgramBanks(2, prg16K(numPRGBanks - 1), 2);
	bandai::sync();
	bandai::attachReadWindow();
}

void nes_cart::Bandai_Sync() {
	bandai::sync();
}

void nes_cart::Bandai_StateLoaded() {
	bandai::stateRestore();
}

void nes_cart::Bandai_EEPromWrite(uint8 value) {
	bandai::onEepromPortWrite(value);
}

uint8* nes_cart::Bandai_EEProm() {
	return bandai::eepromData;
}

void nes_cart::setupMapper24_VRC6() {
	writeSpecial = vrc6::onCpuWrite;
	scanlineClock = vrc6::onScanline;
	cachedBankCount = availableROMBanks;
	vrc6::powerOn();
	if (numCHRBanks == 0) allocateChrRam();
	else MapCharacterBanks(0, 0, 8);
	if (mapper == 26 && numRAMBanks >= 1) mapWRAMSlot(4, 0);
	vrc6::sync();
}

void nes_cart::VRC6_Sync() {
	vrc6::sync();
}

void nes_cart::VRC6_StateLoaded() {
	vrc6::sync();
	registers[kClockStampSlot] = mainCPU.ppuClocks;
}

void nes_cart::setupMapperVRC24() {
	writeSpecial = vrc24::onCpuWrite;
	scanlineClock = vrc24::onScanline;
	cachedBankCount = availableROMBanks;
	vrc24::powerOn();
	if (numCHRBanks == 0) allocateChrRam();
	else MapCharacterBanks(0, 0, 8);
	if (numRAMBanks >= 1 && (mapper == 23 || mapper == 25 || isBatteryBacked)) mapWRAMSlot(4, 0);
	vrc24::sync();
}

void nes_cart::VRC24_Sync() {
	vrc24::sync();
}

void nes_cart::VRC24_StateLoaded() {
	vrc24::sync();
	registers[kClockStampSlot] = mainCPU.ppuClocks;
}

void nes_cart::setupMapper73_VRC3() {
	writeSpecial = vrc3::onCpuWrite;
	scanlineClock = vrc3::onScanline;
	cachedBankCount = availableROMBanks;
	vrc3::powerOn();
	if (numCHRBanks == 0) allocateChrRam();
	else MapCharacterBanks(0, 0, 8);
	if (numRAMBanks >= 1) mapWRAMSlot(4, 0);
	vrc3::sync();
}

void nes_cart::VRC3_Sync() {
	vrc3::sync();
}

void nes_cart::VRC3_StateLoaded() {
	vrc3::sync();
	registers[kClockStampSlot] = mainCPU.ppuClocks;
}

void nes_cart::setupMapper75_VRC1() {
	writeSpecial = vrc1::onCpuWrite;
	cachedBankCount = availableROMBanks;
	vrc1::powerOn();
	if (numCHRBanks == 0) allocateChrRam();
	else MapCharacterBanks(0, 0, 8);
	vrc1::sync();
}

void nes_cart::VRC1_Sync() {
	vrc1::sync();
}

void nes_cart::VRC1_StateLoaded() {
	vrc1::sync();
}

void nes_cart::setupMapper185_CNROM() {
	writeSpecial = mapper185::onCpuWrite;
	cachedBankCount = availableROMBanks;

	const int dummy = cachedBankCount - 1;
	cachedBankCount--;
	registers[mapper185::DATAREG] = 0;
	registers[mapper185::DUMMY_BANK] = dummy;
	registers[mapper185::CHR_RAM_BANK] = 0;
	memset(cache[dummy].ptr, 0xFF, 0x2000);

	if (numCHRBanks == 0) {
		const int ram = cachedBankCount - 1;
		cachedBankCount--;
		registers[mapper185::CHR_RAM_BANK] = ram;
		memset(cache[ram].ptr, 0, 0x2000);
		nesPPU.chrPages[0] = cache[ram].ptr;
		nesPPU.chrPages[1] = cache[ram].ptr + 0x1000;
		bDirtyChrBanks = false;
	} else {
		MapCharacterBanks(0, 0, 8);
	}
	mapper185::sync();
}

void nes_cart::Mapper185_Sync() {
	mapper185::sync();
}

void nes_cart::Mapper185_StateLoaded() {
	mapper185::sync();
}

bool nes_cart::MapperIrqAsserted() {
	if (mapper == 5) return (registers[mmc5::IRQ_STATUS] & mmc5::PENDING) != 0;
	return registers[kIrqLineSlot] != 0;
}

void nes_cart::MapperIrqDropOnAck() {
	registers[kIrqLineSlot] = 0;
}

void nes_cart::MapperClockRollback(unsigned int clockCount) {
	if (registers[kClockStampSlot]) registers[kClockStampSlot] -= clockCount;
}

void nes_cart::StateLoaded() {
	switch (mapper) {
		case 1:
			MMC1_StateLoaded();
			break;
		case 4:
			MMC3_StateLoaded();
			break;
		case 37: case 44: case 45: case 47: case 49: case 52:
			MMC3Multi_StateLoaded();
			break;
		case 5:
			MMC5_StateLoaded();
			break;
		case 7:
			AOROM_StateLoaded();
			break;
		case 9: case 10:
			MMC2_StateLoaded();
			break;
		case 15:
			Mapper15_StateLoaded();
			break;
		case 16: case 159:
			Bandai_StateLoaded();
			break;
		case 21: case 22: case 23: case 25:
			VRC24_StateLoaded();
			break;
		case 24: case 26:
			VRC6_StateLoaded();
			break;
		case 34:
			Mapper34_Sync();
			break;
		case 59:
			Mapper59_StateLoaded();
			break;
		case 64:
			Mapper64_StateLoaded();
			break;
		case 67:
			Mapper67_StateLoaded();
			break;
		case 68:
			Mapper68_StateLoaded();
			break;
		case 69:
			Mapper69_RunCommand(true);
			break;
		case 73:
			VRC3_StateLoaded();
			break;
		case 75:
			VRC1_StateLoaded();
			break;
		case 79:
			Mapper79_Update();
			break;
		case 163:
			Mapper163_Update();
			break;
		case 185:
			Mapper185_StateLoaded();
			break;
		default:
			break;
	}
}
