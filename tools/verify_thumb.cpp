
#include <cstdio>
#include <cstring>
typedef unsigned char uint8;
typedef unsigned short uint16;

#define THUMB_W 32
#define THUMB_H 18

static inline uint8 thumbRgb565To332(uint16 color) {
	return ((color >> 8) & 0xE0) | ((color >> 6) & 0x1C) | ((color >> 3) & 0x03);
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

static uint16 oldPixels[64 * 36];

int main() {
	int fail = 0;
	const uint16 primaries[5] = { 0x0000, 0xF800, 0x07E0, 0x001F, 0xFFFF };
	for (int i = 0; i < 5; i++) {
		uint16 back = thumb332ToRgb565(thumbRgb565To332(primaries[i]));
		bool ok = back == primaries[i];
		printf("primary %04X -> %02X -> %04X %s\n", primaries[i], thumbRgb565To332(primaries[i]), back, ok ? "PASS" : "FAIL");
		if (!ok) fail++;
	}
	uint8 gray = thumbRgb565To332(0x8410);
	uint16 grayBack = thumb332ToRgb565(gray);
	bool grayOk = gray == 0x92 && grayBack == 0x9495;
	printf("gray 8410 -> %02X -> %04X %s\n", gray, grayBack, grayOk ? "PASS" : "FAIL");
	if (!grayOk) fail++;

	for (int y = 0; y < 36; y++) {
		for (int x = 0; x < 64; x++) {
			oldPixels[y * 64 + x] = (uint16)(((x & 0x1F) << 11) | ((y & 0x3F) << 5) | ((x ^ y) & 0x1F));
		}
	}
	uint8 newPixels[THUMB_W * THUMB_H];
	uint16 row[64];
	int pos = 0;
	for (int r = 0; r < THUMB_H; r++) {
		memcpy(row, oldPixels + pos, sizeof(row));
		pos += 64;
		for (int c = 0; c < THUMB_W; c++) {
			newPixels[r * THUMB_W + c] = thumbRgb565To332(row[c * 2]);
		}
		memcpy(row, oldPixels + pos, sizeof(row));
		pos += 64;
	}
	int bad = 0;
	for (int r = 0; r < THUMB_H; r++) {
		for (int c = 0; c < THUMB_W; c++) {
			uint8 expect = thumbRgb565To332(oldPixels[(r * 2) * 64 + c * 2]);
			if (newPixels[r * THUMB_W + c] != expect) bad++;
		}
	}
	printf("legacy downsample 64x36 -> 32x18: %d mismatches %s\n", bad, bad == 0 && pos == 64 * 36 ? "PASS" : "FAIL");
	if (bad || pos != 64 * 36) fail++;
	printf("mem: thumb=%d cache10=%d legacyBytes=%d newBytes=%d\n", THUMB_W * THUMB_H, 10 * THUMB_W * THUMB_H, 64 * 36 * 2, THUMB_W * THUMB_H);
	printf("%d failures\n", fail);
	return fail ? 1 : 0;
}
