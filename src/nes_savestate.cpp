
#include "platform.h"
#include "debug.h"
#include "nes.h"
#include "mappers.h"
#include "settings.h"
#include "imageDraw.h"
#include "calctype/fonts/arial_small/arial_small.h"

#include "tmu.h"

static int timerPauseDepth = 0;
static bool timerWasRunning = false;

static void pauseUserTimer() {
	if (timerPauseDepth++ == 0) {
		timerWasRunning = (REG_TMU_TSTR & (1 << 1)) != 0;
		if (timerWasRunning) {
			REG_TMU_TSTR &= ~(1 << 1);
		}
	}
}

static void resumeUserTimer() {
	if (--timerPauseDepth == 0) {
		if (timerWasRunning) {
			REG_TMU_TSTR |= (1 << 1);
		}
	}
}

struct TimerPauseGuard {
	TimerPauseGuard() { pauseUserTimer(); }
	~TimerPauseGuard() { resumeUserTimer(); }
};

// save state support is designed to be partially compatible with FCEUX, provided the states
// from FCEUX are uncompressed

#pragma pack(push,1)
struct FCEUX_Header {
	uint8 FCS[3];
	uint8 OldVersion;
	uint32 Size;
	uint32 NewVersion;
	uint32 CompressedSize;
};
struct FCEUX_SectionHeader {
	uint8 sectionType;
	uint32 sectionSize;
};
struct FCEUX_ChunkHeader {
	char chunkName[4];
	uint32 chunkSize;
};
#pragma pack(pop)

enum SectionTypes {
	ST_CPU = 1,
	ST_CPUC = 2,
	ST_PPU = 3,
	ST_CTLR = 4,
	ST_SND = 5,
	ST_EXTRA = 16
};

enum SaveStateError {
	SSE_NoError,
	SSE_BadData,
	SSE_Compressed
};

static int32 progressTotal = 0;
static int32 progressDone = 0;
static int progressLastPercent = -1;
static bool progressActive = false;

#define STATE_MAX_FILE_SIZE 131072

extern unsigned char curStrobe;
extern unsigned int buttonMarch1;
extern unsigned int buttonMarch2;

static uint32 ReadLe32(const uint8* p) {
	return (uint32)p[0] | ((uint32)p[1] << 8) | ((uint32)p[2] << 16) | ((uint32)p[3] << 24);
}

static void PackLe32(uint8* buf, int& pos, uint32 v) {
	buf[pos++] = v & 0xFF;
	buf[pos++] = (v >> 8) & 0xFF;
	buf[pos++] = (v >> 16) & 0xFF;
	buf[pos++] = (v >> 24) & 0xFF;
}

static void PackPulseState(uint8* buf, int& pos, nes_apu_pulse& p) {
	PackLe32(buf, pos, p.mixOffset);
	PackLe32(buf, pos, p.rawPeriod);
	PackLe32(buf, pos, p.lengthCounter);
	PackLe32(buf, pos, p.dutyCycle);
	PackLe32(buf, pos, p.enableLengthCounter);
	PackLe32(buf, pos, p.constantVolume);
	PackLe32(buf, pos, p.envelopeVolume);
	PackLe32(buf, pos, p.envelopePeriod);
	PackLe32(buf, pos, p.envelopeCounter);
	PackLe32(buf, pos, p.useConstantVolume);
	PackLe32(buf, pos, p.sweepEnabled);
	PackLe32(buf, pos, p.sweepCounter);
	PackLe32(buf, pos, p.sweepTargetPeriod);
	PackLe32(buf, pos, p.sweepPeriod);
	PackLe32(buf, pos, p.sweepNegate);
	PackLe32(buf, pos, p.sweepBarrelShift);
	PackLe32(buf, pos, p.sweepTwosComplement);
}

static void UnpackPulseState(const uint8* data, int& pos, nes_apu_pulse& p) {
	p.mixOffset = ReadLe32(data + pos); pos += 4;
	p.rawPeriod = ReadLe32(data + pos); pos += 4;
	p.lengthCounter = ReadLe32(data + pos); pos += 4;
	p.dutyCycle = ReadLe32(data + pos); pos += 4;
	p.enableLengthCounter = ReadLe32(data + pos) != 0; pos += 4;
	p.constantVolume = ReadLe32(data + pos); pos += 4;
	p.envelopeVolume = ReadLe32(data + pos); pos += 4;
	p.envelopePeriod = ReadLe32(data + pos); pos += 4;
	p.envelopeCounter = ReadLe32(data + pos); pos += 4;
	p.useConstantVolume = ReadLe32(data + pos) != 0; pos += 4;
	p.sweepEnabled = ReadLe32(data + pos) != 0; pos += 4;
	p.sweepCounter = ReadLe32(data + pos); pos += 4;
	p.sweepTargetPeriod = ReadLe32(data + pos); pos += 4;
	p.sweepPeriod = ReadLe32(data + pos); pos += 4;
	p.sweepNegate = ReadLe32(data + pos) != 0; pos += 4;
	p.sweepBarrelShift = ReadLe32(data + pos); pos += 4;
	p.sweepTwosComplement = ReadLe32(data + pos) != 0; pos += 4;
}

static int PackApuState(uint8* buf) {
	int pos = 0;
	PackPulseState(buf, pos, nesAPU.pulse1);
	PackPulseState(buf, pos, nesAPU.pulse2);
	PackLe32(buf, pos, nesAPU.triangle.mixOffset);
	PackLe32(buf, pos, nesAPU.triangle.rawPeriod);
	PackLe32(buf, pos, nesAPU.triangle.lengthCounter);
	PackLe32(buf, pos, nesAPU.triangle.linearCounter);
	PackLe32(buf, pos, nesAPU.triangle.linearPeriod);
	PackLe32(buf, pos, nesAPU.triangle.enableLengthCounter);
	PackLe32(buf, pos, nesAPU.triangle.reloadLinearCounter);
	PackLe32(buf, pos, nesAPU.noise.shiftRegister);
	PackLe32(buf, pos, nesAPU.noise.clocks);
	PackLe32(buf, pos, nesAPU.noise.samplesPerPeriod);
	PackLe32(buf, pos, nesAPU.noise.noiseMode);
	PackLe32(buf, pos, nesAPU.noise.lengthCounter);
	PackLe32(buf, pos, nesAPU.noise.enableLengthCounter);
	PackLe32(buf, pos, nesAPU.noise.constantVolume);
	PackLe32(buf, pos, nesAPU.noise.envelopeVolume);
	PackLe32(buf, pos, nesAPU.noise.envelopePeriod);
	PackLe32(buf, pos, nesAPU.noise.envelopeCounter);
	PackLe32(buf, pos, nesAPU.noise.useConstantVolume);
	PackLe32(buf, pos, nesAPU.dmc.output);
	PackLe32(buf, pos, nesAPU.dmc.clocks);
	PackLe32(buf, pos, nesAPU.dmc.sampleBuffer);
	PackLe32(buf, pos, nesAPU.dmc.bitCount);
	PackLe32(buf, pos, nesAPU.dmc.silentFlag);
	PackLe32(buf, pos, nesAPU.dmc.curSampleAddress);
	PackLe32(buf, pos, nesAPU.dmc.remainingLength);
	PackLe32(buf, pos, nesAPU.dmc.samplesPerPeriod);
	PackLe32(buf, pos, nesAPU.dmc.sampleAddress);
	PackLe32(buf, pos, nesAPU.dmc.length);
	PackLe32(buf, pos, nesAPU.dmc.irqEnabled);
	PackLe32(buf, pos, nesAPU.dmc.loop);
	PackLe32(buf, pos, nesAPU.cycle);
	PackLe32(buf, pos, nesAPU.mode);
	PackLe32(buf, pos, nesAPU.inhibitIRQ);
	return pos;
}

static void UnpackApuState(const uint8* data) {
	int pos = 0;
	UnpackPulseState(data, pos, nesAPU.pulse1);
	UnpackPulseState(data, pos, nesAPU.pulse2);
	nesAPU.triangle.mixOffset = ReadLe32(data + pos); pos += 4;
	nesAPU.triangle.rawPeriod = ReadLe32(data + pos); pos += 4;
	nesAPU.triangle.lengthCounter = ReadLe32(data + pos); pos += 4;
	nesAPU.triangle.linearCounter = ReadLe32(data + pos); pos += 4;
	nesAPU.triangle.linearPeriod = ReadLe32(data + pos); pos += 4;
	nesAPU.triangle.enableLengthCounter = ReadLe32(data + pos) != 0; pos += 4;
	nesAPU.triangle.reloadLinearCounter = ReadLe32(data + pos) != 0; pos += 4;
	nesAPU.noise.shiftRegister = ReadLe32(data + pos); pos += 4;
	nesAPU.noise.clocks = ReadLe32(data + pos); pos += 4;
	nesAPU.noise.samplesPerPeriod = ReadLe32(data + pos); pos += 4;
	nesAPU.noise.noiseMode = ReadLe32(data + pos); pos += 4;
	nesAPU.noise.lengthCounter = ReadLe32(data + pos); pos += 4;
	nesAPU.noise.enableLengthCounter = ReadLe32(data + pos) != 0; pos += 4;
	nesAPU.noise.constantVolume = ReadLe32(data + pos); pos += 4;
	nesAPU.noise.envelopeVolume = ReadLe32(data + pos); pos += 4;
	nesAPU.noise.envelopePeriod = ReadLe32(data + pos); pos += 4;
	nesAPU.noise.envelopeCounter = ReadLe32(data + pos); pos += 4;
	nesAPU.noise.useConstantVolume = ReadLe32(data + pos) != 0; pos += 4;
	nesAPU.dmc.output = ReadLe32(data + pos); pos += 4;
	nesAPU.dmc.clocks = ReadLe32(data + pos); pos += 4;
	nesAPU.dmc.sampleBuffer = ReadLe32(data + pos); pos += 4;
	nesAPU.dmc.bitCount = ReadLe32(data + pos); pos += 4;
	nesAPU.dmc.silentFlag = ReadLe32(data + pos) != 0; pos += 4;
	nesAPU.dmc.curSampleAddress = ReadLe32(data + pos); pos += 4;
	nesAPU.dmc.remainingLength = ReadLe32(data + pos); pos += 4;
	nesAPU.dmc.samplesPerPeriod = ReadLe32(data + pos); pos += 4;
	nesAPU.dmc.sampleAddress = ReadLe32(data + pos); pos += 4;
	nesAPU.dmc.length = ReadLe32(data + pos); pos += 4;
	nesAPU.dmc.irqEnabled = ReadLe32(data + pos) != 0; pos += 4;
	nesAPU.dmc.loop = ReadLe32(data + pos) != 0; pos += 4;
	nesAPU.cycle = ReadLe32(data + pos); pos += 4;
	nesAPU.mode = ReadLe32(data + pos); pos += 4;
	nesAPU.inhibitIRQ = ReadLe32(data + pos) != 0; pos += 4;
}

static int progressNest = 0;

void beginProgress(int32 total) {
	if (progressNest++ > 0) {
		progressTotal += total;
		return;
	}

	progressTotal = total;
	progressDone = 0;
	progressLastPercent = 0;
	progressActive = total > 0;
	if (progressActive) {
		renderProgressBar(0);
	}
}

void advanceProgress(int32 bytes) {
	if (!progressActive) {
		return;
	}

	progressDone += bytes;
	int percent = progressTotal > 0 ? (int)((long long)progressDone * 100 / progressTotal) : 0;
	if (percent > 100) percent = 100;
	if (percent != progressLastPercent) {
		progressLastPercent = percent;
		renderProgressBar(percent);
	}
}

void endProgress() {
	if (progressNest > 0 && --progressNest == 0 && progressActive) {
		progressActive = false;
		clearProgressBar();
	}
}

