
// Implementation of NES ROM files and mappers (following the popular iNES format)

#include "platform.h"
#include "debug.h"
#include "nes.h"
#include "mappers.h"
#include "scope_timer/scope_timer.h"
#include "snd/snd.h"
#include "settings.h"
#include "tmu.h"

nes_cart nesCart;

unsigned char openBus[256] = {
	0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
	0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
	0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
	0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
	0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
	0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
	0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
	0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
	0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
	0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
	0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
	0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
	0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
	0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
	0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
	0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
};

nes_cart::nes_cart() : writeSpecial(NULL) {
	handle = 0;
	romFileSize = 0;
	romFile[0] = 0;
	savFile[0] = 0;
	loadError[0] = 0;
	romDataOffset = 16;
	ramMappedSlots = 0;
	scanlineClock = NULL;
	memset(&mmc5, 0, sizeof(mmc5));
}

void nes_cart::allocateBanks(unsigned char* staticAlloced) {
	allocatedROMBanks = STATIC_CACHED_ROM_BANKS;
	for (int i = 0; i < STATIC_CACHED_ROM_BANKS; i++) {
		cache[i].ptr = staticAlloced + 8192 * i;
	}

	for (int i = STATIC_CACHED_ROM_BANKS; i < MAX_CACHED_ROM_BANKS; i++) {
		unsigned char* heapBank = (unsigned char*) malloc(8192);
		if (heapBank) {
			cache[i].ptr = heapBank;
			allocatedROMBanks = i;
		} else {
			break;
		}
	}
}

#define ROM_LOAD_FAIL(fileHandle, msg) do { \
	strncpy(loadError, (msg), sizeof(loadError) - 1); \
	loadError[sizeof(loadError) - 1] = 0; \
	if ((fileHandle) >= 0) Bfile_CloseFile_OS((fileHandle)); \
	handle = 0; \
	romFile[0] = 0; \
	savFile[0] = 0; \
	return false; \
} while (0)

