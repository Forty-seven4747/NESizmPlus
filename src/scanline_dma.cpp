// Resolves scanline direct via direct DMA to LCD

#if TARGET_PRIZM

#include "platform.h"
#include "debug.h"
#include "nes.h"
#include "settings.h"
#include "scope_timer/scope_timer.h"
#include "ptune2_simple/Ptune2_direct.h"
#include "snd/snd.h"
#include "frontend.h"

#define LCD_GRAM	0x202
#define LCD_BASE	0xB4000000
#define SYNCO() __asm__ volatile("SYNCO\n\t":::"memory");

// DMA0 operation register
#define DMA0_DMAOR	(volatile unsigned short*)0xFE008060
#define DMA0_CHCR_0	(volatile unsigned*)0xFE00802C
#define DMA0_SAR_0	(volatile unsigned*)0xFE008020
#define DMA0_DAR_0	(volatile unsigned*)0xFE008024
#define DMA0_TCR_0	(volatile unsigned*)0xFE008028

// resolved line buffer in on chip Y mem, 4 kb chunks
static unsigned short* scanGroup[2] = { (unsigned short*) 0xE5007000, (unsigned short*) 0xE5017000 };
static int curDMABuffer = 0;

// resolve assembly defines used by various .S files
uint16* ppu_workingPalette = &nesPPU.workingPalette[0];

static unsigned int curScan = 0;
static unsigned int dmaFrame = 0;

static inline void DmaWaitNext(void) {
	while (1) {
		if ((*DMA0_DMAOR) & 4)//Address error has occurred stop looping
			break;
		if ((*DMA0_CHCR_0) & 2)//Transfer is done
			break;
	}

	SYNCO();
	*DMA0_CHCR_0 &= ~1;
	*DMA0_DMAOR = 0;
}

static inline void DmaDrawStrip(void* srcAddress, unsigned int size) {
	// disable dma so we can issue new command
	*DMA0_CHCR_0 &= ~1;
	*DMA0_DMAOR = 0;

	*((volatile unsigned*)MSTPCR0) &= ~(1 << 21);//Clear bit 21
	*DMA0_SAR_0 = ((unsigned int)srcAddress);           //Source address is IL memory (avoids bus conflicts)
	*DMA0_DAR_0 = LCD_BASE & 0x1FFFFFFF;				//Destination is LCD
	*DMA0_TCR_0 = size / 32;							//Transfer count bytes/32
	*DMA0_CHCR_0 = 0x00101400;
	*DMA0_DMAOR |= 1;//Enable DMA on all channels
	*DMA0_DMAOR &= ~6;//Clear flags

	*DMA0_CHCR_0 |= 1;//Enable channel0 DMA
}

void flushScanBuffer(int startX, int endX, int startY, int endY, int scanBufferSize) {
	DmaWaitNext();

	Bdisp_WriteDDRegister3_bit7(1);
	Bdisp_DefineDMARange(startX, endX, startY, endY);
	Bdisp_DDRegisterSelect(LCD_GRAM);

	DmaDrawStrip(scanGroup[curDMABuffer], scanBufferSize);
	curDMABuffer = 1 - curDMABuffer;

	curScan = 0;
}

void FillBlackBorder() {
	// DrawFrame is too inconsistent, do it ourselves!
	memset(scanGroup[0], 0, 8192);
	memset(scanGroup[1], 0, 8192);

	flushScanBuffer(0, 395, 0, 4, 396 * 2 * 4);
	flushScanBuffer(0, 395, 216, 224, 396 * 2 * 8);
	flushScanBuffer(0, 5, 0, 224, 6 * 224 * 2);
	flushScanBuffer(390, 395, 0, 224, 6 * 224 * 2);

	DmaWaitNext();
}

static uint16 progressSaved[4 * LCD_WIDTH_PX];
static bool progressSavedValid = false;

static void drawProgressStrip(int percent) {
	uint16* vram = (uint16*)GetVRAMAddress();
	if (percent < 0) {
		if (progressSavedValid) {
			memcpy(vram, progressSaved, sizeof(progressSaved));
			progressSavedValid = false;
			Bdisp_PutDisp_DD_stripe(0, 4);
		}
		return;
	}

	if (!progressSavedValid) {
		memcpy(progressSaved, vram, sizeof(progressSaved));
		progressSavedValid = true;
	}

	int fill = LCD_WIDTH_PX * percent / 100;
	for (int row = 0; row < 4; row++) {
		uint16* dst = vram + row * LCD_WIDTH_PX;
		for (int col = 0; col < LCD_WIDTH_PX; col++) {
			dst[col] = col < fill ? 0x7FFA : 0x2104;
		}
	}
	Bdisp_PutDisp_DD_stripe(0, 4);
}

