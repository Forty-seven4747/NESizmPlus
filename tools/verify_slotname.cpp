
#include <cstdio>
#include <cstring>
#include <cstdlib>
typedef unsigned char uint8;
typedef unsigned short uint16;
typedef int int32;

static char captured[256];
static void Bfile_StrToName_ncpy(uint16* dst, const char* src, int len) {
    memset(dst, 0, 512);
    for (int i = 0; i < len && src[i]; i++) dst[i] = (unsigned char)src[i];
    for (int i = 0; i < 256; i++) captured[i] = (char)(dst[i] & 0xFF);
}

static void SetStateName(const char* romFile, int slot, uint16* intoName, int32 nameSize) {
	char saveStateFile[256];
	strcpy(saveStateFile, romFile);
	*(strrchr(saveStateFile, '.') + 1) = 0;
	strcat(saveStateFile, "fcs");
	if (slot > 0) {
		int len = strlen(saveStateFile);
		saveStateFile[len] = '0' + slot;
		saveStateFile[len + 1] = 0;
	}

	Bfile_StrToName_ncpy(intoName, saveStateFile, nameSize-1);
}


static void SetThumbName(const char* romFile, int slot, uint16* intoName, int32 nameSize) {
	const char* base = strrchr(romFile, '\\');
	base = base ? base + 1 : romFile;
	char thumbFile[256];
	sprintf(thumbFile, "\\\\fls0\\NZMPL\\%s", base);
	*(strrchr(thumbFile, '.') + 1) = 0;
	strcat(thumbFile, "fct");
	if (slot > 0) {
		int len = strlen(thumbFile);
		thumbFile[len] = '0' + slot;
		thumbFile[len + 1] = 0;
	}
	Bfile_StrToName_ncpy(intoName, thumbFile, nameSize - 1);
}

int main() {
    const char* rom = "\\\\fls0\\sub\\AccuracyCoin.nes";
    const char* expected[10] = {
        "\\\\fls0\\sub\\AccuracyCoin.fcs",
        "\\\\fls0\\sub\\AccuracyCoin.fcs1","\\\\fls0\\sub\\AccuracyCoin.fcs2","\\\\fls0\\sub\\AccuracyCoin.fcs3","\\\\fls0\\sub\\AccuracyCoin.fcs4",
        "\\\\fls0\\sub\\AccuracyCoin.fcs5","\\\\fls0\\sub\\AccuracyCoin.fcs6","\\\\fls0\\sub\\AccuracyCoin.fcs7","\\\\fls0\\sub\\AccuracyCoin.fcs8","\\\\fls0\\sub\\AccuracyCoin.fcs9"
    };
    const char* expectedThumb[10] = {
        "\\\\fls0\\NZMPL\\AccuracyCoin.fct",
        "\\\\fls0\\NZMPL\\AccuracyCoin.fct1","\\\\fls0\\NZMPL\\AccuracyCoin.fct2","\\\\fls0\\NZMPL\\AccuracyCoin.fct3","\\\\fls0\\NZMPL\\AccuracyCoin.fct4",
        "\\\\fls0\\NZMPL\\AccuracyCoin.fct5","\\\\fls0\\NZMPL\\AccuracyCoin.fct6","\\\\fls0\\NZMPL\\AccuracyCoin.fct7","\\\\fls0\\NZMPL\\AccuracyCoin.fct8","\\\\fls0\\NZMPL\\AccuracyCoin.fct9"
    };
    int fail = 0;
    for (int slot = 0; slot < 10; slot++) {
        uint16 name[256];
        memset(captured, 0, sizeof(captured));
        SetStateName(rom, slot, name, 256);
        bool ok = strcmp(captured, expected[slot]) == 0;
        printf("slot %d -> %s %s\n", slot, captured, ok ? "PASS" : "FAIL");
        if (!ok) fail++;
        memset(captured, 0, sizeof(captured));
        SetThumbName(rom, slot, name, 256);
        bool ok2 = strcmp(captured, expectedThumb[slot]) == 0;
        printf("thumb %d -> %s %s\n", slot, captured, ok2 ? "PASS" : "FAIL");
        if (!ok2) fail++;
    }
    printf("%d/20 passed\n", 20 - fail);
    return fail ? 1 : 0;
}