bool nes_cart::loadROM(const char* withFile) {
	DebugAssert(handle <= 0);

	loadError[0] = 0;
	romDataOffset = 16;
	ramMappedSlots = 0;
	printf("Loading %s...", withFile);

	unsigned short romName[256];
	Bfile_StrToName_ncpy(romName, withFile, 255);

	int file = Bfile_OpenFile_OS(romName, READ, 0);
	if (file < 0) {
		ROM_LOAD_FAIL(-1, "Cannot open ROM file");
	}

	unsigned char header[16];
	int fileSize = Bfile_GetFileSize_OS(file);
	ProgressGuard progress(fileSize + 65536 + 512);
	if (fileSize < 16 || fileSize > 1024 * 4096 || Bfile_ReadFile_OS(file, header, 16, 0) != 16) {
		ROM_LOAD_FAIL(file, "Bad file size or header read");
	}
	romFileSize = fileSize;
	advanceProgress(16);

	const unsigned char type[4] = { 0x4E, 0x45, 0x53, 0x1A };
	if (memcmp(header, type, 4)) {
		ROM_LOAD_FAIL(file, "Not an iNES ROM file");
	}

	int format = 1;
	if ((header[7] & 0x0C) == 0x08) {
		format = 2;
	} else if ((header[7] & 0x0C) != 0 || header[12] || header[13] || header[14] || header[15]) {
		format = 0;
	}

	uint32 prgBytes = (uint32)header[4] * 16384;
	uint32 chrBytes = (uint32)header[5] * 8192;

	if (format == 2) {
		int prgMsb = header[9] & 0x0F;
		int chrMsb = (header[9] >> 4) & 0x0F;
		if (prgMsb != 0x0F) {
			prgBytes = (uint32)(header[4] | (prgMsb << 8)) * 16384;
		} else {
			int shift = header[4] >> 2;
			uint32 mult = (header[4] & 3) * 2 + 1;
			if (shift > 15) {
				ROM_LOAD_FAIL(file, "Invalid NES2 PRG size");
			}
			prgBytes = (uint32)(2 << shift) * mult;
		}
		if (chrMsb != 0x0F) {
			chrBytes = (uint32)(header[5] | (chrMsb << 8)) * 8192;
		} else {
			int shift = header[5] >> 2;
			uint32 mult = (header[5] & 3) * 2 + 1;
			if (shift > 15) {
				ROM_LOAD_FAIL(file, "Invalid NES2 CHR size");
			}
			chrBytes = (uint32)(2 << shift) * mult;
		}
	}

	numPRGBanks = (prgBytes + 16383) >> 14;
	numCHRBanks = (chrBytes + 8191) >> 13;

	if (numPRGBanks < 1 || numPRGBanks > 256) {
		ROM_LOAD_FAIL(file, "Unsupported PRG ROM size");
	}
	if (numCHRBanks > 512) {
		ROM_LOAD_FAIL(file, "Unsupported CHR ROM size");
	}

	bool hasTrainer = (header[6] & (1 << 2)) != 0;
	int trainerSize = hasTrainer ? 512 : 0;
	romDataOffset = 16 + trainerSize;

	if (header[6] & (1 << 3)) {
		nesPPU.setMirrorType(nes_mirror_type::MT_4PANE);
	} else if (header[6] & (1 << 0)) {
		nesPPU.setMirrorType(nes_mirror_type::MT_VERTICAL);
	} else {
		nesPPU.setMirrorType(nes_mirror_type::MT_HORIZONTAL);
	}
	isBatteryBacked = (header[6] & (1 << 1)) != 0;
	isLowPRGROM = 0;

	if (format == 1) {
		isPAL = header[9] & 1;
	} else if (format == 2) {
		isPAL = (header[12] & 3) == 1 ? 1 : 0;
	} else {
		isPAL = 0;
	}
	if (strstr(withFile, "PAL") || strstr(withFile, "(E)") || strstr(withFile, "(Europe)")) {
		isPAL = 1;
	}

	if (format != 0) {
		if (header[7] & (1 << 0)) {
			ROM_LOAD_FAIL(file, "VS Unisystem not supported");
		}
		if (header[7] & (1 << 1)) {
			ROM_LOAD_FAIL(file, "PlayChoice-10 not supported");
		}
	}

	uint32 prgRamBytes = 0;
	if (format == 1) {
		numRAMBanks = header[8];
		mapper = (header[7] & 0xF0) | (header[6] >> 4);
		subMapper = -1;
	} else if (format == 2) {
		int ramShift = header[10] & 0x0F;
		int nvramShift = (header[10] >> 4) & 0x0F;
		if (ramShift) prgRamBytes += (64u << ramShift);
		if (nvramShift) {
			prgRamBytes += (64u << nvramShift);
			isBatteryBacked = 1;
		}
		numRAMBanks = (prgRamBytes + 8191) / 8192;

		mapper = ((header[8] & 0x0F) << 8) | (header[7] & 0xF0) | (header[6] >> 4);
		subMapper = (header[8] & 0xF0) >> 4;
	} else {
		numRAMBanks = 1;
		mapper = (header[6] >> 4);
		subMapper = -1;
	}

	if (numRAMBanks < 1)
		numRAMBanks = 1;
	if (numRAMBanks > MAX_RAM_BANKS)
		numRAMBanks = MAX_RAM_BANKS;
	if (mapper == 5 && numRAMBanks < 8) {
		numRAMBanks = 8;
	}
	if (mapper == 16 || mapper == 159) {
		isBatteryBacked = 1;
	}

	availableROMBanks = allocatedROMBanks - numRAMBanks;
	if (availableROMBanks < 12) {
		ROM_LOAD_FAIL(file, "Not enough RAM cache banks");
	}

	uint32 expectedSize = romDataOffset + (uint32)numPRGBanks * 16384 + (uint32)numCHRBanks * 8192;
	if ((uint32)fileSize < expectedSize) {
		printf("ROM file smaller than header size, will pad!");
	}

	for (int i = 0; i < numRAMBanks; i++) {
		memset(cache[availableROMBanks + i].ptr, 0, 8192);
	}
	if (mapper == 16 || mapper == 159) {
		memset(Bandai_EEProm(), 0xFF, 256);
	}

	savFile[0] = 0;
	if (isBatteryBacked) {
		strncpy(savFile, withFile, sizeof(savFile) - 5);
		savFile[sizeof(savFile) - 5] = 0;
		char* lastSlash = strrchr(savFile, '\\');
		char* dot = strrchr(savFile, '.');
		if (dot && (!lastSlash || dot > lastSlash)) {
			*dot = 0;
		}
		strcat(savFile, ".sav");
		Bfile_StrToName_ncpy(romName, savFile, 255);

		int saveFileHandle = Bfile_OpenFile_OS(romName, READ, 0);
		if (saveFileHandle >= 0) {
			if (mapper == 16 || mapper == 159) {
				if (Bfile_ReadFile_OS(saveFileHandle, Bandai_EEProm(), 256, 0) > 0) {
					advanceProgress(256);
				}
			} else {
				for (int i = 0; i < numRAMBanks; i++) {
					int got = Bfile_ReadFile_OS(saveFileHandle, cache[availableROMBanks + i].ptr, 8192, -1);
					if (got <= 0) {
						break;
					}
					advanceProgress(got);
				}
			}
			Bfile_CloseFile_OS(saveFileHandle);
		}
	}
	savHash = GetRAMHash();

	if (hasTrainer) {
		uint8* wram = cache[availableROMBanks].ptr;
		if (mapper != 16 && mapper != 159) {
			if (Bfile_ReadFile_OS(file, wram + 0x1000, 512, 16) > 0) {
				advanceProgress(512);
			}
		}
		savHash = GetRAMHash();
	}

	mainCPU.mapDefaults();
	nesPPU.initTV();
	nesAPU.init();
	GameGenieCode::load(withFile);

	handle = file;
	if (setupMapper()) {
		advanceProgress(fileSize + 65536 + 512);
		strncpy(romFile, withFile, sizeof(romFile) - 1);
		romFile[sizeof(romFile) - 1] = 0;
		printf("Mapper %d : supported", mapper);
		return true;
	} else {
		sprintf(loadError, "Unsupported mapper %d", mapper);
		Bfile_CloseFile_OS(file);
		handle = 0;
		romFile[0] = 0;
		savFile[0] = 0;
		return false;
	}
}