void renderProgressBar(int percent) {
	if (percent < 0) percent = 0;
	if (percent > 100) percent = 100;
	drawProgressStrip(percent);
}

void clearProgressBar() {
	drawProgressStrip(-1);
}


void nes_ppu::renderBGOverscan() {
	DmaWaitNext();

	// fill scan groups with BG color
	unsigned short* grp0 = scanGroup[0], * grp1 = scanGroup[1];
	for (int i = 0; i < 4096; i++) {
		*(grp0++) = currentBGColor;
	}
	for (int i = 0; i < 4096; i++) {
		*(grp1++) = currentBGColor;
	}

	if (nesSettings.GetSetting(ST_StretchScreen) == 1) {
		for (int y = 0; y < 4; y++) {
			flushScanBuffer(0, 47, 56*y, 56*(y+1), 48 * 56 * 2);
			flushScanBuffer(348, 395, 56 * y, 56 * (y + 1), 48 * 56 * 2);
		}
	} else if (nesSettings.GetSetting(ST_StretchScreen) == 2) {
		for (int y = 0; y < 2; y++) {
			flushScanBuffer(0, 17, 112 * y, 112 * (y+1), 18 * 112 * 2);
			flushScanBuffer(378, 395, 112 * y, 112 * (y + 1), 18 * 112 * 2);
		}
	} else {
		for (int y = 0; y < 7; y++) {
			flushScanBuffer(0, 77, 32 * y, 32 * (y + 1), 78 * 32 * 2);
			flushScanBuffer(318, 395, 32 * y, 32 * (y + 1), 78 * 32 * 2);
		}
	}
}

void nes_ppu::renderClock() {
	// render the clock to the scanline buffer and dma it
	DmaWaitNext();
	unsigned short* clockData = scanGroup[curDMABuffer];

	nesFrontend.RenderTimeToBuffer(clockData);

	int clockX = 385 - CLOCK_WIDTH;
	int clockY = 223 - CLOCK_HEIGHT;
	flushScanBuffer(clockX, clockX + CLOCK_WIDTH - 1, clockY, clockY + CLOCK_HEIGHT, CLOCK_WIDTH * CLOCK_HEIGHT * 2);
}

void nes_ppu::renderFPS(int32 fps) {
	// render the fps to the scanline buffer and dma it
	DmaWaitNext();
	unsigned short* fpsBuffer = scanGroup[curDMABuffer];

	nesFrontend.RenderFPS(fps, fpsBuffer);

	int fpsX = 385 - CLOCK_WIDTH;
	int fpsY = 223 - CLOCK_HEIGHT;
	if (nesSettings.GetSetting(ST_ShowClock)) fpsY -= CLOCK_HEIGHT;
	flushScanBuffer(fpsX, fpsX + CLOCK_WIDTH - 1, fpsY, fpsY + CLOCK_HEIGHT, CLOCK_WIDTH * CLOCK_HEIGHT * 2);
}

#if 0
inline void RenderScanlineBufferWide1(unsigned char* scanlineSrc, unsigned int* scanlineDest) {
	for (int i = 0; i < 60; i++, scanlineSrc += 4) {
		*(scanlineDest++) = (ppu_workingPalette[scanlineSrc[0] >> 1] << 16) | ppu_workingPalette[scanlineSrc[1] >> 1];
		*(scanlineDest++) = (ppu_workingPalette[scanlineSrc[1] >> 1] << 16) | ppu_workingPalette[scanlineSrc[2] >> 1];
		*(scanlineDest++) = (ppu_workingPalette[scanlineSrc[2] >> 1] << 16) | ppu_workingPalette[scanlineSrc[3] >> 1];
	}
}

inline void RenderScanlineBufferWide2(unsigned char* scanlineSrc, unsigned int* scanlineDest) {
	for (int i = 0; i < 60; i++, scanlineSrc += 4) {
		*(scanlineDest++) = (ppu_workingPalette[scanlineSrc[0] >> 1] << 16) | ppu_workingPalette[scanlineSrc[0] >> 1];
		*(scanlineDest++) = (ppu_workingPalette[scanlineSrc[1] >> 1] << 16) | ppu_workingPalette[scanlineSrc[2] >> 1];
		*(scanlineDest++) = (ppu_workingPalette[scanlineSrc[3] >> 1] << 16) | ppu_workingPalette[scanlineSrc[3] >> 1];
	}
}

