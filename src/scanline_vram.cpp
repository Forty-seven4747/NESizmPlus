// Resolves scanline direct to VRAM (for use in emulator or WindowsSim)

#if !TARGET_PRIZM

#include "platform.h"
#include "debug.h"
#include "nes.h"
#include "settings.h"
#include "imageDraw.h"
#include "frontend.h"

void nes_ppu::resolveScanline(int scrollOffset) {
	TIME_SCOPE();

	if (nesPPU.scanline >= 13 && nesPPU.scanline <= 228) {
		if (nesSettings.GetSetting(ST_StretchScreen) == 1) {
			unsigned short* scanlineDest = ((unsigned short*)GetVRAMAddress()) + (nesPPU.scanline - 13) * 384 + 42 + scanlineOffset;
			unsigned char* scanlineSrc = &nesPPU.scanlineBuffer[8 + scrollOffset];	// with clipping
			const int interlacePixel = (nesPPU.frameCounter + nesPPU.scanline) & 3;
			for (int i = 0; i < 60; i++) {
				const uint16 pixels[4] = {
					workingPalette[(*scanlineSrc++) >> 1],
					workingPalette[(*scanlineSrc++) >> 1],
					workingPalette[(*scanlineSrc++) >> 1],
					workingPalette[(*scanlineSrc++) >> 1]
				};
				const uint16* pixel = pixels;
				for (int j = 0; j < 5; j++) {
					*(scanlineDest++) = *pixel;
					if (j != interlacePixel) pixel++;
				}
			}
		} else if (nesSettings.GetSetting(ST_StretchScreen) == 2) {
			unsigned short* scanlineDest = ((unsigned short*)GetVRAMAddress()) + (nesPPU.scanline - 13) * 384 + 12 + scanlineOffset;
			unsigned char* scanlineSrc = &nesPPU.scanlineBuffer[8 + scrollOffset];	// with clipping
			const bool bInterlace = (nesPPU.frameCounter + nesPPU.scanline) & 1;
			for (int i = 0; i < 120; i++) {
				const uint16 pixel1 = workingPalette[(*scanlineSrc++) >> 1];
				const uint16 pixel2 = workingPalette[(*scanlineSrc++) >> 1];
				*(scanlineDest++) = pixel1;
				*(scanlineDest++) = bInterlace ? pixel1 : pixel2;
				*(scanlineDest++) = pixel2;
			}
		} else {
			unsigned short* scanlineDest = ((unsigned short*)GetVRAMAddress()) + (nesPPU.scanline - 13) * 384 + 72 + scanlineOffset;
			unsigned char* scanlineSrc = &nesPPU.scanlineBuffer[8 + scrollOffset];	// with clipping
			for (int i = 0; i < 240; i++, scanlineSrc++) {
				*(scanlineDest++) = workingPalette[(*scanlineSrc) >> 1];
			}
		}
	}
}

void nes_ppu::renderBGOverscan() {

	unsigned short* scanlineDest = (unsigned short*)GetVRAMAddress();

	if (nesSettings.GetSetting(ST_StretchScreen) == 1) {
		for (int y = 0; y < 216; y++) {
			unsigned short* scanlineLeft = scanlineDest;
			unsigned short* scanlineRight = scanlineDest + (384 - 42);
			for (int i = 0; i < 42; i++) {
				*(scanlineLeft++) = currentBGColor;
				*(scanlineRight++) = currentBGColor;
			}
			scanlineDest += 384;
		}
	} else if (nesSettings.GetSetting(ST_StretchScreen) == 2) {
		for (int y = 0; y < 216; y++) {
			unsigned short* scanlineLeft = scanlineDest;
			unsigned short* scanlineRight = scanlineDest + (384 - 12);
			for (int i = 0; i < 12; i++) {
				*(scanlineLeft++) = currentBGColor;
				*(scanlineRight++) = currentBGColor;
			}
			scanlineDest += 384;
		}
	} else {
		for (int y = 0; y < 216; y++) {
			unsigned short* scanlineLeft = scanlineDest;
			unsigned short* scanlineRight = scanlineDest + (384 - 72);
			for (int i = 0; i < 72; i++) {
				*(scanlineLeft++) = currentBGColor;
				*(scanlineRight++) = currentBGColor;
			}
			scanlineDest += 384;
		}
	}
}

void nes_ppu::finishFrame(bool bSkippedFrame) {
	if (bSkippedFrame) {
		return;
	}

	Bdisp_PutDisp_DD();
}

static unsigned short progressSaved[4 * LCD_WIDTH_PX];
static bool progressSavedValid = false;

void renderProgressBar(int percent) {
	if (percent < 0) percent = 0;
	if (percent > 100) percent = 100;

	const int x = 0;
	const int w = LCD_WIDTH_PX;
	const int y = 0;
	const int h = 4;
	unsigned short* vram = (unsigned short*)GetVRAMAddress();
	if (!progressSavedValid) {
		for (int row = 0; row < h; row++) {
			memcpy(progressSaved + row * w, vram + row * LCD_WIDTH_PX, w * 2);
		}
		progressSavedValid = true;
	}

	int fill = w * percent / 100;
	for (int row = 0; row < h; row++) {
		unsigned short* line = vram + (y + row) * LCD_WIDTH_PX;
		for (int col = 0; col < w; col++) {
			line[col] = col < fill ? 0x7FFA : 0x2104;
		}
	}
	Bdisp_PutDisp_DD_stripe(y, y + h);
}

void clearProgressBar() {
	if (!progressSavedValid) {
		return;
	}

	const int w = LCD_WIDTH_PX;
	const int h = 4;
	unsigned short* vram = (unsigned short*)GetVRAMAddress();
	for (int row = 0; row < h; row++) {
		memcpy(vram + row * LCD_WIDTH_PX, progressSaved + row * w, w * 2);
	}
	progressSavedValid = false;
	Bdisp_PutDisp_DD_stripe(0, h);
}

void nes_ppu::renderClock() {
	unsigned short clockData[CLOCK_WIDTH * CLOCK_HEIGHT];
	PrizmImage clockImage = {
		CLOCK_WIDTH,CLOCK_HEIGHT,false, (uint8*) clockData
	};
	nesFrontend.RenderTimeToBuffer(clockData);

#if TARGET_WINSIM
	// image draw library expects big endian
	for (int32 i = 0; i < CLOCK_WIDTH * CLOCK_HEIGHT; i++) {
		EndianSwap(clockData[i]);
	}
#endif

	clockImage.Draw_Blit(378 - CLOCK_WIDTH, 215 - CLOCK_HEIGHT);
}

void nes_ppu::renderFPS(int32 fps) {
	unsigned short clockData[CLOCK_WIDTH * CLOCK_HEIGHT];
	PrizmImage clockImage = {
		CLOCK_WIDTH,CLOCK_HEIGHT,false, (uint8*)clockData
	};
	nesFrontend.RenderFPS(fps, clockData);

#if TARGET_WINSIM
	// image draw library expects big endian
	for (int32 i = 0; i < CLOCK_WIDTH * CLOCK_HEIGHT; i++) {
		EndianSwap(clockData[i]);
	}
#endif

	int y = 215 - CLOCK_HEIGHT;
	if (nesSettings.GetSetting(ST_ShowClock)) y -= CLOCK_HEIGHT;
	clockImage.Draw_Blit(378 - CLOCK_WIDTH, y);
}

#endif