void nes_cart::readState_WRAM(uint8* data) {
	if (numRAMBanks >= 1) {
		memcpy(cache[availableROMBanks].ptr, data, 0x2000);
	}
}

uint8* nes_cart::GetWRAM() {
	if (numRAMBanks >= 1) {
		return (uint8*) cache[availableROMBanks].ptr;
	} else {
		return nullptr;
	}
}

void nes_cart::unload() {
	if (handle > 0) {
		Bfile_CloseFile_OS(handle);
	}
	handle = 0;
}

uint32 nes_cart::GetRAMHash() {
	uint32 hash = 0x13371337;
	if (mapper == 16 || mapper == 159) {
		uint8* ee = Bandai_EEProm();
		for (int i = 0; i < 256; i++) {
			hash = hash * 31 + ee[i];
		}
	} else if (numRAMBanks) {
		for (int b = 0; b < numRAMBanks; b++) {
			const unsigned char* p = cache[availableROMBanks + b].ptr;
			for (int i = 0; i < 8192; i++) {
				hash = hash * 31 + p[i];
			}
		}
	}
	return hash;
}

void nes_cart::SaveBatteryRAM() {
	if (!savFile[0] || !isBatteryBacked) {
		return;
	}

	uint32 curRAMHash = GetRAMHash();
	if (curRAMHash == savHash) {
		return;
	}

	char tmpPath[192];
	strncpy(tmpPath, savFile, sizeof(tmpPath) - 1);
	tmpPath[sizeof(tmpPath) - 1] = 0;
	char* tmpDot = strrchr(tmpPath, '.');
	if (tmpDot) {
		*tmpDot = 0;
	}
	strcat(tmpPath, ".tmp");

	unsigned short fileName[256];
	unsigned short tmpName[256];
	Bfile_StrToName_ncpy(fileName, savFile, 255);
	Bfile_StrToName_ncpy(tmpName, tmpPath, 255);

	bool wasRunning = (REG_TMU_TSTR & (1 << 1)) != 0;
	REG_TMU_TSTR &= ~(1 << 1);

	Bfile_DeleteEntry(tmpName);
	size_t size = (mapper == 16 || mapper == 159) ? 256 : (size_t)(numRAMBanks * 8192);
	if (Bfile_CreateEntry_OS(tmpName, CREATEMODE_FILE, &size) != 0) {
		if (wasRunning) REG_TMU_TSTR |= (1 << 1);
		return;
	}

	bool ok = false;
	int savHandle = Bfile_OpenFile_OS(tmpName, WRITE, 0);
	if (savHandle >= 0) {
		ok = true;
		if (mapper == 16 || mapper == 159) {
			if (Bfile_WriteFile_OS(savHandle, Bandai_EEProm(), 256) < 0) ok = false;
		} else {
			for (int i = 0; i < numRAMBanks && ok; i++) {
				if (Bfile_WriteFile_OS(savHandle, cache[availableROMBanks + i].ptr, 8192) < 0) ok = false;
			}
		}
		Bfile_CloseFile_OS(savHandle);
	}

	if (ok) {
		Bfile_DeleteEntry(fileName);
		if (Bfile_RenameEntry(tmpName, fileName) == 0) {
			savHash = curRAMHash;
		}
	}
	if (savHash != curRAMHash) {
		Bfile_DeleteEntry(tmpName);
	}

	if (wasRunning) REG_TMU_TSTR |= (1 << 1);
}