inline void RenderScanlineBuffer(unsigned char* scanlineSrc, unsigned int* scanlineDest) {
	for (int i = 0; i < 120; i++, scanlineSrc += 2) {
		*(scanlineDest++) = (ppu_workingPalette[scanlineSrc[0] >> 1] << 16) | ppu_workingPalette[scanlineSrc[1] >> 1];
	}
}
#else
extern "C" {
	void RenderScanlineBuffer_ASM(unsigned char* scanlineSrc, unsigned int* scanlineDest);
	void RenderScanlineBufferWide1_ASM(unsigned char* scanlineSrc, unsigned int* scanlineDest);
	void RenderScanlineBufferWide2_ASM(unsigned char* scanlineSrc, unsigned int* scanlineDest);
	void RenderScanlineBuffer_43_0_ASM(unsigned char* scanlineSrc, unsigned int* scanlineDest);
	void RenderScanlineBuffer_43_1_ASM(unsigned char* scanlineSrc, unsigned int* scanlineDest);
	void RenderScanlineBuffer_43_2_ASM(unsigned char* scanlineSrc, unsigned int* scanlineDest);
	void RenderScanlineBuffer_43_3_ASM(unsigned char* scanlineSrc, unsigned int* scanlineDest);
};
#define RenderScanlineBuffer RenderScanlineBuffer_ASM
#define RenderScanlineBufferWide1 RenderScanlineBufferWide1_ASM
#define RenderScanlineBufferWide2 RenderScanlineBufferWide2_ASM

typedef void(*func_renderScanline)(unsigned char*, unsigned int*);
func_renderScanline interlacedWideFuncs[2] = {
	RenderScanlineBufferWide1_ASM,
	RenderScanlineBufferWide2_ASM
};
func_renderScanline interlaced43Funcs[4] = {
	RenderScanlineBuffer_43_0_ASM,
	RenderScanlineBuffer_43_1_ASM,
	RenderScanlineBuffer_43_2_ASM,
	RenderScanlineBuffer_43_3_ASM
};

#endif

static inline void captureThumbLine(const unsigned short* row, int rowWidth, int screenX, int scanline) {
	if (scanline < 12 || scanline > 222 || (scanline - 12) % 6 != 0) {
		return;
	}
	uint16* dst = nesFrameThumb + ((scanline - 12) / 6) * THUMB_W;
	const unsigned short bg = nesPPU.currentBGColor;
	for (int c = 0; c < THUMB_W; c++) {
		int x = c * 6 + 3;
		unsigned short src = (x >= screenX && x < screenX + rowWidth) ? row[x - screenX] : bg;
		dst[c] = src;
	}
}

void nes_ppu::resolveScanline(int scrollOffset) {
	TIME_SCOPE();

	if (nesSettings.GetSetting(ST_StretchScreen) == 1) {
		const unsigned int bufferLines = 12;	// 600 bytes * 12 lines = 7200

		// resolve le line
		unsigned char* scanlineSrc = &scanlineBuffer[8 + scrollOffset];	// with clipping
		unsigned int* scanlineDest = (unsigned int*)(scanGroup[curDMABuffer] + 300 * curScan);
		interlaced43Funcs[(dmaFrame + scanline) & 1](scanlineSrc, scanlineDest);
		captureThumbLine(scanGroup[curDMABuffer] + 300 * curScan, 300, 42 + scanlineOffset, scanline);

		curScan++;
		if (curScan == bufferLines || scanline == 232) {
			const int startY = scanline - 9 - curScan + 1;
			nesCart.CaptureScanlineChunk(scanGroup[curDMABuffer], 300, startY, curScan);
			flushScanBuffer(48 + scanlineOffset, 347 + scanlineOffset, startY, scanline - 9, curScan * 300 * 2);
		}
	} else if (nesSettings.GetSetting(ST_StretchScreen) == 2) {
		const unsigned int bufferLines = 8;	// 720 bytes * 8 lines = 5760
		const unsigned int scanBufferSize = bufferLines * 360 * 2;

		// resolve le line
		unsigned char* scanlineSrc = &scanlineBuffer[8 + scrollOffset];	// with clipping
		unsigned int* scanlineDest = (unsigned int*)(scanGroup[curDMABuffer] + 360 * curScan);
		interlacedWideFuncs[(dmaFrame + scanline) & 1](scanlineSrc, scanlineDest);
		captureThumbLine(scanGroup[curDMABuffer] + 360 * curScan, 360, 12 + scanlineOffset, scanline);

		curScan++;
		if (curScan == bufferLines) {
			const int startY = scanline - 9 - bufferLines + 1;
			nesCart.CaptureScanlineChunk(scanGroup[curDMABuffer], 360, startY, bufferLines);
			flushScanBuffer(18 + scanlineOffset, 377 + scanlineOffset, startY, scanline - 9, scanBufferSize);
		}
	} else {
		const unsigned int bufferLines = 16;	// 480 bytes * 16 lines = 7680
		const unsigned int scanBufferSize = bufferLines * 240 * 2;

		// resolve le line
		unsigned char* scanlineSrc = &scanlineBuffer[8 + scrollOffset];	// with clipping
		unsigned int* scanlineDest = (unsigned int*)(scanGroup[curDMABuffer] + 240 * curScan);
		RenderScanlineBuffer(scanlineSrc, scanlineDest);
		captureThumbLine(scanGroup[curDMABuffer] + 240 * curScan, 240, 72 + scanlineOffset, scanline);

		curScan++;
		if (curScan == bufferLines) {
			const int startY = scanline - 9 - bufferLines + 1;
			nesCart.CaptureScanlineChunk(scanGroup[curDMABuffer], 240, startY, bufferLines);
			flushScanBuffer(78 + scanlineOffset, 317 + scanlineOffset, startY, scanline - 9, scanBufferSize);
		}
	}
}

