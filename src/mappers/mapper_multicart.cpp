#include "mappers.h"

static void setupUnbankedChrRam() {
	int chrRamBank = nesCart.cachedBankCount - 1;
	nesCart.cachedBankCount--;
	memset(nesCart.cache[chrRamBank].ptr, 0, 8192);
	nesPPU.chrPages[0] = nesCart.cache[chrRamBank].ptr;
	nesPPU.chrPages[1] = nesCart.cache[chrRamBank].ptr + 0x1000;
	nesCart.bDirtyChrBanks = false;
}

static void setupMulticartWRAM() {
	if (nesCart.numRAMBanks >= 1) {
		mainCPU.setMapKB(0x60, 8, nesCart.cache[nesCart.availableROMBanks].ptr);
	}
}

static void setupMulticartMMC3() {
	nesCart.scanlineClock = nes_cart::MMC3_ScanlineClock;
	nesCart.cachedBankCount = nesCart.availableROMBanks;
	MMC3_BANK_SELECT = 0;
	MMC3_BANK_REG[0] = 0;
	MMC3_BANK_REG[1] = 2;
	MMC3_BANK_REG[2] = 4;
	MMC3_BANK_REG[3] = 5;
	MMC3_BANK_REG[4] = 6;
	MMC3_BANK_REG[5] = 7;
	MMC3_BANK_REG[6] = 0;
	MMC3_BANK_REG[7] = 1;
	if (nesCart.numCHRBanks == 0) {
		setupUnbankedChrRam();
	} else {
		nesCart.MapCharacterBanks(0, 0, 8);
	}
	nesCart.MapProgramBanks(3, nesCart.numPRGBanks * 2 - 1, 1);
	setupMulticartWRAM();
}

void nes_cart::MMC3Multi_Update() {
	if (numCHRBanks) {
		bDirtyChrBanks = true;
	}
	MMC3_UpdateMapping(-1);
}

static void MMC3Multi_Refresh() {
	nesCart.MMC3Multi_Update();
}

static void Mapper37_writeSpecial(unsigned int address, unsigned char value) {
	if (address >= 0x6000 && address < 0x8000) {
		MMC3MULTI_OUTER = (value & 6) >> 1;
		int v = MMC3MULTI_OUTER;
		nesCart.prgBankMask = (v != 2) ? 0x7 : 0xF;
		nesCart.prgBankOuter = v << 3;
		nesCart.chrBankMask = 0x7F;
		nesCart.chrBankOuter = v << 6;
		MMC3Multi_Refresh();
		return;
	}
	MMC3_writeSpecial(address, value);
}

static void Mapper44_writeSpecial(unsigned int address, unsigned char value) {
	if (address >= 0xA000 && address < 0xC000 && (address & 1)) {
		MMC3MULTI_OUTER = value & 7;
		int v = MMC3MULTI_OUTER;
		nesCart.prgBankMask = (v >= 6) ? 0x1F : 0x0F;
		nesCart.prgBankOuter = v << 4;
		nesCart.chrBankMask = (v < 6) ? 0x7F : 0xFF;
		nesCart.chrBankOuter = v << 7;
		MMC3Multi_Refresh();
		return;
	}
	MMC3_writeSpecial(address, value);
}

static void Mapper45_writeSpecial(unsigned int address, unsigned char value) {
	if (address >= 0x5000 && address < 0x8000) {
		if (MMC3MULTI_OUTER & 0x40) return;
		nesCart.registers[MMC3MULTI_INDEX] = value;
		MMC3MULTI_INDEX = (MMC3MULTI_INDEX + 1) & 3;
		int r0 = nesCart.registers[20];
		int r1 = nesCart.registers[21];
		int r2 = nesCart.registers[22];
		int r3 = nesCart.registers[23];
		MMC3MULTI_OUTER = r0;
		nesCart.prgBankMask = (r3 & 0x3F) ^ 0x3F;
		nesCart.prgBankOuter = r1 | ((r2 & 0x40) << 2);
		if (r2 & 8) {
			nesCart.chrBankMask = (1 << ((r2 & 7) + 1)) - 1;
		} else {
			nesCart.chrBankMask = 0;
		}
		nesCart.chrBankOuter = r0 | ((r2 & 0xF0) << 4);
		MMC3Multi_Refresh();
		return;
	}
	MMC3_writeSpecial(address, value);
}