void nes_cart::OnPause() {
	SaveBatteryRAM();

	if (handle > 0) {
		Bfile_CloseFile_OS(handle);
	}
	handle = 0;
}

void nes_cart::OnContinue() {
	if (handle <= 0) {
		unsigned short filename[256];
		Bfile_StrToName_ncpy(filename, romFile, 255);
		handle = Bfile_OpenFile_OS(filename, READ, 0);
		if (handle > 0) {
			ProgressGuard progress(romFileSize + 4096);
			BuildFileBlocks();
			advanceProgress(romFileSize + 4096);
		}
	}

	nesPPU.autoFrameSkip = 0;
}

bool nes_cart::setupMapper() {
	CT_ASSERT(sizeof(nes_nametable) == 1024);

	renderLatch = NULL;
	writeSpecial = NULL;
	scanlineClock = NULL;
	bSwapChrPages = false;
	bDirtyChrBanks = false;
	ramMappedSlots = 0;
	memset(ioReadBuf, 0, sizeof(ioReadBuf));

	clearCacheData();

	memset(&mmc5, 0, sizeof(mmc5));
	memset(registers, 0, sizeof(registers));
	memset(programBanks, 0xFF, sizeof(programBanks));
	memset(chrBanks, 0xFF, sizeof(chrBanks));
	prgBankOuter = 0;
	prgBankMask = -1;
	chrBankOuter = 0;
	chrBankMask = -1;

	if (!BuildFileBlocks()) {
		printf("Error setting up blocks");
		return false;
	}

	// by default map 0x5000 - 0x7FFF to open bus to start
	mainCPU.setMapOpenBusKB(0x50, 12);

	switch (mapper) {
		case 0:
			setupMapper0_NROM();
			return true;
		case 1:
			setupMapper1_MMC1();
			return true;
		case 2:
			setupMapper2_UNROM();
			return true;
		case 3:
			setupMapper3_CNROM();
			return true;
		case 4:
			setupMapper4_MMC3();
			return true;
		case 5:
			setupMapper5_MMC5();
			return true;
		case 16:
		case 159:
			setupMapper16_Bandai();
			return true;
		case 21:
		case 22:
		case 23:
		case 25:
			setupMapperVRC24();
			return true;
		case 24:
		case 26:
			setupMapper24_VRC6();
			return true;
		case 73:
			setupMapper73_VRC3();
			return true;
		case 75:
			setupMapper75_VRC1();
			return true;
		case 185:
			setupMapper185_CNROM();
			return true;
		case 15:
			setupMapper15_ContraFunction16();
			return true;
		case 37:
			setupMapper37_MMC3Multi();
			return true;
		case 44:
			setupMapper44_MMC3Multi();
			return true;
		case 45:
			setupMapper45_MMC3Multi();
			return true;
		case 47:
			setupMapper47_MMC3Multi();
			return true;
		case 49:
			setupMapper49_MMC3Multi();
			return true;
		case 52:
			setupMapper52_MMC3Multi();
			return true;
		case 59:
			setupMapper59_T3H53();
			return true;
		case 7:
			setupMapper7_AOROM();
			return true;
		case 9:
		case 10:
			setupMapper9_MMC2();
			return true;
		case 11:
			setupMapper11_ColorDreams();
			return true;
		case 34:
			setupMapper34_BNROM();
			return true;
		case 64:
			setupMapper64_Rambo1();
			return true;
		case 66:
		case 140:
			setupMapper66_GXROM();
			return true;
		case 67:
			setupMapper67_Sunsoft3();
			return true;
		case 68:
			setupMapper68_Sunsoft4();
			return true;
		case 69:
			setupMapper69_Sunsoft();
			return true;
		case 71:
			setupMapper71_Camerica();
			return true;
		case 79:
			setupMapper79_AVE();
			return true;
		case 163:
			setupMapper163_Nanjing();
			return true;
		default:
			return false;
	}
}