#define HandleSubsection(SectionName, SubsectionName, ExpectedSize) \
	if (strcmp(name, #SubsectionName) == 0) { \
		if (size != ExpectedSize) { OutputLog("      Bad Size!");  hasError = SSE_BadData; return false; } \
		Read_##SectionName##_##SubsectionName(data, size); return true; \
	}

struct FCEUX_File {
	int32 fileID;
	SaveStateError hasError;
	int32 Size;
	int32 Version;
	int32 WritingToSection;
	int32 SectionSizes[32];
	uint8* memBuf;
	uint32 memPos;
	const uint8* memReadBuf;
	uint32 memReadPos;
	uint32 memReadSize;

	FCEUX_File(int withFileID) : fileID(withFileID), hasError(SSE_NoError), memBuf(NULL), memPos(0), memReadBuf(NULL), memReadPos(0), memReadSize(0) {
		memset(SectionSizes, 0, sizeof(SectionSizes));
	}

	void WriteRaw(const void* data, uint32 size) {
		if (memBuf) {
			memcpy(memBuf + memPos, data, size);
			memPos += size;
			advanceProgress(size);
		} else if (fileID) {
			Bfile_WriteFile_OS(fileID, data, size);
		}
	}

	bool ReadRaw(void* data, uint32 size) {
		if (memReadBuf) {
			if (size > memReadSize - memReadPos) {
				return false;
			}
			memcpy(data, memReadBuf + memReadPos, size);
			memReadPos += size;
			return true;
		}
		return Bfile_ReadFile_OS(fileID, data, size, -1) == (int)size;
	}

	// file size is Size value + header size
	int32 GetFileSize() {
		return Size + sizeof(FCEUX_Header);
	}

	bool ReadHeader() {
		DebugAssert(sizeof(FCEUX_Header) == 16);
		FCEUX_Header header;
		if (!ReadRaw(&header, sizeof(header))) {
			return false;
		}
		EndianSwap_Little(header.Size);
		EndianSwap_Little(header.NewVersion);
		if (header.FCS[0] != 'F' || header.FCS[1] != 'C' || header.FCS[2] != 'S') {
			return false;
		}
		Size = header.Size;
		Version = header.NewVersion;
		OutputLog("FCEUX savestate: Version %d, Size %u\n", Version, Size);

		if (header.CompressedSize && header.CompressedSize != 0xFFFFFFFF) {
			OutputLog("Compressed Savestate, not supported\n");
			hasError = SSE_Compressed;
			return false;
		}

		return true;
	}

	bool ReadSection(void* scratchMem) {
		if (memReadBuf && memReadPos >= memReadSize) {
			return false;
		}

		FCEUX_SectionHeader header;
		if (!ReadRaw(&header, sizeof(header))) {
			if (memReadBuf) {
				hasError = SSE_BadData;
			}
			return false;
		}
		EndianSwap_Little(header.sectionSize);
		advanceProgress(sizeof(FCEUX_SectionHeader));

		uint32 remaining = memReadBuf ? (memReadSize - memReadPos) : header.sectionSize;
		if (header.sectionSize > remaining) {
			hasError = SSE_BadData;
			return false;
		}

		if (header.sectionType == 8) {
			OutputLog("  Skipping load of state section '%d', %u bytes\n", header.sectionType, header.sectionSize);
			if (memReadBuf) {
				memReadPos += header.sectionSize;
			} else {
				int32 tell = Bfile_TellFile_OS(fileID);
				Bfile_SeekFile_OS(fileID, tell + header.sectionSize);
			}
			advanceProgress(header.sectionSize);
			return true;
		}

		OutputLog("  Loading state section '%d', %u bytes\n", header.sectionType, header.sectionSize);
		int32 sizeLeft = header.sectionSize;
		while (sizeLeft > 0) {
			if (sizeLeft < (int32)sizeof(FCEUX_ChunkHeader)) {
				hasError = SSE_BadData;
				return false;
			}
			FCEUX_ChunkHeader chunkHeader;
			if (!ReadRaw(&chunkHeader, sizeof(chunkHeader))) {
				hasError = SSE_BadData;
				return false;
			}
			EndianSwap_Little(chunkHeader.chunkSize);
			advanceProgress(sizeof(FCEUX_ChunkHeader));

			if ((uint32)sizeLeft < sizeof(chunkHeader) + chunkHeader.chunkSize) {
				hasError = SSE_BadData;
				return false;
			}

			char chunkName[5] = { 0 };
			memcpy(chunkName, chunkHeader.chunkName, 4);
			OutputLog("    Chunk '%s', %d bytes\n", chunkName, chunkHeader.chunkSize);

			uint8* chunkData = (uint8*)scratchMem;
			if (memReadBuf) {
				if (chunkHeader.chunkSize > memReadSize - memReadPos) {
					hasError = SSE_BadData;
					return false;
				}
				chunkData = (uint8*)(memReadBuf + memReadPos);
				memReadPos += chunkHeader.chunkSize;
			} else {
				if (chunkHeader.chunkSize > 8192 || !ReadRaw(scratchMem, chunkHeader.chunkSize)) {
					hasError = SSE_BadData;
					return false;
				}
			}
			advanceProgress(chunkHeader.chunkSize);

			if (!ReadStateChunk(header.sectionType, chunkName, chunkData, chunkHeader.chunkSize)) {
				hasError = SSE_BadData;
				return false;
			}

			sizeLeft -= sizeof(chunkHeader) + chunkHeader.chunkSize;
		}
		OutputLog("  End section '%d'\n", header.sectionType);

		return true;
	}

	bool ReadStateChunk(int32 headerType, const char* name, uint8* data, uint32 size) {
		switch (headerType) {
			case ST_CPU:
			{
				HandleSubsection(ST_CPU, PC, 2);
				HandleSubsection(ST_CPU, A, 1);
				HandleSubsection(ST_CPU, P, 1);
				HandleSubsection(ST_CPU, X, 1);
				HandleSubsection(ST_CPU, Y, 1);
				HandleSubsection(ST_CPU, S, 1);
				HandleSubsection(ST_CPU, RAM, 0x800);
				break;
			}
			case ST_PPU:
			{
				HandleSubsection(ST_PPU, NTAR, 0x800);
				HandleSubsection(ST_PPU, PRAM, 32);
				HandleSubsection(ST_PPU, SPRA, 0x100);
				HandleSubsection(ST_PPU, PPUR, 4);
				HandleSubsection(ST_PPU, XOFF, 1);
				HandleSubsection(ST_PPU, VTOG, 1);
				HandleSubsection(ST_PPU, VTGL, 1);
				HandleSubsection(ST_PPU, RADD, 2);
				HandleSubsection(ST_PPU, TADD, 2);
				HandleSubsection(ST_PPU, VBUF, 1);
				HandleSubsection(ST_PPU, PGEN, 1);
				break;
			}
			case ST_EXTRA:
			{
				if (name[0] == 'W' && name[1] == 'R' && name[2] >= '1' && name[2] <= '7' && name[3] == 0) {
					int bank = name[2] - '0';
					if (size != 0x2000) {
						hasError = SSE_BadData;
						return false;
					}
					if (bank < nesCart.numRAMBanks) {
						memcpy(nesCart.cache[nesCart.availableROMBanks + bank].ptr, data, 0x2000);
					}
					return true;
				}
				HandleSubsection(ST_EXTRA, WRAM, 0x2000);
				HandleSubsection(ST_EXTRA, CHRR, 0x2000);
				// MMC1
				HandleSubsection(ST_EXTRA, DREG, 4);
				HandleSubsection(ST_EXTRA, BFFR, 1);
				HandleSubsection(ST_EXTRA, BFRS, 1);
				// AOROM / UNROM / CNROM / GXROM
				HandleSubsection(ST_EXTRA, LATC, 1);
				// MMC3 / RAMBO-1 / SUNSOFT-5 / BNROM
				if (nesCart.mapper == 64) {
					HandleSubsection(ST_EXTRA, REGS, 11);
				} else if (nesCart.mapper == 67 || nesCart.mapper == 68) {
					HandleSubsection(ST_EXTRA, REGS, 9);
				} else if (nesCart.mapper == 69) {
					HandleSubsection(ST_EXTRA, REGS, 84);
				} else if (nesCart.mapper == 34) {
					HandleSubsection(ST_EXTRA, REGS, 3);
				} else {
					HandleSubsection(ST_EXTRA, REGS, 8);
				}
				HandleSubsection(ST_EXTRA, CMD, 1);
				HandleSubsection(ST_EXTRA, CMDR, 1);
				HandleSubsection(ST_EXTRA, A000, 1);
				HandleSubsection(ST_EXTRA, IRQR, 1);
				HandleSubsection(ST_EXTRA, IRQC, 1);
				HandleSubsection(ST_EXTRA, IRQL, 1);
				HandleSubsection(ST_EXTRA, IRQA, 1);
				HandleSubsection(ST_EXTRA, RMOD, 1);
				HandleSubsection(ST_EXTRA, IRQM, 1);
				// MMC2 / AVE
				if (nesCart.mapper == 79) {
					HandleSubsection(ST_EXTRA, CREG, 1);
				} else {
					HandleSubsection(ST_EXTRA, CREG, 4);
				}
				HandleSubsection(ST_EXTRA, PREG, 1);
				HandleSubsection(ST_EXTRA, MIRR, 1);
				HandleSubsection(ST_EXTRA, LAT0, 1);
				HandleSubsection(ST_EXTRA, LAT1, 1);
				// Nanjing
				HandleSubsection(ST_EXTRA, STB, 1);
				HandleSubsection(ST_EXTRA, TRG, 1);
				HandleSubsection(ST_EXTRA, MREG, 128);
				HandleSubsection(ST_EXTRA, EXRM, 1032);
				HandleSubsection(ST_EXTRA, PBOUT, 16);
				HandleSubsection(ST_EXTRA, BNKS, 56);
				HandleSubsection(ST_EXTRA, CPUS, 52);
				HandleSubsection(ST_EXTRA, APUX, 268);
				HandleSubsection(ST_EXTRA, EEPR, 256);

				break;
			}
		}

		OutputLog("      (ignored) ");
		if (size <= 8) {
			for (uint32 i = 0; i < size; i++) {
				OutputLog("%02X ", data[i]);
			}
		}
		OutputLog("\n");
		return true;
	}

	inline void Read_ST_CPU_PC(uint8* data, uint32 size) {
		mainCPU.PC = data[0] + (data[1] << 8);
	}

	inline void Read_ST_CPU_A(uint8* data, uint32 size) {
		mainCPU.A = data[0];
	}

	inline void Read_ST_CPU_P(uint8* data, uint32 size) {
		mainCPU.P = data[0];
		mainCPU.resolveFromP();
	}

	inline void Read_ST_CPU_X(uint8* data, uint32 size) {
		mainCPU.X = data[0];
	}

	inline void Read_ST_CPU_Y(uint8* data, uint32 size) {
		mainCPU.Y = data[0];
	}

	inline void Read_ST_CPU_S(uint8* data, uint32 size) {
		mainCPU.SP = data[0];
	}

	inline void Read_ST_CPU_RAM(uint8* data, uint32 size) {
		memcpy(&mainCPU.RAM[0], data, 0x800);
	}

	// nametable RAM
	inline void Read_ST_PPU_NTAR(uint8* data, uint32 size) {
		nes_nametable* curTable = nesPPU.nameTables;
		while (size) {
			memcpy(curTable, data, 0x400);
			data += 0x400;
			size -= 0x400;
			curTable++;
		}
	}

	// palette memory
	inline void Read_ST_PPU_PRAM(uint8* data, uint32 size) {
		memcpy(nesPPU.palette, data, 32);
		nesPPU.dirtyPalette = true;
	}

	// sprite memory
	inline void Read_ST_PPU_SPRA(uint8* data, uint32 size) {
		memcpy(nesPPU.oam, data, 0x100);
		nesPPU.dirtyOAM = true;
	}

	// ppu registers
	inline void Read_ST_PPU_PPUR(uint8* data, uint32) {
		nesPPU.PPUCTRL = data[0];
		nesPPU.PPUMASK = data[1];
		nesPPU.PPUSTATUS = data[2];
		nesPPU.OAMADDR = data[3];

		nesPPU.memoryMap[2] = data[2];
		nesPPU.memoryMap[4] = data[3];
	}

	inline void Read_ST_PPU_XOFF(uint8* data, uint32) {
		nesPPU.SCROLLX = data[0];
	}

	inline void Read_ST_PPU_VTGL(uint8* data, uint32 size) {
		Read_ST_PPU_VTOG(data, size);
	}
	inline void Read_ST_PPU_VTOG(uint8* data, uint32) {
		nesPPU.writeToggle = data[0] ? 1 : 0;
	}

	inline void Read_ST_PPU_RADD(uint8* data, uint32) {
		nesPPU.ADDRLO = data[0];
		nesPPU.ADDRHI = data[1];
	}

	inline void Read_ST_PPU_TADD(uint8* data, uint32) {
		// unused
	}

	inline void Read_ST_PPU_VBUF(uint8* data, uint32) {
		nesPPU.memoryMap[7] = data[0];
	}

	inline void Read_ST_PPU_PGEN(uint8* data, uint32) {
		// set latched values
		nesPPU.memoryMap[0] = data[0];
		nesPPU.memoryMap[1] = data[0];
		nesPPU.memoryMap[3] = data[0];
		nesPPU.memoryMap[5] = data[0];
		nesPPU.memoryMap[6] = data[0];
	}

	inline void Read_ST_EXTRA_WRAM(uint8* data, uint32 size) {
		nesCart.readState_WRAM(data);
	}

	void Read_ST_EXTRA_CHRR(uint8* data, uint32 size) {
		if (nesCart.numCHRBanks == 0) {
			if (nesCart.mapper == 185) {
				if (nesCart.registers[2] > 0) {
					memcpy(nesCart.cache[nesCart.registers[2]].ptr, data, 0x2000);
				}
			} else {
				memcpy(nesPPU.chrPages[0], data, 0x1000);
				memcpy(nesPPU.chrPages[1], data + 0x1000, 0x1000);
			}
		}
	}

	void Read_ST_EXTRA_DREG(uint8* data, uint32 size) {
		// MMC1
		if (nesCart.mapper == 1) {
			// data[0] is the MMC1 control register

			// Mirror mode
			switch (data[0] & 3) {
				case 0:
					nesPPU.setMirrorType(nes_mirror_type::MT_SINGLE);
					break;
				case 1:
					nesPPU.setMirrorType(nes_mirror_type::MT_SINGLE_UPPER);
					break;
				case 2:
					nesPPU.setMirrorType(nes_mirror_type::MT_VERTICAL);
					break;
				case 3:
					nesPPU.setMirrorType(nes_mirror_type::MT_HORIZONTAL);
					break;
			}

			// PRG BANKS
			unsigned int PRGBankMode = (data[0] & 0x0C) >> 2;
			MMC1_PRG_BANK_MODE = PRGBankMode;

			uint8 selectedPRGBlock = 0;
			if (nesCart.numPRGBanks >= 0x10) {
				selectedPRGBlock = (data[1] & 0x10);
			}
			uint8 prgBank = (data[3] & 0xF) | selectedPRGBlock;
			switch (PRGBankMode) {
			case 0:
			case 1:
				// 32 kb mode
				prgBank &= 0xFE;
				MMC1_PRG_BANK_1 = prgBank * 2;
				MMC1_PRG_BANK_2 = prgBank * 2 + 2;
				break;
			case 2:
				// fixed lower
				MMC1_PRG_BANK_1 = selectedPRGBlock * 2;
				MMC1_PRG_BANK_2 = prgBank * 2;
				break;
			case 3:
				// fixed upper
				MMC1_PRG_BANK_1 = prgBank * 2;
				MMC1_PRG_BANK_2 = (((nesCart.numPRGBanks - 1) & 0xF) | selectedPRGBlock) * 2;
				break;
			}

			// CHR BANKS : MMC1_CHR_BANK_MODE indicates 4 KB mode:
			MMC1_CHR_BANK_MODE = (data[0] & 0x10) ? 1 : 0;
			if (MMC1_CHR_BANK_MODE) {
				// DRegs 1 and 2 for each character selection in 4KB
				nesCart.MapCharacterBanks(0, data[1] * 4, 4);
				nesCart.MapCharacterBanks(4, data[2] * 4, 4);
			} else if (nesCart.numCHRBanks) {
				// 8 KB mode
				nesCart.MapCharacterBanks(0, data[1] * 4, 8);
			}

			// ram enable
			nesCart.MMC1_SetRAMBank(data[3] & 0x10);
		}
	}

	void Read_ST_EXTRA_BFFR(uint8* data, uint32 size) {
		// MMC1
		if (nesCart.mapper == 1) {
			// Buffer
			MMC1_SHIFT_VALUE = data[0];
		}
	}

	void Read_ST_EXTRA_BFRS(uint8* data, uint32 size) {
		// MMC1
		if (nesCart.mapper == 1) {
			// Buffer shift
			MMC1_SHIFT_BIT = data[0];
		}
	}

	void Read_ST_EXTRA_LATC(uint8* data, uint32 size) {
		// UNROM
		if (nesCart.mapper == 2) {
			nesCart.MapProgramBanks(0, data[0] * 2, 2);
		}
		// CNROM
		else if (nesCart.mapper == 3) {
			CNROM_CUR_CHR_BANK = data[0];
			nesCart.MapCharacterBanks(0, data[0] * 8, 8);
		}
		// AOROM
		else if (nesCart.mapper == 7) {
			uint8 nameTable = (data[0] >> 4) & 1;
			uint8 prgBank = data[0] & 0xF;
			AOROM_CUR_NAMETABLE = nameTable;
			nesCart.MapProgramBanks(0, prgBank * 4, 4);
		}
		// ColourDreams
		else if (nesCart.mapper == 11) {
			unsigned int prg = (data[0] & 0x0F) * 4;
			unsigned int chr = (data[0] & 0xF0) >> 4;
			prg &= nesCart.numPRGBanks - 1;
			nesCart.MapProgramBanks(0, prg, 4);
			Mapper11_PRG_SELECT = prg;
			nesCart.MapCharacterBanks(0, chr * 8, 8);
			Mapper11_CHR_SELECT = chr;
		}
		// GXROM
		else if (nesCart.mapper == 66 || nesCart.mapper == 140) {
			int prg = (((data[0] & 0x30) >> 4) * 4) & (nesCart.numPRGBanks * 2 - 1);
			int chr = (data[0] & 3) * 8;

			nesCart.MapProgramBanks(0, prg, 4);
			nesCart.MapCharacterBanks(0, chr, 8);
		}
	}

	void Read_ST_EXTRA_REGS(uint8* data, uint32 size) {
		// MMC3
		if (nesCart.mapper == 4) {
			// internal MMC3 registers:
			for (int32 r = 0; r < 8; r++) {
				MMC3_BANK_REG[r] = data[r];
			}
		}
		// RAMBO-1
		else if (nesCart.mapper == 64) {
			// internal Rambo-1 registers:
			for (int32 r = 1; r <= 11; r++) {
				nesCart.registers[r] = data[r-1];
			}
		}
		// Sunsoft 3/4 (not FCEUX compatible)
		else if (nesCart.mapper == 67) {
			// internal Sunsoft3/4 registers:
			for (int32 r = 0; r < 9; r++) {
				nesCart.registers[r] = data[r];
			}
		}
		// Nanjing
		else if (nesCart.mapper == 163) {
			// internal Mapper 163 registers
			for (int32 r = 0; r < 8; r++) {
				Mapper163_REG[r] = data[r];
			}
		}
		// Sunsoft-5
		else if (nesCart.mapper == 69) {
			uint32 regs[21];
			memcpy(regs, data, 84);
			for (int32 r = 0; r < 21; r++) {
				EndianSwap_Big(regs[r]);
				nesCart.registers[r] = regs[r];
			}
		}
		// BNROM
		else if (nesCart.mapper == 34) {
			Mapper34_PRG_BANK = data[0];
			Mapper34_CHR1 = data[1];
			Mapper34_CHR2 = data[2];
		}
	}

	void Read_ST_EXTRA_CMD(uint8* data, uint32 size) {
		// MMC3
		if (nesCart.mapper == 4) {
			MMC3_BANK_SELECT = data[0];
		}
	}

	void Read_ST_EXTRA_CMDR(uint8* data, uint32 size) {
		// RAMBO-1
		if (nesCart.mapper == 64) {
			Mapper64_BANK_SELECT = data[0];
		}
	}

	void Read_ST_EXTRA_A000(uint8* data, uint32 size) {
		// MMC3 
		if (nesCart.mapper == 4) {
			// A000 write (mapper select)
			if (nesPPU.mirror != nes_mirror_type::MT_4PANE) {
				if (data[0] & 1) {
					nesPPU.setMirrorType(nes_mirror_type::MT_HORIZONTAL);
				} else {
					nesPPU.setMirrorType(nes_mirror_type::MT_VERTICAL);
				}
			}
		}
	}

	void Read_ST_EXTRA_IRQR(uint8* data, uint32 size) {
		// MMC3
		if (nesCart.mapper == 4) {
			MMC3_IRQ_RELOAD = data[0];
		}
	}

	void Read_ST_EXTRA_IRQC(uint8* data, uint32 size) {
		// MMC3
		if (nesCart.mapper == 4) {
			MMC3_IRQ_COUNTER = data[0];
		}
		// RAMBO-1
		else if (nesCart.mapper == 64) {
			Mapper64_IRQ_COUNT = data[0];
		}
	}

	void Read_ST_EXTRA_IRQL(uint8* data, uint32 size) {
		// MMC3
		if (nesCart.mapper == 4) {
			MMC3_IRQ_LATCH = data[0];
		}
		// RAMBO-1
		else if (nesCart.mapper == 64) {
			Mapper64_IRQ_LATCH = data[0];
		}
	}

	void Read_ST_EXTRA_IRQA(uint8* data, uint32 size) {
		// MMC3
		if (nesCart.mapper == 4) {
			MMC3_IRQ_ENABLE = data[0];
		}
		// RAMBO-1
		else if (nesCart.mapper == 64) {
			Mapper64_IRQ_ENABLE = data[0];
		}
	}

	void Read_ST_EXTRA_IRQM(uint8* data, uint32 size) {
		// RAMBO-1
		if (nesCart.mapper == 64) {
			Mapper64_IRQ_MODE = data[0];
		}
	}

	void Read_ST_EXTRA_CREG(uint8* data, uint32 size) {
		// MMC2 / MMC4
		if (nesCart.mapper == 9 || nesCart.mapper == 10) {
			MMC2_CHR_LOW_FD = data[0];
			MMC2_CHR_LOW_FE = data[1];
			MMC2_CHR_HIGH_FD = data[2];
			MMC2_CHR_HIGH_FE = data[3];
		}
		// AVE
		else if (nesCart.mapper == 79) {
			Mapper79_CONTROL_CHAR = data[0];
		}
	}

	void Read_ST_EXTRA_PREG(uint8* data, uint32 size) {
		// MMC2 / MMC4
		if (nesCart.mapper == 9 || nesCart.mapper == 10) {
			MMC2_PRG_SELECT = data[0];
		}
		// Camerica
		if (nesCart.mapper == 71) {
			nesCart.MapProgramBanks(0, data[0] * 2, 2);
		}
		// AVE
		else if (nesCart.mapper == 79) {
			Mapper79_CONTROL_PRG = data[0];
		}
	}

	void Read_ST_EXTRA_MIRR(uint8* data, uint32 size) {
		// MMC2 / MMC4
		if (nesCart.mapper == 9 || nesCart.mapper == 10) {
			if (data[0] & 1) {
				nesPPU.setMirrorType(nes_mirror_type::MT_HORIZONTAL);
			} else {
				nesPPU.setMirrorType(nes_mirror_type::MT_VERTICAL);
			}
		}
		// Camerica
		else if (nesCart.mapper == 71) {
			if (data[0] == 2) {
				nesPPU.setMirrorType(nes_mirror_type::MT_SINGLE);
			} else if (data[0] == 3) {
				nesPPU.setMirrorType(nes_mirror_type::MT_SINGLE_UPPER);
			}
		}
		// RAMBO-1
		else if (nesCart.mapper == 64) {
			if (data[0]) { // 1
				nesPPU.setMirrorType(nes_mirror_type::MT_HORIZONTAL);
			} else { // 0
				nesPPU.setMirrorType(nes_mirror_type::MT_VERTICAL);
			}
		}
	}

	void Read_ST_EXTRA_LAT0(uint8* data, uint32 size) {
		// MMC2 / MMC4
		if (nesCart.mapper == 9 || nesCart.mapper == 10) {
			MMC2_LOLATCH = data[0];
		}
	}

	void Read_ST_EXTRA_LAT1(uint8* data, uint32 size) {
		// MMC2 / MMC4
		if (nesCart.mapper == 9 || nesCart.mapper == 10) {
			MMC2_HILATCH = data[0];
		}
	}
	
	void Read_ST_EXTRA_RMOD(uint8* data, uint32 size) {
		// RAMBO-1
		if (nesCart.mapper == 64) {
			// unused
		}
	}

	void Read_ST_EXTRA_STB(uint8* data, uint32 size) {
		// Nanjing
		if (nesCart.mapper == 163) {
			Mapper163_STROBE = data[0];
		}
	}

	void Read_ST_EXTRA_TRG(uint8* data, uint32 size) {
		// Nanjing
		if (nesCart.mapper == 163) {
			Mapper163_TRIGGER = data[1];
		}
	}

	void Read_ST_EXTRA_MREG(uint8* data, uint32 size) {
		for (int i = 0; i < 32; i++) {
			nesCart.registers[i] = ReadLe32(data + i * 4);
		}
	}

	void Read_ST_EXTRA_EXRM(uint8* data, uint32 size) {
		if (nesCart.mapper != 5) return;
		memcpy(nesCart.mmc5.exram, data, 1024);
		nesCart.mmc5.exramMode = data[1024];
		nesCart.mmc5.splitControl = data[1025];
		nesCart.mmc5.splitScroll = data[1026];
		nesCart.mmc5.splitBank = data[1027];
		nesCart.mmc5.ppuMask = data[1028];
		nesCart.mmc5.ppuCtrl = data[1029];
		nesCart.mmc5.active = 1;
	}

	void Read_ST_EXTRA_PBOUT(uint8* data, uint32 size) {
		nesCart.prgBankOuter = (int32)ReadLe32(data);
		nesCart.prgBankMask = (int32)ReadLe32(data + 4);
		nesCart.chrBankOuter = (int32)ReadLe32(data + 8);
		nesCart.chrBankMask = (int32)ReadLe32(data + 12);
	}

	void Read_ST_EXTRA_BNKS(uint8* data, uint32 size) {
		for (int i = 0; i < 5; i++) {
			nesCart.programBanks[i] = (int32)ReadLe32(data + i * 4);
		}
		for (int i = 0; i < 8; i++) {
			nesCart.chrBanks[i] = (int16)ReadLe32(data + 20 + i * 4);
		}
		uint32 mirror = ReadLe32(data + 52);
		if (mirror >= nes_mirror_type::MT_HORIZONTAL && mirror <= nes_mirror_type::MT_4PANE) {
			nesPPU.setMirrorType((int)mirror);
		}
	}

	void Read_ST_EXTRA_CPUS(uint8* data, uint32 size) {
		uint32 c = mainCPU.clocks;
		mainCPU.irqMask = ReadLe32(data);
		for (int i = 0; i < 4; i++) {
			mainCPU.irqClock[i] = c + ReadLe32(data + 4 + i * 4);
		}
		mainCPU.apuClocks = c + ReadLe32(data + 20);
		mainCPU.ppuClocks = c + ReadLe32(data + 24);
		uint32 flags = ReadLe32(data + 28);
		mainCPU.ppuNMI = (flags & 1) != 0;
		nesPPU.triggerNMI = (flags & 2) != 0;
		nesPPU.setVBL = (flags & 4) != 0;
		uint32 smem = ReadLe32(data + 32);
		mainCPU.specialMemory[0x15] = smem & 0xFF;
		mainCPU.specialMemory[0x16] = (smem >> 8) & 0xFF;
		mainCPU.specialMemory[0x17] = (smem >> 16) & 0xFF;
		uint32 pad = ReadLe32(data + 36);
		curStrobe = pad & 1;
		buttonMarch1 = (pad >> 8) & 0xFF;
		buttonMarch2 = (pad >> 16) & 0xFF;
		uint32 sl = ReadLe32(data + 40);
		if (sl < 262) {
			nesPPU.scanline = sl;
		}
		uint32 sy = ReadLe32(data + 44);
		nesPPU.scrollY = (int)(sy & 0xFFFF);
		nesPPU.flipY = (sy >> 16) & 1;
		mainCPU.nextClocks = c + ReadLe32(data + 48);
		if ((int32)(mainCPU.nextClocks - c) < 0) {
			mainCPU.nextClocks = c;
		}
	}

	void Read_ST_EXTRA_APUX(uint8* data, uint32 size) {
		UnpackApuState(data);
	}

	void Read_ST_EXTRA_EEPR(uint8* data, uint32 size) {
		memcpy(nesCart.Bandai_EEProm(), data, 256);
	}

	// write state support
	void StartWrite() {
		Size = 0;
		Version = 22000;  // we are testing against FCEUX v 2.2
	}

	bool WriteState() {
		mainCPU.resolveToP();
		WriteHeader();

		// ST_CPU
		WriteSection(ST_CPU);
		WriteChunk("PC", 2, mainCPU.PC & 0xFF, mainCPU.PC >> 8);
		WriteChunk("A", 1, mainCPU.A);
		WriteChunk("P", 1, mainCPU.P);
		WriteChunk("X", 1, mainCPU.X);
		WriteChunk("Y", 1, mainCPU.Y);
		WriteChunk("S", 1, mainCPU.SP);
		WriteChunk_Data("RAM", 0x800, &mainCPU.RAM[0]);

		// ST_PPU
		WriteSection(ST_PPU);
		WriteChunk_Data("NTAR", 0x800, nesPPU.nameTables);
		WriteChunk_Data("PRAM", 32, nesPPU.palette);
		WriteChunk_Data("SPRA", 0x100, nesPPU.oam);
		WriteChunk("PPUR", 4, nesPPU.PPUCTRL, nesPPU.PPUMASK, nesPPU.PPUSTATUS, nesPPU.OAMADDR);
		WriteChunk("XOFF", 1, nesPPU.SCROLLX);
		WriteChunk("VTGL", 1, nesPPU.writeToggle);
		WriteChunk("RADD", 2, nesPPU.ADDRLO, nesPPU.ADDRHI);
		WriteChunk("TADD", 2, 0, 0);
		WriteChunk("VBUF", 1, nesPPU.memoryMap[7]);
		WriteChunk("PGEN", 1, nesPPU.memoryMap[0]);

		// ST_EXTRA
		{
			WriteSection(ST_EXTRA);
			if (nesCart.GetWRAM()) {
				WriteChunk_Data("WRAM", 0x2000, nesCart.GetWRAM());
			}

			// MMC1 Mapper
			if (nesCart.mapper == 1) {
				WriteChunk("BFFR", 1, MMC1_SHIFT_VALUE); // MMC1 shift register
				WriteChunk("BFRS", 1, MMC1_SHIFT_BIT); // MMC1 shift register bit

				// build DRegs:
				uint8 DRegs[4] = { 0, 0, 0, 0 };

				switch (nesPPU.mirror) {
					case nes_mirror_type::MT_SINGLE:
						DRegs[0] = 0;
						break;
					case nes_mirror_type::MT_SINGLE_UPPER:
						DRegs[0] = 1;
						break;
					case nes_mirror_type::MT_VERTICAL:
						DRegs[0] = 2;
						break;
					case nes_mirror_type::MT_HORIZONTAL:
						DRegs[0] = 3;
						break;
				}

				// CHR ROM
				if (MMC1_CHR_BANK_MODE) {
					DRegs[0] |= 0x10;
					DRegs[2] = nesCart.chrBanks[4] / 4;
				}
				DRegs[1] = nesCart.chrBanks[0] / 4;

				// PRG ROM
				DRegs[0] |= (MMC1_PRG_BANK_MODE << 2);
				if (MMC1_PRG_BANK_MODE == 2) {
					DRegs[3] = (nesCart.registers[8] / 2) & 0xF;
					if (nesCart.registers[8] & 0x20) DRegs[1] = 0x10;
				} else {
					DRegs[3] = (nesCart.registers[7] / 2) & 0xF;
					if (nesCart.registers[7] & 0x20) DRegs[1] = 0x10;
				}

				if (MMC1_RAM_DISABLE) {
					DRegs[3] |= 0x10;
				}

				WriteChunk("DREG", 4, DRegs[0], DRegs[1], DRegs[2], DRegs[3]);
			}
			// UNROM Mapper
			else if (nesCart.mapper == 2) {
				WriteChunk("LATC", 1, nesCart.programBanks[0] / 2);
			}
			// CNROM Mapper
			else if (nesCart.mapper == 3) {
				WriteChunk("LATC", 1, nesCart.chrBanks[0] / 8);
			}
			// MMC3 Mapper
			else if (nesCart.mapper == 4) {
				uint8 regs[8];
				for (int32 r = 0; r < 8; r++) {
					regs[r] = MMC3_BANK_REG[r];
				}
				WriteChunk_Data("REGS", 8, regs);
				WriteChunk("CMD", 1, uint8(MMC3_BANK_SELECT));
				WriteChunk("A000", 1, nesPPU.mirror == nes_mirror_type::MT_HORIZONTAL ? 1 : 0);
				WriteChunk("IRQR", 1, uint8(MMC3_IRQ_RELOAD));
				WriteChunk("IRQC", 1, uint8(MMC3_IRQ_COUNTER));
				WriteChunk("IRQL", 1, uint8(MMC3_IRQ_LATCH));
				WriteChunk("IRQA", 1, uint8(MMC3_IRQ_ENABLE));
			}
			// AOROM Mapper
			else if (nesCart.mapper == 7) {
				uint8 nameTable = AOROM_CUR_NAMETABLE;
				uint8 prgBank = nesCart.programBanks[0] / 4;
				WriteChunk("LATC", 1, (nameTable << 4) | prgBank);
			}
			// MMC2 / MMC4 Mapper
			else if (nesCart.mapper == 9 || nesCart.mapper == 10) {
				WriteChunk("CREG", 4, uint8(MMC2_CHR_LOW_FD), uint8(MMC2_CHR_LOW_FE), uint8(MMC2_CHR_HIGH_FD), uint8(MMC2_CHR_HIGH_FE));
				WriteChunk("PREG", 1, uint8(MMC2_PRG_SELECT));
				WriteChunk("MIRR", 1, uint8(nesPPU.mirror == nes_mirror_type::MT_HORIZONTAL ? 1 : 0));
				WriteChunk("LAT0", 1, uint8(MMC2_LOLATCH));
				WriteChunk("LAT1", 1, uint8(MMC2_HILATCH));
			}
			// ColourDreams Mapper
			else if (nesCart.mapper == 11) {
				WriteChunk("LATC", 1, uint8(Mapper11_PRG_SELECT / 4) | uint8(Mapper11_CHR_SELECT << 4));
			}
			// BNROM / Nina-1
			else if (nesCart.mapper == 34) {
				WriteChunk("REGS", 3, uint8(Mapper34_PRG_BANK), uint8(Mapper34_CHR1), uint8(Mapper34_CHR2));
			}
			// Camerica Mapper
			else if (nesCart.mapper == 71) {
				WriteChunk("PREG", 1, nesCart.programBanks[0] / 2);
				uint8 mirrorByte = 0;
				if (nesPPU.mirror == nes_mirror_type::MT_SINGLE) {
					mirrorByte = 2;
				} else if (nesPPU.mirror == nes_mirror_type::MT_SINGLE_UPPER) {
					mirrorByte = 3;
				}
				WriteChunk("MIRR", 1, mirrorByte);
			}
			// Rambo-1 Mapper
			else if (nesCart.mapper == 64) {
				uint8 regs[11];
				for (int32 r = 1; r <= 11; r++) {
					regs[r-1] = nesCart.registers[r];
				}
				WriteChunk_Data("REGS", 11, regs);
				WriteChunk("CMDR", 1, uint8(Mapper64_BANK_SELECT));
				WriteChunk("MIRR", 1, nesPPU.mirror == nes_mirror_type::MT_HORIZONTAL ? 1 : 0);
				WriteChunk("IRQM", 1, uint8(Mapper64_IRQ_MODE));
				WriteChunk("IRQC", 1, uint8(Mapper64_IRQ_COUNT));
				WriteChunk("IRQA", 1, uint8(Mapper64_IRQ_ENABLE));
				WriteChunk("IRQL", 1, uint8(Mapper64_IRQ_LATCH));
			}
			// Sunsoft 3/4 Mappers
			else if (nesCart.mapper == 67 || nesCart.mapper == 68) {
				uint8 regs[9];
				for (int32 r = 0; r < 9; r++) {
					regs[r] = nesCart.registers[r];
				}
				WriteChunk_Data("REGS", 9, regs);
			}
			// GXROM Mapper
			else if (nesCart.mapper == 66 || nesCart.mapper == 140) {
				WriteChunk("LATC", 1, (nesCart.chrBanks[0] / 8) | ((nesCart.programBanks[0] * 4) << 4));
			}
			// Sunsoft-5 Mapper
			else if (nesCart.mapper == 69) {
				uint32 regs[21];
				for (int32 r = 0; r < 21; r++) {
					regs[r] = nesCart.registers[r];
					EndianSwap_Big(regs[r]);
				}
				WriteChunk_Data("REGS", 84, regs);
			}
			// AVE Mapper
			else if (nesCart.mapper == 79) {
				WriteChunk("PREG", 1, uint8(Mapper79_CONTROL_PRG));
				WriteChunk("CREG", 1, uint8(Mapper79_CONTROL_CHAR));
			}
			// Nanjing Mapper
			else if (nesCart.mapper == 163) {
				uint8 regs[8];
				for (int32 r = 0; r < 8; r++) {
					regs[r] = Mapper163_REG[r];
				}
				WriteChunk_Data("REGS", 8, regs);
				WriteChunk("STB", 1, uint8(Mapper163_STROBE));
				WriteChunk("TRG", 1, uint8(Mapper163_TRIGGER));
			}

			// chr ram expected if there are no chr banks in the ROM
			if (nesCart.numCHRBanks == 0) {
				uint8* chrRam = 0;
				if (nesCart.mapper == 185) {
					if (nesCart.registers[2] > 0) {
						chrRam = nesCart.cache[nesCart.registers[2]].ptr;
					}
				} else if (nesPPU.chrPages[0] && nesPPU.chrPages[1] == nesPPU.chrPages[0] + 4096) {
					chrRam = nesPPU.chrPages[0];
				}
				if (chrRam) {
					WriteChunk_Data("CHRR", 8192, chrRam);
				}
			}

			// extended self-contained chunks (appended last so they override legacy partial chunks on load)
			{
				uint32 bnk[14];
				for (int i = 0; i < 5; i++) bnk[i] = (uint32)nesCart.programBanks[i];
				for (int i = 0; i < 8; i++) bnk[5 + i] = (uint32)nesCart.chrBanks[i];
				bnk[13] = (uint32)nesPPU.mirror;
				WriteChunk_U32("BNKS", 14, bnk);
			}

			{
				uint8 mreg[128];
				int pos = 0;
				for (int i = 0; i < 32; i++) PackLe32(mreg, pos, nesCart.registers[i]);
				WriteChunk_Data("MREG", 128, mreg);
			}

			if (nesCart.mapper == 5) {
				uint8 exrm[1032];
				memcpy(exrm, nesCart.mmc5.exram, 1024);
				exrm[1024] = nesCart.mmc5.exramMode;
				exrm[1025] = nesCart.mmc5.splitControl;
				exrm[1026] = nesCart.mmc5.splitScroll;
				exrm[1027] = nesCart.mmc5.splitBank;
				exrm[1028] = nesCart.mmc5.ppuMask;
				exrm[1029] = nesCart.mmc5.ppuCtrl;
				exrm[1030] = 0;
				exrm[1031] = 0;
				WriteChunk_Data("EXRM", sizeof(exrm), exrm);
			}

			{
				uint32 pbo[4] = {
					(uint32)nesCart.prgBankOuter, (uint32)nesCart.prgBankMask,
					(uint32)nesCart.chrBankOuter, (uint32)nesCart.chrBankMask
				};
				WriteChunk_U32("PBOUT", 4, pbo);
			}

			{
				uint32 cpus[13];
				uint32 c = mainCPU.clocks;
				cpus[0] = mainCPU.irqMask;
				for (int i = 0; i < 4; i++) cpus[1 + i] = (uint32)(int32)(mainCPU.irqClock[i] - c);
				cpus[5] = (uint32)(int32)(mainCPU.apuClocks - c);
				cpus[6] = (uint32)(int32)(mainCPU.ppuClocks - c);
				cpus[7] = (mainCPU.ppuNMI ? 1u : 0u) | (nesPPU.triggerNMI ? 2u : 0u) | (nesPPU.setVBL ? 4u : 0u);
				cpus[8] = (uint32)mainCPU.specialMemory[0x15] | ((uint32)mainCPU.specialMemory[0x16] << 8) | ((uint32)mainCPU.specialMemory[0x17] << 16);
				cpus[9] = (uint32)(curStrobe & 1) | ((uint32)(buttonMarch1 & 0xFF) << 8) | ((uint32)(buttonMarch2 & 0xFF) << 16);
				cpus[10] = (uint32)nesPPU.scanline;
				cpus[11] = (uint32)(nesPPU.scrollY & 0xFFFF) | ((uint32)(nesPPU.flipY ? 1 : 0) << 16);
				cpus[12] = (uint32)(int32)(mainCPU.nextClocks - c);
				WriteChunk_U32("CPUS", 13, cpus);
			}

			{
				uint8 apuBuf[268];
				if (PackApuState(apuBuf) == (int)sizeof(apuBuf)) {
					WriteChunk_Data("APUX", sizeof(apuBuf), apuBuf);
				}
			}

			if (nesCart.mapper == 16 || nesCart.mapper == 159) {
				WriteChunk_Data("EEPR", 256, nesCart.Bandai_EEProm());
			}

			for (int bank = 1; bank < nesCart.numRAMBanks && bank <= 7; bank++) {
				const uint8* p = nesCart.cache[nesCart.availableROMBanks + bank].ptr;
				bool nonzero = false;
				for (int i = 0; i < 0x2000; i++) {
					if (p[i] != 0) { nonzero = true; break; }
				}
				if (nonzero) {
					char wname[4] = { 'W', 'R', (char)('0' + bank), 0 };
					WriteChunk_Data(wname, 0x2000, (void*)p);
				}
			}
		}

		return true;
	}

	void WriteHeader() {
		if (fileID || memBuf) {
			FCEUX_Header toWrite;
			toWrite.FCS[0] = 'F';
			toWrite.FCS[1] = 'C';
			toWrite.FCS[2] = 'S';
			toWrite.OldVersion = 'X';
			toWrite.Size = Size;
			toWrite.NewVersion = Version;
			toWrite.CompressedSize = -1;
			EndianSwap_Little(toWrite.Size);
			EndianSwap_Little(toWrite.NewVersion);
			EndianSwap_Little(toWrite.CompressedSize);
			if (memBuf) {
				WriteRaw(&toWrite, sizeof(toWrite));
			} else {
				Bfile_WriteFile_OS(fileID, &toWrite, sizeof(toWrite));
				advanceProgress(sizeof(FCEUX_Header));
			}
		}
	}

	void WriteSection(SectionTypes section) {
		DebugAssert(section < 32);
		WritingToSection = (int)section;

		if (fileID || memBuf) {
			FCEUX_SectionHeader toWrite;
			toWrite.sectionType = (uint8)section;
			toWrite.sectionSize = SectionSizes[toWrite.sectionType];
			EndianSwap_Little(toWrite.sectionSize);
			if (memBuf) {
				WriteRaw(&toWrite, sizeof(toWrite));
			} else {
				Bfile_WriteFile_OS(fileID, &toWrite, sizeof(toWrite));
				advanceProgress(sizeof(FCEUX_SectionHeader));
			}
		} else {
			Size += sizeof(FCEUX_SectionHeader);
			SectionSizes[WritingToSection] = 0; // online docs say this includes the section size but it doesn't appear to
		}
	}

	void WriteChunk_Data(const char* name, uint32 size, void* dataArray) {
		if (fileID || memBuf) {
			FCEUX_ChunkHeader toWrite;
			memset(&toWrite.chunkName, 0, sizeof(toWrite.chunkName));
			strcpy(toWrite.chunkName, name);
			toWrite.chunkSize = size;
			EndianSwap_Little(toWrite.chunkSize);
			if (memBuf) {
				WriteRaw(&toWrite, sizeof(toWrite));
				WriteRaw(dataArray, size);
			} else {
				Bfile_WriteFile_OS(fileID, &toWrite, sizeof(toWrite));
				Bfile_WriteFile_OS(fileID, dataArray, size);
				advanceProgress(sizeof(FCEUX_ChunkHeader) + size);
			}
		} else {
			Size += sizeof(FCEUX_ChunkHeader) + size;
			SectionSizes[WritingToSection] += sizeof(FCEUX_ChunkHeader) + size;
		}
	}

	void WriteChunk_U32(const char* name, uint32 count, const uint32* vals) {
		if (count * 4 > 512) {
			return;
		}
		uint8 buf[512];
		int pos = 0;
		for (uint32 i = 0; i < count; i++) {
			PackLe32(buf, pos, vals[i]);
		}
		WriteChunk_Data(name, pos, buf);
	}

	void WriteChunk(const char* name, uint32 size, uint8 data0, uint8 data1 = 0, uint8 data2 = 0, uint8 data3 = 0) {
		uint8 dataArray[4] = { data0, data1, data2, data3 };
		WriteChunk_Data(name, size, dataArray);
	}
};

static void SetStateName(const char* romFile, int slot, uint16* intoName, int32 nameSize) {
	char saveStateFile[256];
	strncpy(saveStateFile, romFile ? romFile : "", sizeof(saveStateFile) - 8);
	saveStateFile[sizeof(saveStateFile) - 8] = 0;
	char* slash = strrchr(saveStateFile, '\\');
	char* dot = strrchr(saveStateFile, '.');
	if (dot && (!slash || dot > slash)) {
		*dot = 0;
	}
	strcat(saveStateFile, ".fc");
	int len = strlen(saveStateFile);
	saveStateFile[len] = slot > 0 ? (char)('0' + slot) : 's';
	saveStateFile[len + 1] = 0;

	Bfile_StrToName_ncpy(intoName, saveStateFile, nameSize-1);
}

static bool StateFileExists(const char* romFile, int slot) {
	uint16 stateName[256];
	SetStateName(romFile, slot, stateName, 256);
	int fileID = Bfile_OpenFile_OS(stateName, READ, 0);
	if (fileID >= 0) {
		Bfile_CloseFile_OS(fileID);
		return true;
	}
	return false;
}

static void StateMenuDelay() {
#if TARGET_PRIZM
	CMT_Delay_micros(8000);
#endif
}

uint16 nesFrameThumb[THUMB_W * THUMB_H];

void captureFrameThumb() {
#if !TARGET_PRIZM
	const uint16* vram = (const uint16*)GetVRAMAddress();
	for (int r = 0; r < THUMB_H; r++) {
		for (int c = 0; c < THUMB_W; c++) {
			nesFrameThumb[r * THUMB_W + c] = vram[(r * 6 + 3) * LCD_WIDTH_PX + c * 6 + 3];
		}
	}
#endif
}

static const char thumbDir[] = "\\\\fls0\\NZMPL";
static const char stateTempFile[] = "\\\\fls0\\NZSTMP.TMP";
static const char thumbTempFile[] = "\\\\fls0\\NZTTMP.TMP";

static void SetThumbName(const char* romFile, int slot, uint16* intoName, int32 nameSize) {
	const char* base = strrchr(romFile, '\\');
	base = base ? base + 1 : romFile;
	char thumbFile[256];
	strncpy(thumbFile, "\\\\fls0\\NZMPL\\", sizeof(thumbFile) - 1);
	thumbFile[sizeof(thumbFile) - 1] = 0;
	strncat(thumbFile, base, sizeof(thumbFile) - strlen(thumbFile) - 8);
	char* dot = strrchr(thumbFile, '.');
	if (dot && !strchr(dot, '\\')) {
		*dot = 0;
	}
	strcat(thumbFile, ".ph");
	int len = strlen(thumbFile);
	thumbFile[len] = slot > 0 ? (char)('0' + slot) : 't';
	thumbFile[len + 1] = 0;
	Bfile_StrToName_ncpy(intoName, thumbFile, nameSize - 1);
}

#pragma pack(push,1)
struct ThumbHeader {
	uint8 magic[3];
	uint8 version;
	uint16 width;
	uint16 height;
};
#pragma pack(pop)

static int BcdToInt(uint8 value) {
	return (value >> 4) * 10 + (value & 0x0F);
}

static uint32 GetSaveTimestamp() {
	unsigned char dt[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
	RTC_GetDateTime(dt);
	int year = BcdToInt(dt[0]) * 100 + BcdToInt(dt[1]);
	int month = BcdToInt(dt[2]);
	int day = BcdToInt(dt[3]);
	int hour = BcdToInt(dt[4]);
	int minute = BcdToInt(dt[5]);
	if (year < 2000) year = 2000;
	if (year > 2255) year = 2255;
	if (month < 1) month = 1;
	if (month > 12) month = 12;
	if (day < 1) day = 1;
	if (day > 31) day = 31;
	if (hour > 23) hour = 0;
	if (minute > 59) minute = 0;
	return (uint32)(minute & 0x3F)
		| ((uint32)(hour & 0x1F) << 6)
		| ((uint32)(day & 0x1F) << 11)
		| ((uint32)(month & 0x0F) << 16)
		| ((uint32)(year - 2000) << 20);
}

static void FormatTimestamp(uint32 timestamp, char* out) {
	int minute = timestamp & 0x3F;
	int hour = (timestamp >> 6) & 0x1F;
	int day = (timestamp >> 11) & 0x1F;
	int month = (timestamp >> 16) & 0x0F;
	int year = ((timestamp >> 20) & 0xFF) + 2000;
	sprintf(out, "%02d/%02d/%02d %02d:%02d", month, day, year % 100, hour, minute);
}

static void FormatTimestampDate(uint32 timestamp, char* out) {
	int day = (timestamp >> 11) & 0x1F;
	int month = (timestamp >> 16) & 0x0F;
	int year = ((timestamp >> 20) & 0xFF) % 100;
	out[0] = (char)('0' + month / 10);
	out[1] = (char)('0' + month % 10);
	out[2] = '/';
	out[3] = (char)('0' + day / 10);
	out[4] = (char)('0' + day % 10);
	out[5] = '/';
	out[6] = (char)('0' + year / 10);
	out[7] = (char)('0' + year % 10);
	out[8] = '\0';
}

static inline uint16 thumb332ToRgb565(uint8 p) {
	uint16 r = (p >> 5) & 7;
	uint16 g = (p >> 2) & 7;
	uint16 b = p & 3;
	r = (r << 2) | (r >> 1);
	g = (g << 3) | g;
	b = (b << 3) | (b << 1) | (b >> 1);
	return (r << 11) | (g << 5) | b;
}

static bool LoadThumbPixels(const char* romFile, int slot, int x, int y, uint32* outTimestamp) {
	uint16 thumbName[256];
	SetThumbName(romFile, slot, thumbName, 256);
	int fileID = Bfile_OpenFile_OS(thumbName, READ, 0);
	if (fileID < 0) {
		return false;
	}
	ThumbHeader header;
	bool ok = Bfile_ReadFile_OS(fileID, &header, sizeof(header), -1) == (int)sizeof(header) &&
		header.magic[0] == 'N' && header.magic[1] == 'T' && header.magic[2] == 'M';
	uint32 timestamp = 0;
	if (ok && header.version == 4) {
		ok = Bfile_ReadFile_OS(fileID, &timestamp, sizeof(timestamp), -1) == (int)sizeof(timestamp);
	}
	if (outTimestamp) {
		*outTimestamp = ok ? timestamp : 0;
	}
	if (ok && (header.version == 1 || header.version == 3 || header.version == 4) && header.width == THUMB_W && header.height == THUMB_H) {
		uint16 row[THUMB_W];
		for (int r = 0; r < THUMB_H && ok; r++) {
			if (Bfile_ReadFile_OS(fileID, row, sizeof(row), -1) != (int)sizeof(row)) {
				ok = false;
				break;
			}
			uint16* dst = (uint16*)GetVRAMAddress() + (y + r) * LCD_WIDTH_PX + x;
			for (int c = 0; c < THUMB_W; c++) {
				dst[c] = row[c];
			}
		}
	} else if (ok && header.version == 2 && header.width == THUMB_W / 2 && header.height == THUMB_H / 2) {
		uint8 small[(THUMB_W / 2) * (THUMB_H / 2)];
		if (Bfile_ReadFile_OS(fileID, small, sizeof(small), -1) != (int)sizeof(small)) {
			ok = false;
		} else {
			for (int r = 0; r < THUMB_H; r++) {
				uint16* dst = (uint16*)GetVRAMAddress() + (y + r) * LCD_WIDTH_PX + x;
				const uint8* src = small + (r / 2) * (THUMB_W / 2);
				for (int c = 0; c < THUMB_W; c++) {
					dst[c] = thumb332ToRgb565(src[c / 2]);
				}
			}
		}
	} else {
		ok = false;
	}
	Bfile_CloseFile_OS(fileID);
	return ok;
}

typedef struct {
	unsigned short id, type;
	unsigned long fsize, dsize;
	unsigned int property;
	unsigned long address;
} state_file_type_t;

struct StateMenuCache {
	char romFile[192];
	bool valid;
	bool used[10];
	bool hasThumb[10];
};

static StateMenuCache stateCache;

static void ScanDirForNames(const char* filter, char names[][64], bool* found, int count) {
	unsigned short filterName[256], foundName[256];
	state_file_type_t info;
	int handle = 0;
	Bfile_StrToName_ncpy(filterName, filter, 128);
	int first = Bfile_FindFirst_NON_SMEM((const char*)filterName, &handle, (char*)foundName, &info);
	int ret = first;
	int guard = 0;
	while (ret == 0 && guard++ < 512) {
		char name[64];
		Bfile_NameToStr_ncpy(name, foundName, 64);
		for (int i = 0; i < count; i++) {
			if (!found[i] && strcmp(name, names[i]) == 0) {
				found[i] = true;
				break;
			}
		}
		ret = Bfile_FindNext_NON_SMEM(handle, (char*)foundName, (char*)&info);
	}
	if (first == 0 || first == -16) {
		Bfile_FindClose(handle);
	}
}

static void RefreshStateCache(const char* romFile) {
	TimerPauseGuard timerGuard;

	strncpy(stateCache.romFile, romFile, sizeof(stateCache.romFile) - 1);
	stateCache.romFile[sizeof(stateCache.romFile) - 1] = 0;

	const char* base = strrchr(romFile, '\\');
	base = base ? base + 1 : romFile;
	char stem[64];
	strncpy(stem, base, sizeof(stem) - 1);
	stem[sizeof(stem) - 1] = 0;
	char* dot = strrchr(stem, '.');
	if (dot) *dot = 0;

	char stateNames[10][64];
	char thumbNames[10][64];
	for (int i = 0; i < 10; i++) {
		if (i == 0) {
			sprintf(stateNames[i], "%s.fcs", stem);
			sprintf(thumbNames[i], "%s.pht", stem);
		} else {
			sprintf(stateNames[i], "%s.fc%d", stem, i);
			sprintf(thumbNames[i], "%s.ph%d", stem, i);
		}
	}

	bool stateFound[10];
	bool thumbFound[10];
	for (int i = 0; i < 10; i++) {
		stateFound[i] = false;
		thumbFound[i] = false;
	}

	char romDir[160];
	strcpy(romDir, romFile);
	char* slash = strrchr(romDir, '\\');
	if (slash) *slash = 0;
	char filter[200];
	sprintf(filter, "%s\\*", romDir);
	ScanDirForNames(filter, stateNames, stateFound, 10);
	ScanDirForNames("\\\\fls0\\NZMPL\\*", thumbNames, thumbFound, 10);

	for (int i = 0; i < 10; i++) {
		stateCache.used[i] = stateFound[i];
		stateCache.hasThumb[i] = stateFound[i] && thumbFound[i];
	}
	stateCache.valid = true;
}

bool nes_cart::SaveThumbnail(int slot) {
	TimerPauseGuard timerGuard;
	uint16 dirName[32];
	Bfile_StrToName_ncpy(dirName, thumbDir, 31);
	Bfile_CreateEntry_OS(dirName, CREATEMODE_FOLDER, NULL);

	uint16 thumbName[256];
	SetThumbName(romFile, slot, thumbName, 256);
	uint16 tempName[256];
	Bfile_StrToName_ncpy(tempName, thumbTempFile, 255);
	Bfile_DeleteEntry(tempName);

	ThumbHeader header;
	header.magic[0] = 'N'; header.magic[1] = 'T'; header.magic[2] = 'M';
	header.version = 4;
	header.width = THUMB_W;
	header.height = THUMB_H;
	uint32 timestamp = GetSaveTimestamp();
	uint8 buf[sizeof(ThumbHeader) + sizeof(timestamp) + THUMB_W * THUMB_H * 2];
	memcpy(buf, &header, sizeof(ThumbHeader));
	memcpy(buf + sizeof(ThumbHeader), &timestamp, sizeof(timestamp));
	memcpy(buf + sizeof(ThumbHeader) + sizeof(timestamp), nesFrameThumb, sizeof(nesFrameThumb));
	const int32 size = sizeof(buf);
	bool ok = false;
	int32 createSize = size;
	if (Bfile_CreateEntry_OS(tempName, CREATEMODE_FILE, (size_t*)&createSize) == 0) {
		int fileID = Bfile_OpenFile_OS(tempName, READWRITE, 0);
		if (fileID >= 0) {
			int written = Bfile_WriteFile_OS(fileID, buf, size);
			Bfile_CloseFile_OS(fileID);
			ok = written == size;
		}
	}
	if (ok) {
		Bfile_DeleteEntry(thumbName);
		if (Bfile_RenameEntry(tempName, thumbName) != 0) {
			ok = false;
		}
	}
	if (!ok) {
		Bfile_DeleteEntry(tempName);
	}
	if (stateCache.valid && strcmp(stateCache.romFile, romFile) == 0) {
		stateCache.hasThumb[slot] = ok;
	}
	return ok;
}

static const char shotTempFile[] = "\\\\fls0\\NZSHOT.TMP";

static void RomStem(const char* romFile, char* out, int outSize) {
	const char* base = strrchr(romFile, '\\');
	base = base ? base + 1 : romFile;
	strncpy(out, base, outSize - 1);
	out[outSize - 1] = 0;
	char* dot = strrchr(out, '.');
	if (dot) *dot = 0;
}

static void SetShotName(const char* romFile, int index, uint16* intoName, int32 nameSize) {
	char stem[160];
	RomStem(romFile, stem, sizeof(stem));
	char path[224];
	sprintf(path, "\\\\fls0\\NZMPL\\%s_", stem);
	int len = strlen(path);
	path[len] = (char)('0' + (index / 100) % 10);
	path[len + 1] = (char)('0' + (index / 10) % 10);
	path[len + 2] = (char)('0' + index % 10);
	path[len + 3] = '.';
	path[len + 4] = 'b';
	path[len + 5] = 'm';
	path[len + 6] = 'p';
	path[len + 7] = 0;
	Bfile_StrToName_ncpy(intoName, path, nameSize - 1);
}

static int NextShotIndex(const char* stem) {
	unsigned short filterName[256], foundName[256];
	state_file_type_t info;
	Bfile_StrToName_ncpy(filterName, "\\\\fls0\\NZMPL\\*", 128);
	int handle = 0;
	int first = Bfile_FindFirst_NON_SMEM((const char*)filterName, &handle, (char*)foundName, &info);
	int ret = first;
	int maxIndex = 0;
	int stemLen = strlen(stem);
	int guard = 0;
	while (ret == 0 && guard++ < 512) {
		char name[160];
		Bfile_NameToStr_ncpy(name, foundName, 160);
		if ((int)strlen(name) == stemLen + 8 && strncmp(name, stem, stemLen) == 0 && name[stemLen] == '_' &&
			name[stemLen + 4] == '.' &&
			(name[stemLen + 5] == 'b' || name[stemLen + 5] == 'B') &&
			(name[stemLen + 6] == 'm' || name[stemLen + 6] == 'M') &&
			(name[stemLen + 7] == 'p' || name[stemLen + 7] == 'P')) {
			int idx = 0;
			bool digits = true;
			for (int i = 1; i <= 3; i++) {
				char ch = name[stemLen + i];
				if (ch < '0' || ch > '9') {
					digits = false;
					break;
				}
				idx = idx * 10 + (ch - '0');
			}
			if (digits && idx > maxIndex) {
				maxIndex = idx;
			}
		}
		ret = Bfile_FindNext_NON_SMEM(handle, (char*)foundName, (char*)&info);
	}
	if (first == 0 || first == -16) {
		Bfile_FindClose(handle);
	}
	return maxIndex + 1;
}

static struct {
	int state;
	int fileID;
	int width;
	int capturedRows;
	bool failed;
	uint16 name[256];
	uint16 temp[256];
} shotJob = { 0, -1, 0, 0, false, {0}, {0} };

static void AbortScreenshot() {
	if (shotJob.fileID >= 0) {
		Bfile_CloseFile_OS(shotJob.fileID);
		shotJob.fileID = -1;
	}
	if (shotJob.state != 0) {
		if (shotJob.state == 2) {
			endProgress();
		}
		Bfile_DeleteEntry(shotJob.temp);
	}
	shotJob.state = 0;
}

bool nes_cart::SaveScreenshot() {
	TimerPauseGuard timerGuard;
	AbortScreenshot();

	uint16 dirName[32];
	Bfile_StrToName_ncpy(dirName, thumbDir, 31);
	Bfile_CreateEntry_OS(dirName, CREATEMODE_FOLDER, NULL);

	char stem[160];
	RomStem(romFile, stem, sizeof(stem));
	int index = NextShotIndex(stem);
	if (index > 999) {
		return false;
	}

	uint16 shotName[256];
	SetShotName(romFile, index, shotName, 256);

	uint16 tempName[256];
	Bfile_StrToName_ncpy(tempName, shotTempFile, 255);
	Bfile_DeleteEntry(tempName);

	int shotW = 240;
	const int stretch = nesSettings.GetSetting(ST_StretchScreen);
	if (stretch == 1) {
		shotW = 300;
	} else if (stretch == 2) {
		shotW = 360;
	}
	const int shotH = 216;
	const int32 headerBytes = 54;
	const int32 rowBytes = shotW * 3;
	const int32 pixelBytes = rowBytes * shotH;
	const int32 totalBytes = headerBytes + pixelBytes;

	uint8 header[54];
	memset(header, 0, sizeof(header));
	header[0] = 'B';
	header[1] = 'M';
	header[2] = (uint8)(totalBytes & 255);
	header[3] = (uint8)((totalBytes >> 8) & 255);
	header[4] = (uint8)((totalBytes >> 16) & 255);
	header[5] = (uint8)((totalBytes >> 24) & 255);
	header[10] = 54;
	header[14] = 40;
	header[18] = (uint8)(shotW & 255);
	header[19] = (uint8)((shotW >> 8) & 255);
	header[22] = (uint8)(shotH & 255);
	header[23] = (uint8)((shotH >> 8) & 255);
	header[26] = 1;
	header[28] = 24;
	header[34] = (uint8)(pixelBytes & 255);
	header[35] = (uint8)((pixelBytes >> 8) & 255);
	header[36] = (uint8)((pixelBytes >> 16) & 255);
	header[37] = (uint8)((pixelBytes >> 24) & 255);
	header[38] = 0x13;
	header[39] = 0x0B;
	header[42] = 0x13;
	header[43] = 0x0B;

	int32 createSize = totalBytes;
	if (Bfile_CreateEntry_OS(tempName, CREATEMODE_FILE, (size_t*)&createSize) != 0) {
		return false;
	}
	int fileID = Bfile_OpenFile_OS(tempName, READWRITE, 0);
	if (fileID < 0) {
		Bfile_DeleteEntry(tempName);
		return false;
	}
	if (Bfile_WriteFile_OS(fileID, header, headerBytes) != headerBytes) {
		Bfile_CloseFile_OS(fileID);
		Bfile_DeleteEntry(tempName);
		return false;
	}

	shotJob.state = 1;
	shotJob.fileID = fileID;
	shotJob.width = shotW;
	shotJob.capturedRows = 0;
	shotJob.failed = false;
	memcpy(shotJob.name, shotName, sizeof(shotJob.name));
	memcpy(shotJob.temp, tempName, sizeof(shotJob.temp));
	return true;
}

void nes_cart::CaptureScanlineChunk(const unsigned short* data, int rowWidth, int startY, int lineCount) {
	if (shotJob.state == 1) {
		shotJob.state = 2;
		shotJob.capturedRows = 0;
		beginProgress(216 * shotJob.width * 3);
	}
	if (shotJob.state != 2 || shotJob.failed || shotJob.fileID < 0) {
		return;
	}
	if (rowWidth != shotJob.width) {
		shotJob.failed = true;
		return;
	}

	uint8 lineBuf[360 * 3];
	const int shotH = 216;
	const int32 headerBytes = 54;
	int written = 0;
	pauseUserTimer();
	for (int i = 0; i < lineCount; i++) {
		int y = startY + i;
		if (y < 0 || y >= shotH) continue;
		const unsigned short* row = data + rowWidth * i;
		for (int x = 0; x < rowWidth; x++) {
			uint16 c = row[x];
			uint8 b = c & 31;
			uint8 g = (c >> 5) & 63;
			uint8 r = (c >> 11) & 31;
			lineBuf[x * 3] = (b << 3) | (b >> 2);
			lineBuf[x * 3 + 1] = (g << 2) | (g >> 4);
			lineBuf[x * 3 + 2] = (r << 3) | (r >> 2);
		}
		int32 offset = headerBytes + (shotH - 1 - y) * rowWidth * 3;
		if (Bfile_SeekFile_OS(shotJob.fileID, offset) < 0 ||
			Bfile_WriteFile_OS(shotJob.fileID, lineBuf, rowWidth * 3) != rowWidth * 3) {
			shotJob.failed = true;
			break;
		}
		shotJob.capturedRows++;
		written++;
	}
	resumeUserTimer();
	if (written > 0) {
		advanceProgress(written * rowWidth * 3);
	}
}

void nes_cart::FinishScreenshot() {
	if (shotJob.state != 2) {
		return;
	}
	bool ok = !shotJob.failed && shotJob.capturedRows >= 216;
	if (shotJob.fileID >= 0) {
		Bfile_CloseFile_OS(shotJob.fileID);
		shotJob.fileID = -1;
	}
	if (ok) {
		Bfile_DeleteEntry(shotJob.name);
		if (Bfile_RenameEntry(shotJob.temp, shotJob.name) != 0) {
			ok = false;
		}
	}
	if (!ok) {
		Bfile_DeleteEntry(shotJob.temp);
	}
	endProgress();
	shotJob.state = 0;
}

#define STATE_PANEL_X 8
#define STATE_PANEL_Y 28
#define STATE_PANEL_W 368
#define STATE_PANEL_H 174

static uint32 stateTimes[10];

static void FillThumbArea(int x, int y, uint16 color) {
	uint16* dst = (uint16*)GetVRAMAddress() + y * LCD_WIDTH_PX + x;
	for (int r = 0; r < THUMB_DISP_H; r++) {
		for (int c = 0; c < THUMB_DISP_W; c++) {
			dst[c] = color;
		}
		dst += LCD_WIDTH_PX;
	}
}

static int StateCellX(int i) {
	return 20 + (i % 5) * 70;
}

static int StateCellY(int i) {
	return STATE_PANEL_Y + 24 + (i / 5) * 66;
}

static uint16 StatePanelRowColor(int y) {
	int lineNum = y - STATE_PANEL_Y;
	int g = 7 + (-7) * lineNum / STATE_PANEL_H;
	return (uint16)(g << 5);
}

static void ClearStateRect(int x, int y, int w, int h) {
	uint16* dst = (uint16*)GetVRAMAddress() + y * LCD_WIDTH_PX + x;
	for (int r = 0; r < h; r++) {
		uint16 color = StatePanelRowColor(y + r);
		for (int c = 0; c < w; c++) {
			dst[c] = color;
		}
		dst += LCD_WIDTH_PX;
	}
}

static void DrawStateCellFrame(int i, bool selected, bool used) {
	const int cellX = StateCellX(i);
	const int thumbY = StateCellY(i);
	ClearStateRect(cellX - 3, thumbY - 3, THUMB_DISP_W + 6, 3);
	ClearStateRect(cellX - 3, thumbY, 3, THUMB_DISP_H);
	ClearStateRect(cellX + THUMB_DISP_W, thumbY, 3, THUMB_DISP_H);
	ClearStateRect(cellX - 3, thumbY + THUMB_DISP_H, THUMB_DISP_W + 6, 28);
	if (selected) {
		PrizmImage::Draw_FilledRect(cellX, thumbY + 38, THUMB_DISP_W, 11, COLOR_BLUE);
		PrizmImage::Draw_BorderRect(cellX - 3, thumbY - 3, THUMB_DISP_W + 6, THUMB_DISP_H + 19, 2, COLOR_AQUAMARINE);
	} else {
		PrizmImage::Draw_BorderRect(cellX - 1, thumbY - 1, THUMB_DISP_W + 2, THUMB_DISP_H + 2, 1, 0x4A69);
	}
	char text[24];
	sprintf(text, "%d %s", i, used ? "USED" : "EMPTY");
	int tw = CalcType_Width(&arial_small, text);
	CalcType_Draw(&arial_small, text, cellX + (THUMB_DISP_W - tw) / 2, thumbY + 39, selected ? COLOR_WHITE : COLOR_DARKGRAY, 0, 0);
	if (used && stateTimes[i]) {
		FormatTimestampDate(stateTimes[i], text);
		tw = CalcType_Width(&arial_small, text);
		CalcType_Draw(&arial_small, text, cellX + (THUMB_DISP_W - tw) / 2, thumbY + 51, COLOR_LIGHTGRAY, 0, 0);
	}
}

static void UpdateStateSelection(int oldSel, int newSel, const bool* used) {
	if (oldSel == newSel) {
		return;
	}
	DrawStateCellFrame(oldSel, false, used[oldSel]);
	DrawStateCellFrame(newSel, true, used[newSel]);
	int oldY = StateCellY(oldSel) - 3;
	int newY = StateCellY(newSel) - 3;
	int y1 = oldY < newY ? oldY : newY;
	int y2 = (oldY > newY ? oldY : newY) + THUMB_DISP_H + 31;
	Bdisp_PutDisp_DD_stripe(y1, y2);
}

static void DrawStateMenu(bool bSave, int selected, const bool* used, const bool* hasThumb) {
	TimerPauseGuard timerGuard;
	const int px = STATE_PANEL_X, py = STATE_PANEL_Y, pw = STATE_PANEL_W, ph = STATE_PANEL_H;
	PrizmImage::Draw_GradientRect(px, py, pw, ph, 0b0000000011100000, COLOR_BLACK);
	PrizmImage::Draw_BorderRect(px, py, pw, ph, 2, COLOR_AQUAMARINE);
	CalcType_Draw(&arial_small, bSave ? "SAVE STATE" : "LOAD STATE", px + 12, py + 8, COLOR_AQUAMARINE, 0, 0);

	for (int i = 0; i < 10; i++) {
		stateTimes[i] = 0;
		int cellX = StateCellX(i);
		int thumbY = StateCellY(i);
		if (!hasThumb[i] || !LoadThumbPixels(stateCache.romFile, i, cellX, thumbY, &stateTimes[i])) {
			stateTimes[i] = 0;
			FillThumbArea(cellX, thumbY, 0x1082);
		}
		DrawStateCellFrame(i, i == selected, used[i]);
		advanceProgress(1);
	}
	CalcType_Draw(&arial_small, "EXE: SELECT  DEL: DELETE  EXIT: CANCEL", px + 12, py + ph - 18, COLOR_DARKGRAY, 0, 0);

	Bdisp_PutDisp_DD_stripe(py, py + ph);
}

static bool StateMenuKeyHeld() {
	if (keyDown_fast(KEY_PRGM_UP) || keyDown_fast(KEY_PRGM_DOWN) || keyDown_fast(KEY_PRGM_RETURN) ||
	    keyDown_fast(KEY_PRGM_SHIFT) || keyDown_fast(KEY_PRGM_EXIT) || keyDown_fast(KEY_PRGM_ACON) ||
	    keyDown_fast(KEY_PRGM_DEL)) {
		return true;
	}
	int saveKey = nesSettings.keyMap[NES_SAVESTATE];
	int loadKey = nesSettings.keyMap[NES_LOADSTATE];
	if (saveKey && keyDown_fast(saveKey)) return true;
	if (loadKey && keyDown_fast(loadKey)) return true;
	return false;
}

static bool SlotConfirmDialog(const char* line1, const char* line2, const char* line3) {
	while (StateMenuKeyHeld()) {
		StateMenuDelay();
	}
	PrizmImage::Draw_GradientRect(70, 73, 244, 69, 0b0000000011100000, COLOR_BLACK);
	PrizmImage::Draw_BorderRect(71, 74, 242, 67, 2, COLOR_AQUAMARINE);
	const char* lines[3] = { line1, line2, line3 };
	for (int i = 0; i < 3; i++) {
		const char* text = lines[i] ? lines[i] : "";
		int32 width = CalcType_Width(&arial_small, text);
		CalcType_Draw(&arial_small, text, 192 - width / 2, 83 + i * (arial_small.height + 6), COLOR_WHITE, 0, 0);
	}
	Bdisp_PutDisp_DD_stripe(73, 73 + 70);
	for (;;) {
		if (keyDown_fast(KEY_PRGM_RETURN) || keyDown_fast(KEY_PRGM_SHIFT)) {
			while (StateMenuKeyHeld()) {
				StateMenuDelay();
			}
			return true;
		}
		if (keyDown_fast(KEY_PRGM_EXIT) || keyDown_fast(KEY_PRGM_ACON)) {
			while (StateMenuKeyHeld()) {
				StateMenuDelay();
			}
			return false;
		}
		StateMenuDelay();
	}
}

static bool DeleteSlotFiles(const char* romFile, int slot) {
	TimerPauseGuard timerGuard;
	uint16 stateName[256];
	uint16 thumbName[256];
	SetStateName(romFile, slot, stateName, 256);
	SetThumbName(romFile, slot, thumbName, 256);
	int result = Bfile_DeleteEntry(stateName);
	Bfile_DeleteEntry(thumbName);
	return result == 0;
}

int nes_cart::SelectStateSlot(bool bSave) {
	int selected = 0;
	int result = -1;
	{
		ProgressGuard progress(12);
		if (!stateCache.valid || strcmp(stateCache.romFile, romFile) != 0) {
			RefreshStateCache(romFile);
		}
		advanceProgress(2);
		DrawStateMenu(bSave, selected, stateCache.used, stateCache.hasThumb);
	}
	const bool* used = stateCache.used;
	const bool* hasThumb = stateCache.hasThumb;

	while (StateMenuKeyHeld()) {
		StateMenuDelay();
	}

	int holdDir = 0;
	int holdCount = 0;
	const int repeatStart = 30;
	const int repeatRate = 9;
	for (;;) {
		if (used[selected] && keyDown_fast(KEY_PRGM_DEL)) {
			char line1[32];
			sprintf(line1, "Delete slot %d?", selected);
			if (SlotConfirmDialog(line1, "State and thumbnail will be deleted", "This cannot be undone")) {
				if (DeleteSlotFiles(romFile, selected)) {
					stateCache.used[selected] = false;
					stateCache.hasThumb[selected] = false;
					stateTimes[selected] = 0;
				}
			}
			DrawStateMenu(bSave, selected, used, hasThumb);
			continue;
		}
		if (keyDown_fast(KEY_PRGM_RETURN) || keyDown_fast(KEY_PRGM_SHIFT)) {
			if (bSave && used[selected]) {
				char line1[32];
				char line2[32];
				sprintf(line1, "Overwrite slot %d?", selected);
				if (stateTimes[selected]) {
					char stamp[24];
					FormatTimestamp(stateTimes[selected], stamp);
					sprintf(line2, "Saved %s", stamp);
				} else {
					strcpy(line2, "The old save will be replaced");
				}
				bool confirmed = SlotConfirmDialog(line1, line2, "EXE: overwrite  EXIT: cancel");
				DrawStateMenu(bSave, selected, used, hasThumb);
				if (!confirmed) {
					continue;
				}
			}
			result = selected;
			break;
		}
		if (keyDown_fast(KEY_PRGM_EXIT) || keyDown_fast(KEY_PRGM_ACON)) {
			break;
		}
		int dir = 0;
		if (keyDown_fast(KEY_PRGM_UP)) {
			dir = -1;
		} else if (keyDown_fast(KEY_PRGM_DOWN)) {
			dir = 1;
		}
		if (dir != 0) {
			if (dir == holdDir) {
				holdCount++;
			} else {
				holdDir = dir;
				holdCount = 0;
			}
			bool move = holdCount == 0 || (holdCount >= repeatStart && ((holdCount - repeatStart) % repeatRate) == 0);
			if (move) {
				int oldSel = selected;
				selected = (selected + (dir < 0 ? 9 : 1)) % 10;
				UpdateStateSelection(oldSel, selected, used);
			}
		} else {
			holdDir = 0;
			holdCount = 0;
		}
		StateMenuDelay();
	}

	while (StateMenuKeyHeld()) {
		StateMenuDelay();
	}

	return result;
}

// loads a save state for this cart (slot 0 replaces .nes with .fcs, slots 1-9 with .fc1-.fc9)
bool nes_cart::LoadState(int slot) {
	TimerPauseGuard timerGuard;

	uint16 saveStateName[256];
	SetStateName(romFile, slot, saveStateName, 256);

	int probe = Bfile_OpenFile_OS(saveStateName, READ, 0);
	if (probe < 0) {
		return false;
	}
	int fileSize = Bfile_GetFileSize_OS(probe);
	Bfile_CloseFile_OS(probe);
	if (fileSize < (int)sizeof(FCEUX_Header) || fileSize > STATE_MAX_FILE_SIZE) {
		return false;
	}

	uint8* stateBuf = (uint8*)malloc(fileSize);
	if (!stateBuf) {
		return false;
	}

	ProgressGuard progress(fileSize * 2);
	int32 loaded = 0;
	bool readOk = true;
	int fileID = Bfile_OpenFile_OS(saveStateName, READ, 0);
	if (fileID < 0) {
		readOk = false;
	}
	while (readOk && loaded < fileSize) {
		int32 chunk = fileSize - loaded;
		if (chunk > 4096) chunk = 4096;
		int got = Bfile_ReadFile_OS(fileID, stateBuf + loaded, chunk, -1);
		if (got <= 0) {
			readOk = false;
			break;
		}
		loaded += got;
		advanceProgress(got);
	}
	if (fileID >= 0) {
		Bfile_CloseFile_OS(fileID);
	}

	if (!readOk) {
		free(stateBuf);
		return false;
	}

	FCEUX_File fceuxFile(0);
	fceuxFile.memReadBuf = stateBuf;
	fceuxFile.memReadPos = 0;
	fceuxFile.memReadSize = fileSize;
	if (!fceuxFile.ReadHeader()) {
		free(stateBuf);
		return false;
	}
	advanceProgress(sizeof(FCEUX_Header));

	if (handle <= 0) {
		unsigned short filename[256];
		Bfile_StrToName_ncpy(filename, romFile, 255);
		handle = Bfile_OpenFile_OS(filename, READ, 0);
	}
	if (handle <= 0 || !BuildFileBlocks()) {
		if (handle > 0) {
			Bfile_CloseFile_OS(handle);
			handle = 0;
		}
		free(stateBuf);
		return false;
	}

	while (fceuxFile.ReadSection(NULL)) {
	}

	bool ok = (fceuxFile.hasError == SSE_NoError);
	free(stateBuf);

	if (!ok) {
		return false;
	}

	FlushCache();
	if (nesCart.numCHRBanks) {
		nesCart.bDirtyChrBanks = true;
		nesCart.CommitChrBanks();
	}
	StateLoaded();
	if (nesCart.numCHRBanks && nesCart.bDirtyChrBanks) {
		nesCart.CommitChrBanks();
	}
	if (IsMmc3FamilyMapper(mapper)) {
		MMC3_IRQ_LASTSET = mainCPU.clocks;
	}

	return true;
}

void nes_cart::FlushCache() {
	for (int32 i = 0; i < cachedBankCount; i++) {
		cache[i].clear();
	}

	for (int32 i = 0; i < 5; i++) {
		if (ramMappedSlots & (1 << i)) {
			continue;
		}
		int curBank = programBanks[i];
		if (curBank < 0) {
			continue;
		}
		programBanks[i] = -1;
		MapProgramBanks(i, curBank, 1);
	}
}

bool nes_cart::SaveState(int slot) {
	TimerPauseGuard timerGuard;
	int32 startTicks = RTC_GetTicks();

	FCEUX_File fceuxFile(0);
	fceuxFile.StartWrite();

	if (!fceuxFile.WriteState())
		return false;

	int32 Size = fceuxFile.GetFileSize();
	if (Size <= 0 || Size > STATE_MAX_FILE_SIZE) {
		return false;
	}

	uint8* stateBuf = (uint8*)malloc(Size);
	if (!stateBuf) {
		return false;
	}
	fceuxFile.memBuf = stateBuf;
	fceuxFile.memPos = 0;
	ProgressGuard progress(Size * 2);
	if (!fceuxFile.WriteState() || (int32)fceuxFile.memPos != Size) {
		free(stateBuf);
		return false;
	}

	uint16 saveStateName[256];
	SetStateName(romFile, slot, saveStateName, 256);
	uint16 tempName[256];
	Bfile_StrToName_ncpy(tempName, stateTempFile, 255);
	Bfile_DeleteEntry(tempName);

	int32 createSize = Size;
	if (Bfile_CreateEntry_OS(tempName, CREATEMODE_FILE, (size_t*)&createSize) != 0) {
		free(stateBuf);
		return false;
	}

	bool success = true;
	int32 written = 0;
	while (written < Size) {
		int32 chunk = Size - written;
		if (chunk > 4096) chunk = 4096;
		int fileID = Bfile_OpenFile_OS(tempName, READWRITE, 0);
		if (fileID < 0) {
			success = false;
			break;
		}
		if (written > 0 && Bfile_SeekFile_OS(fileID, written) < 0) {
			Bfile_CloseFile_OS(fileID);
			success = false;
			break;
		}
		int res = Bfile_WriteFile_OS(fileID, stateBuf + written, chunk);
		Bfile_CloseFile_OS(fileID);
		if (res < 0) {
			success = false;
			break;
		}
		written += chunk;
		advanceProgress(chunk);
	}
	if (success) {
		int32 elapsed = RTC_GetTicks() - startTicks;
		if (elapsed < 0) {
			elapsed += 128 * 24 * 60 * 60;
		}
		if (elapsed < 16) {
			CMT_Delay_micros((16 - elapsed) * 7812);
		}
	}
	free(stateBuf);

	if (success) {
		Bfile_DeleteEntry(saveStateName);
		if (Bfile_RenameEntry(tempName, saveStateName) != 0) {
			success = false;
		}
	}
	if (!success) {
		Bfile_DeleteEntry(tempName);
	}
	if (success && stateCache.valid && strcmp(stateCache.romFile, romFile) == 0) {
		stateCache.used[slot] = true;
	}
	return success;
}