static void Mapper47_writeSpecial(unsigned int address, unsigned char value) {
	if (address >= 0x6000 && address < 0x8000) {
		MMC3MULTI_OUTER = value & 1;
		nesCart.prgBankMask = 0xF;
		nesCart.prgBankOuter = MMC3MULTI_OUTER << 4;
		nesCart.chrBankMask = 0x7F;
		nesCart.chrBankOuter = MMC3MULTI_OUTER << 7;
		MMC3Multi_Refresh();
		return;
	}
	MMC3_writeSpecial(address, value);
}

static void Mapper49_writeSpecial(unsigned int address, unsigned char value) {
	if (address >= 0x6000 && address < 0x8000) {
		if (!(MMC3MULTI_OUTER & 0x80)) return;
		MMC3MULTI_OUTER = value;
		if (value & 1) {
			nesCart.prgBankMask = 0xF;
			nesCart.prgBankOuter = (value & 0xC0) >> 2;
			MMC3Multi_Refresh();
		} else {
			nesCart.prgBankMask = 0x1F;
			nesCart.prgBankOuter = 0;
			MMC3Multi_Refresh();
			nesCart.MapProgramBanks(0, ((value >> 4) & 3) * 2, 4);
		}
		nesCart.chrBankMask = 0x7F;
		nesCart.chrBankOuter = (value & 0xC0) << 1;
		if (nesCart.numCHRBanks) nesCart.bDirtyChrBanks = true;
		return;
	}
	MMC3_writeSpecial(address, value);
}

static void Mapper52_writeSpecial(unsigned int address, unsigned char value) {
	if (address >= 0x6000 && address < 0x8000) {
		if (MMC3MULTI_LOCK) {
			if (nesCart.numRAMBanks >= 1) {
				mainCPU.writeDirect(address, value);
			}
			return;
		}
		MMC3MULTI_LOCK = value & 0x80;
		MMC3MULTI_OUTER = value;
		int v = value;
		nesCart.prgBankMask = 0x1F ^ ((v & 8) << 1);
		nesCart.prgBankOuter = ((v & 6) | ((v >> 3) & v & 1)) << 4;
		nesCart.chrBankMask = 0xFF ^ ((v & 0x40) << 1);
		nesCart.chrBankOuter = (((v >> 4) & 2) | (v & 4) | ((v >> 6) & (v >> 4) & 1)) << 7;
		MMC3Multi_Refresh();
		return;
	}
	MMC3_writeSpecial(address, value);
}

void nes_cart::setupMapper37_MMC3Multi() {
	writeSpecial = Mapper37_writeSpecial;
	setupMulticartMMC3();
	MMC3_UpdateMapping(-1);
}

void nes_cart::setupMapper44_MMC3Multi() {
	writeSpecial = Mapper44_writeSpecial;
	setupMulticartMMC3();
	MMC3_UpdateMapping(-1);
}

void nes_cart::setupMapper45_MMC3Multi() {
	writeSpecial = Mapper45_writeSpecial;
	setupMulticartMMC3();
	MMC3_UpdateMapping(-1);
}

void nes_cart::setupMapper47_MMC3Multi() {
	writeSpecial = Mapper47_writeSpecial;
	setupMulticartMMC3();
	MMC3_UpdateMapping(-1);
}

void nes_cart::setupMapper49_MMC3Multi() {
	writeSpecial = Mapper49_writeSpecial;
	setupMulticartMMC3();
	MMC3_UpdateMapping(-1);
}

void nes_cart::setupMapper52_MMC3Multi() {
	writeSpecial = Mapper52_writeSpecial;
	setupMulticartMMC3();
	MMC3_UpdateMapping(-1);
}