/////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Caching support

bool nes_cart::BuildFileBlocks() {
	romFileSize = Bfile_GetFileSize_OS(handle);
	if (romFileSize <= 0 || romFileSize > 1024 * 4096) {
		return false;
	}
	int numBlocks = (romFileSize + 4095) / 4096;
	int step = romFileSize / numBlocks;
	for (int i = 0; i < numBlocks; i++) {
		int ret = Bfile_GetBlockAddress(handle, i * 0x1000, &blocks[i]);
		if (ret < 0)
			// error!
			return false;
		advanceProgress(step);
	}
	return true;
}

void nes_cart::BlockRead(unsigned char* intoMem, int size, int offset) {
	TIME_SCOPE()

	while (size) {
		if (offset >= romFileSize) {
			memset(intoMem, 0, size);
			break;
		}
		const int blockNum = offset >> 12;
		const int offsetInBlock = offset & 0xFFF;

		int toRead = 0x1000 - offsetInBlock;
		if (toRead > size) toRead = size;
		if (offset + toRead > romFileSize) {
			toRead = romFileSize - offset;
		}

		memcpy(intoMem, blocks[blockNum] + offsetInBlock, toRead);

		intoMem += toRead;
		size -= toRead;
		offset += toRead;

		condSoundUpdate();
	}
}

void nes_cart::clearCacheData() {
	requestIndex = 0;
	
	for (int i = 0; i < availableROMBanks; i++) {
		cache[i].clear();
	}

	cachedBankCount = 0;
}

// returns whether the bank given is in use by the memory map
bool nes_cart::isBankUsed(int index) {
	unsigned char* ptr = cache[index].ptr;

	if (ptr == nesPPU.chrPages[0] || ptr == nesPPU.chrPages[1] || ptr + 0x1000 == nesPPU.chrPages[0] || ptr + 0x1000 == nesPPU.chrPages[1])
		return true;

	for (int i = 0; i < 4 + isLowPRGROM; i++) {
		if (programBanks[i] >= 0 && programBanks[i] == cache[index].prgIndex) {
			return true;
		}
	}

	return false;
}