void nes_ppu::finishFrame(bool bSkippedFrame) {
	// run frame timing
	const int speedPercent = nesSettings.GetEffectiveSpeedPercent();
	{
		// use TMU1 to establish time between frames
		static unsigned int counterStart = 0x7FFFFFFF;		// max int
		unsigned int counterRegs = 0x0004;
		unsigned int tmu1Clocks = 0;
		if (REG_TMU_TCR_1 != counterRegs || (REG_TMU_TSTR & 2) == 0) {
			// tmu1 needs to be set up
			REG_TMU_TSTR &= ~(1 << 1);

			REG_TMU_TCOR_1 = counterStart;   // max int
			REG_TMU_TCNT_1 = counterStart;
			REG_TMU_TCR_1 = counterRegs;    // max division, no interrupt needed

			// enable TMU1
			REG_TMU_TSTR |= (1 << 1);

			tmu1Clocks = 0;
		} else {
			// determine expected TMU1 based sim frame time (for 60.09 FPS)
			int32 simFrameTime = Ptune2_GetPLLFreq() * 235 >> Ptune2_GetPFCDiv();

			// PAL is slower (50 Hz)
			if (nesCart.isPAL) {
				simFrameTime = simFrameTime * 5 / 6;
			}

			// scale expected frame time by emulation speed percent
			simFrameTime = (simFrameTime * 100 + speedPercent / 2) / speedPercent;

			// clamp speed by waiting for frame time only on rendered frames, so accumulatedSimTime
			// is the expected amount of time needed to pass for correct speed
			static uint32 accumulatedSimTime = 0;
			accumulatedSimTime += simFrameTime;
			
			if (!bSkippedFrame) {
				tmu1Clocks = counterStart - REG_TMU_TCNT_1;

				// auto frameskip adjustment based on pre clamped time
				if (nesSettings.GetEffectiveSetting(ST_FrameSkip) == 0) {
					static int32 timeOffset = 0;
					timeOffset += tmu1Clocks - accumulatedSimTime;

					static int32 framesCollected = 0;
					if (++framesCollected >= 60) {
						if (timeOffset < -simFrameTime && nesPPU.autoFrameSkip != 0) {
							nesPPU.autoFrameSkip--;
						} else if (timeOffset > 0 && nesPPU.autoFrameSkip != 24) {
							nesPPU.autoFrameSkip++;
						}

						framesCollected = 0;
						timeOffset = 0;
					}
				}

				int rtcBackup = RTC_GetTicks();
				int rtcBudget = (1000 + speedPercent - 1) / speedPercent;
				int maxIter = 100000 / speedPercent + 1000;
				while (tmu1Clocks < accumulatedSimTime && RTC_GetTicks() - rtcBackup < rtcBudget && maxIter--) {
					// sleep .1 milliseconds at a time til we are ready for the frame
					CMT_Delay_micros(100);
					tmu1Clocks = counterStart - REG_TMU_TCNT_1;

					condSoundUpdate();
					input_pollKeys();
				}

				accumulatedSimTime = 0;
				counterStart = REG_TMU_TCNT_1;
			}
		}
	}

	if (!bSkippedFrame) {
		// frame end.. kill DMA operations to make sure they stay in sync
		DmaWaitNext();
		*((volatile unsigned*)MSTPCR0) &= ~(1 << 21);//Clear bit 21
		curScan = 0;
		dmaFrame++;
	}
}

#endif