static void Mapper15_Sync() {
	int prgMask = nesCart.numPRGBanks * 2 - 1;
	int addr = LATCH_ADDR;
	int data = LATCH_DATA;
	int xorVal = (data >> 7) & 1;

	nesPPU.setMirrorType((data & 0x40) ? nes_mirror_type::MT_HORIZONTAL : nes_mirror_type::MT_VERTICAL);

	if (nesCart.numCHRBanks == 0) {
		// unbanked CHR RAM
	} else if (nesCart.chrBanks[0] != 0 || nesCart.bDirtyChrBanks) {
		nesCart.MapCharacterBanks(0, 0, 8);
	}

	for (int i = 0; i < 4; i++) {
		int b;
		switch (addr & 3) {
			case 0:
				b = (((data & 0x7F) << 1) + i) ^ xorVal;
				break;
			case 2:
				b = ((data & 0x7F) << 1) + xorVal;
				break;
			default:
			{
				int p = data & 0x7F;
				if (i >= 2 && !(addr & 2)) p = 0x7F;
				b = (i & 1) + ((p << 1) ^ xorVal);
				break;
			}
		}
		nesCart.MapProgramBanks(i, b & prgMask, 1);
	}
}

static void Mapper15_writeSpecial(unsigned int address, unsigned char value) {
	if (address >= 0x8000) {
		LATCH_ADDR = address;
		LATCH_DATA = value;
		Mapper15_Sync();
		return;
	}
	if (address >= 0x6000 && nesCart.numRAMBanks >= 1) {
		mainCPU.writeDirect(address, value);
	}
}

void nes_cart::setupMapper15_ContraFunction16() {
	writeSpecial = Mapper15_writeSpecial;
	cachedBankCount = availableROMBanks;
	if (numCHRBanks == 0) {
		setupUnbankedChrRam();
	} else {
		MapCharacterBanks(0, 0, 8);
	}
	setupMulticartWRAM();
	LATCH_ADDR = 0x8000;
	LATCH_DATA = 0;
	Mapper15_Sync();
}

static void Mapper59_Sync() {
	// BMC-T3H53 / D1038 address latch: 1... ..LD SPPp MCCC
	const int addr = LATCH_ADDR;
	const int chrBank = addr & 7;
	const bool mirrorH = (addr & 8) != 0;
	const int p = (addr >> 4) & 1;
	const int pp = (addr >> 5) & 3;
	const bool nrom128 = (addr & 0x80) != 0;

	nesPPU.setMirrorType(mirrorH ? nes_mirror_type::MT_HORIZONTAL : nes_mirror_type::MT_VERTICAL);

	int prg16 = (pp << 1) | p;
	if (nrom128) {
		// 16 KiB PRG mirrored across $8000-$FFFF
		prg16 &= (nesCart.numPRGBanks - 1);
		nesCart.MapProgramBanks(0, prg16 * 2, 2);
		nesCart.MapProgramBanks(2, prg16 * 2, 2);
	} else {
		// 32 KiB window: $8000 = prg16, $C000 = prg16 + 1
		prg16 &= (nesCart.numPRGBanks - 2);
		nesCart.MapProgramBanks(0, prg16 * 2, 4);
	}

	if (nesCart.numCHRBanks) {
		nesCart.MapCharacterBanks(0, (chrBank & (nesCart.numCHRBanks - 1)) * 8, 8);
	}
}

static void Mapper59_writeSpecial(unsigned int address, unsigned char value) {
	if (address >= 0x8000) {
		if (LATCH_ADDR & 0x200) return;
		LATCH_ADDR = address;
		LATCH_DATA = value;
		Mapper59_Sync();
	}
}

void nes_cart::setupMapper59_T3H53() {
	writeSpecial = Mapper59_writeSpecial;
	cachedBankCount = availableROMBanks;
	if (numCHRBanks == 0) {
		setupUnbankedChrRam();
	} else {
		MapCharacterBanks(0, 0, 8);
	}
	setupMulticartWRAM();
	LATCH_ADDR = 0;
	LATCH_DATA = 0;
	Mapper59_Sync();
}

void nes_cart::Mapper15_StateLoaded() {
	Mapper15_Sync();
}

void nes_cart::Mapper59_StateLoaded() {
	Mapper59_Sync();
}

void nes_cart::MMC3Multi_StateLoaded() {
	MMC3Multi_Update();
}