// finds least recently requested bank that is currently unused
int nes_cart::findOldestUnusedBank() {
	int bestBank = -1;
	for (int i = 0; i < cachedBankCount; i++) {
		if (bestBank == -1 || cache[i].request < cache[bestBank].request) {
			if (isBankUsed(i) == false) {
				bestBank = i;
			} else {
				// mark as "requested" since it obviously is still in use
				cache[i].request = requestIndex;
			}
		}
	}

	// if we have enough caching set up... this shouldn't happen
	DebugAssert(bestBank != -1);
	return bestBank;
}

// caches an 8 KB PRG bank (so index up to 2 * numPRGBanks), returns result bank memory pointer
unsigned char* nes_cart::cachePRGBank(int index) {
	if (numPRGBanks < 1) {
		return cache[0].ptr;
	}
	if (index < 0 || index >= numPRGBanks * 2) {
		index = ((index % (numPRGBanks * 2)) + (numPRGBanks * 2)) % (numPRGBanks * 2);
	}

	requestIndex++;

	// find bank index within range:
	for (int i = 0; i < cachedBankCount; i++) {
		if (cache[i].prgIndex == index) {
			cache[i].request = requestIndex;
			return cache[i].ptr;
		}
	}

	// replace smallest request with inactive memory
	int replaceIndex = findOldestUnusedBank();
	cache[replaceIndex].prgIndex = index;
	cache[replaceIndex].request = requestIndex;
	BlockRead(cache[replaceIndex].ptr, 8192, romDataOffset + 8192 * index);
	return cache[replaceIndex].ptr;
}

// caches an 8 KB CHR bank, returns result bank memory pointer
unsigned char* nes_cart::cacheCHRBank(int16* indices) {
	int chrBankTotal = numCHRBanks << 3;
	if (chrBankTotal <= 0) {
		return cache[0].ptr;
	}
	for (int i = 0; i < 8; i++) {
		if (indices[i] < 0 || indices[i] >= chrBankTotal) {
			indices[i] = (int16)(((indices[i] % chrBankTotal) + chrBankTotal) % chrBankTotal);
		}
	}

	requestIndex++;

	// find bank index within range:
	const int cacheIndex = 4096;
	for (int i = 0; i < cachedBankCount; i++) {
		if (cache[i].prgIndex == cacheIndex) {
			nes_cached_bank& bank = cache[i];
			if (bank.chrIndex[0] == indices[0] && bank.chrIndex[1] == indices[1] &&
				bank.chrIndex[2] == indices[2] && bank.chrIndex[3] == indices[3] &&
				bank.chrIndex[4] == indices[4] && bank.chrIndex[5] == indices[5] &&
				bank.chrIndex[6] == indices[6] && bank.chrIndex[7] == indices[7])
			{
				bank.request = requestIndex;
				return bank.ptr;
			}
		}
	}

	// replace smallest request entirely (no inactive memory for CHR ROM since they are copied to PPU mem directly)
	int replaceIndex = findOldestUnusedBank();
	nes_cached_bank& bank = cache[replaceIndex];
	bank.prgIndex = cacheIndex;
	bank.request = requestIndex;
	for (int32 i = 0; i < 8; i++) {
		bank.chrIndex[i] = indices[i];
		BlockRead(bank.ptr + 1024 * i, 1024, romDataOffset + 16384 * numPRGBanks + 1024 * indices[i]);
	}
	return bank.ptr;
}

// caches a single 8 KB CHR bank based on the 8 KB index, returns result bank memory pointer
unsigned char* nes_cart::cacheSingleCHRBank(int16 index) {
	int16 indices[8] = {
		index * 8 + 0, index * 8 + 1, index * 8 + 2, index * 8 + 3,
		index * 8 + 4, index * 8 + 5, index * 8 + 6, index * 8 + 7
	};

	return cacheCHRBank(indices);
}

void nes_cart::MapProgramBanks(int32 toBank, int32 cartBank, int32 numBanks) {
	DebugAssert(toBank + numBanks <= 5);

	const unsigned int addrTarget[5] = {0x80, 0xA0, 0xC0, 0xE0, 0x60};

	bool bDidRemap = false;

	for (int32 i = 0; i < numBanks; i++) {
		const int32 destBank = i + toBank;
		if (destBank < 0 || destBank >= 5) {
			continue;
		}
		ramMappedSlots &= ~(1 << destBank);
		int32 bank = cartBank + i;
		if (prgBankMask >= 0) bank &= prgBankMask;
		bank |= prgBankOuter;
		int total8 = numPRGBanks * 2;
		if (total8 > 0 && (bank < 0 || bank >= total8)) {
			bank = ((bank % total8) + total8) % total8;
		}
		if (programBanks[destBank] != bank) {
			programBanks[destBank] = bank;
			mainCPU.setMapKB(addrTarget[destBank], 8, cachePRGBank(bank));
			bDidRemap = true;
		}
	}

	if (bDidRemap) {
		// game genie codes
		for (int code = 0; code < 10; code++) {
			if (nesSettings.codes[code].isActive()) {
				unsigned int addr = nesSettings.codes[code].getEffAddr();
				uint8 setValue = nesSettings.codes[code].getSetValue();
				unsigned char* memValue = mainCPU.getNonIOMem(addr);
				if ((size_t) memValue >= 0x10000 && (nesSettings.codes[code].doCompare() == false || nesSettings.codes[code].getCmpValue() == *memValue)) {
					*memValue = setValue;
				}
			} else {
				break;
			}
		}
	}
}

void nes_cart::mapWRAMSlot(int slot, int ramBankIndex) {
	if (slot < 0 || slot > 4 || numRAMBanks < 1) {
		return;
	}
	const unsigned int addrTarget[5] = { 0x80, 0xA0, 0xC0, 0xE0, 0x60 };
	ramBankIndex = ramBankIndex % numRAMBanks;
	if (ramBankIndex < 0) ramBankIndex += numRAMBanks;
	ramMappedSlots |= (1 << slot);
	programBanks[slot] = -1;
	mainCPU.setMapKB(addrTarget[slot], 8, cache[availableROMBanks + ramBankIndex].ptr);
}

void nes_cart::CommitChrBanks() {
	DebugAssert(numCHRBanks); // should not happen with CHR RAM

	uint8* bankData = cacheCHRBank(chrBanks);

	if (bSwapChrPages) {
		nesPPU.chrPages[0] = bankData + 0x1000;
		nesPPU.chrPages[1] = bankData;
	} else {
		nesPPU.chrPages[0] = bankData;
		nesPPU.chrPages[1] = bankData + 0x1000;
	}
	
	bDirtyChrBanks = false;
}

void nes_cart::MapCharacterBanks(int32 toBank, int32 cartBank, int32 numBanks) {
	DebugAssert(toBank + numBanks <= 8);

	for (int32 i = 0; i < numBanks; i++) {
		const int32 destBank = i + toBank;
		int32 bank = cartBank + i;
		if (chrBankMask >= 0) bank &= chrBankMask;
		bank |= chrBankOuter;
		if (chrBanks[destBank] != bank) {
			chrBanks[destBank] = bank;
			bDirtyChrBanks = true;
		}
	}
}

bool nes_cart::IsMmc3FamilyMapper(int m) {
	return m == 4 || m == 37 || m == 44 || m == 45 || m == 47 || m == 49 || m == 52;
}

bool nes_cart::IRQReached() {
	if (mapper == 64) {
		if (Mapper64_IRQ_MODE == 1) {
			// set next IRQ breakpoint
			Mapper64_IRQ_CLOCKS = mainCPU.irqClock[0] + Mapper64_IRQ_COUNT + 4;
			if (Mapper64_IRQ_ENABLE) {
				mainCPU.setIRQ(0, Mapper64_IRQ_CLOCKS);
				return true;
			}

			mainCPU.ackIRQ(0);
			return false;
		}
	}

	if (IsMmc3FamilyMapper(mapper)) {
		MMC3_IRQ_LATCH = 0;
	}

	// level-triggered IRQ sources keep line asserted until software acknowledges via mapper register
	if (mapper == 5 || (mapper >= 21 && mapper <= 26) || mapper == 73) {
		if (MapperIrqAsserted()) {
			mainCPU.setIRQ(0, mainCPU.clocks + 4);
			return true;
		}
		mainCPU.ackIRQ(0);
		return false;
	}

	if (mapper == 16 || mapper == 159) {
		MapperIrqDropOnAck();
		mainCPU.ackIRQ(0);
		return true;
	}

	if (mapper == 67) {
		Mapper67_IRQ_Counter = 0xFFFF;
		Mapper67_IRQ_Enable = 0;
		return true;
	}

	if (mapper == 69) {
		if ((Mapper69_IRQCONTROL & 0x1) == 0) {
			mainCPU.ackIRQ(0);
			return false;
		}
	}

	// by default disable IRQ
	mainCPU.ackIRQ(0);

	return true;
}

void nes_cart::rollbackClocks(unsigned int clockCount) {
	if (IsMmc3FamilyMapper(mapper)) {
		MMC3_IRQ_LASTSET -= clockCount;
	} else if (mapper == 16 || mapper == 159 || (mapper >= 21 && mapper <= 26) || mapper == 73) {
		MapperClockRollback(clockCount);
	} else if (mapper == 64) {
		if (Mapper64_IRQ_CLOCKS) {
			Mapper64_IRQ_CLOCKS -= clockCount;
		}
	} else if (mapper == 67) {
		Mapper67_IRQ_LastSet -= clockCount;
	} else if (mapper == 69) {
		if (Mapper69_LASTCOUNTERCLK) {
			Mapper69_LASTCOUNTERCLK -= clockCount;
		}
	}
}

static uint8 mmc5ZeroName[1024];

bool nes_cart::MMC5_IndependentSpriteMode() const {
	return mmc5.active && (mmc5.ppuCtrl & PPUCTRL_SPRSIZE) && (mmc5.ppuMask & 0x18) == 0x18;
}

bool nes_cart::MMC5_SubstitutionsEnabled() const {
	return mmc5.active && (mmc5.ppuMask & 0x18) == 0x18;
}

void nes_cart::MMC5_MonitorPPUCTRL(uint8 value) {
	mmc5.ppuCtrl = value;
	if (mapper == 5) MMC5_SyncChrSets();
}

void nes_cart::MMC5_MonitorPPUMASK(uint8 value) {
	mmc5.ppuMask = value;
	if (mapper == 5) MMC5_SyncChrSets();
}

uint8* nes_cart::MMC5_ChrPointer(int bank1K, int offset) {
	if (!numCHRBanks) {
		return nesPPU.chrPages[0] + ((bank1K & 7) << 10) + offset;
	}
	int count = numCHRBanks * 8;
	bank1K %= count;
	if (bank1K < 0) bank1K += count;
	int fileOffset = romDataOffset + 16384 * numPRGBanks + bank1K * 1024 + offset;
	return blocks[fileOffset >> 12] + (fileOffset & 0xFFF);
}

uint8* nes_cart::MMC5_NametablePointer(unsigned int address) {
	unsigned int off = address & 0x3FF;
	int nt = (address >> 10) & 3;
	int sel = (registers[7] >> (nt * 2)) & 3;
	if (sel <= 1) {
		return &nesPPU.nameTables[sel].table[off];
	}
	if (sel == 2) {
		if (mmc5.exramMode <= 1) return &mmc5.exram[off];
		return &mmc5ZeroName[off];
	}
	if (mmc5.exramMode == 1) return &mmc5.exram[off];
	static uint8 fillName[1024];
	if (off < 960) {
		memset(fillName, (uint8)registers[8], 960);
		uint8 attr = (uint8)(registers[9] & 3);
		uint8 rep = attr | (attr << 2) | (attr << 4) | (attr << 6);
		memset(fillName + 960, rep, 64);
	}
	return &fillName[off];
}