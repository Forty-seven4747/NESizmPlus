#include "platform.h"
#include "debug.h"

#include "settings.h"

EmulatorSettings nesSettings;

struct SettingInfo {
	SettingType type;
	SettingGroup group;
	bool available;
	int defaultValue;
	int numValues;
	const char* name;
	const char** values;
	const char* help;
};

/*
	System
		Autosave - Whether the game auto saves the state of the game when exiting with menu key
			[On, Off]
		Overclock - Whether to enable calculator overclocking for faster emulation (will drain battery faster!)
			[On, Off]
		Frame Skip - How many frames are skipped for each rendered frame
			[Auto, 0, 1, 2, 3, 4]
		Speed - What target speed to emulate at. Can be useful to make some games easier to play
			[Unclamped, 100%, 90%, 80%, 50%]
		Back - Return to Options
	Controls
		Remap Keys - Map the controller buttons to new keys
		Two Players - Whether to enable two players (map keys again if enabled)
			[On, Off]
		Turbo Speed - What frequency turbo buttons should toggle (games can struggle with very fast speed)
			[Disabled, 5 hz, 10 hz, 15 hz, 20 hz]
		Back - Return to Options
	Video
		Palette - Select from a prebuilt color palette, or a
			[FCEUX, Blargg, Custom]
		Background - Select a background image when playing (see readme for custom background support)
			[Game BG Color, Warp Field, Old TV, Black, Custom]
		Back - Return to Options
	Sound
		Enable - Whether sounds are enabled or not
			[On, Off]
		Sample Rate - Select sample rate quality (High = slower speed)
			[Low, High]
		Back - Return to Options
*/

static const char* OffOn[] = {
	"Off",
	"On"
};

static const char* FrameSkipOptions[] = {
	"Auto",
	"None",
	"1",
	"2",
	"3",
	"4"
};

static const char* SpeedOptions[] = {
	"Custom",
	"1%",
	"25%",
	"50%",
	"75%",
	"100%",
	"200%",
	"400%"
};

// Percent of real time for each Speed option; index 0 uses customSpeed
static const int SpeedPercents[] = {
	0, 1, 25, 50, 75, 100, 200, 400
};

static const char* TurboKeyOptions[] = {
	"30 Hz",
	"15 Hz",
	"8 Hz",
	"4 Hz",
	"2 Hz"
};

static const char* PaletteOptions[] = {
	"FCEUX",
	"NES Classic",
	"Smooth (FBX)",
	"Custom"
};

static const char* BackgroundOptions[] = {
	"Warp",
	"TV",
	"Game BG Color",
	"Black"
};

static const char* OverclockOptions[] = {
	"Off",
	"150%",
	"200%",
};

static const char* StretchOptions[] = {
	"Off",
	"4:3",
	"Wide",
};

static const char* ClockOptions[] = {
	"Off",
	"24 Hour",
	"12 Hour",
};

static const char* AccuracyOptions[] = {
	"Standard",
	"Full"
};

static SettingInfo infos[] = {
	{ ST_AutoSave,			SG_Deprecated,	false,	0,	2,	"Auto Save",		OffOn,				""}, // decided to go with always auto SRAM save, manual state save
	{ ST_OverClock,			SG_System,		true,   0,  3,  "Overclock",		OverclockOptions,	"Increase calculator clock speed to\nimprove performance (costs battery)"},
	{ ST_FrameSkip,			SG_System,		true,	0,  6,	"Frame Skip",		FrameSkipOptions,	"Number of frames to skip when\ndrawing screen to improve speed"},
	{ ST_Speed,				SG_System,		true,	5,	8,	"Speed",			SpeedOptions,		"Desired emulation speed 1-400%.\nChoose a preset or Custom."},
	{ ST_TwoPlayer,			SG_Deprecated,	false,	0,	2,	"2 Player Mode",	OffOn,				""}, // to use 2 players, just define 2nd player keys
	{ ST_TurboSetting,		SG_Controls,	true,	2,	5,	"Turbo Key",		TurboKeyOptions,	"Repeat speed of key presses\nwhen using a turbo key."},
	{ ST_Palette,			SG_Video,		true,	0,	4,	"Palette",			PaletteOptions,		""},
	{ ST_Background,		SG_Video,		true,	0,	4,	"Background",		BackgroundOptions,	"Select the background behind the\ngame screen when playing"},
	{ ST_SoundEnabled,		SG_Sound,		true,	0,	2,	"Sound",			OffOn,				"Enable sound. Requires a 2.5mm\nto 3.5 mm adaptor in top port"},
	{ ST_SoundQuality,		SG_Sound,		true,	0,  2,  "Extra FX",			OffOn,				"Enable extra sound processing.\nCloser emulation at cost of speed."},
	{ ST_DimScreen,			SG_Video,		false,	0,  2,  "Dim Screen",		OffOn,				""}, // now use the brightness option
	{ ST_StretchScreen,		SG_Video,		true,	0,  3,  "Stretch",			StretchOptions,		"Whether to stretch game screen\n4:3 is closest to original system"},
	{ ST_ShowClock,			SG_Video,		true,	0,  3,  "Show Clock",		ClockOptions,		"Enable to show current system\ntime in bottom corner."},
	{ ST_Brightness,		SG_Video,		true,	5, 11,  "Brightness",		nullptr,			""},
	{ ST_Color,				SG_Video,		true,	5, 11,  "Color",			nullptr,			""},
	{ ST_ShowFPS,			SG_System,		true,	0,  2,  "Show FPS",			OffOn,				"Enable to show current frames\nper second in bottom right."},
	{ ST_Accuracy,			SG_System,		true,	0,  2,  "Accuracy",			AccuracyOptions,	"Standard: fast core.\nFull: cycle CPU and dot PPU core,\nlocked 100%, no skip, Extra FX on.\nMuch slower, drains battery."},
};

const char* EmulatorSettings::GetSettingName(SettingType setting) {
	return infos[setting].name;
}

const char* EmulatorSettings::GetSettingHelp(SettingType setting) {
	return infos[setting].help;
}

const char* EmulatorSettings::GetSettingValueName(SettingType setting, uint8 value) {
	if (infos[setting].values == nullptr)
		return nullptr;

	return infos[setting].values[value];
}

int EmulatorSettings::GetNumValues(SettingType setting) {
	return infos[setting].numValues;
}

SettingGroup EmulatorSettings::GetSettingGroup(SettingType setting) {
	return infos[setting].group;
}

bool EmulatorSettings::GetSettingAvailable(SettingType setting) {
	return infos[setting].available;
}

void EmulatorSettings::SetDefaults() {
	memset(this, 0, sizeof(EmulatorSettings));
	customSpeed = 100;
	temporarySpeed = 0;

	// by default P2 is unmapped
	keyMap[NES_P1_A] = 78;			// SHIFT
	keyMap[NES_P1_B] = 68;			// OPTN
	keyMap[NES_P1_TURBO_A] = 77;	// Alpha
	keyMap[NES_P1_TURBO_B] = 67;	// X^2
	keyMap[NES_P1_SELECT] = 39;		// F5
	keyMap[NES_P1_START] = 29;		// F6
	keyMap[NES_P1_RIGHT] = 27;
	keyMap[NES_P1_LEFT] = 38;
	keyMap[NES_P1_UP] = 28;
	keyMap[NES_P1_DOWN] = 37;
	keyMap[NES_SAVESTATE] = 43;		// 'S'
	keyMap[NES_LOADSTATE] = 25;		// 'L'
	keyMap[NES_FASTFORWARD] = 57;	// '^'
	keyMap[NES_VOL_UP] = 42;	// '+'
	keyMap[NES_VOL_DOWN] = 32;	// '-'
	keyMap[NES_SCREENSHOT] = 79;	// F1

	// simulator only defaults
#if TARGET_WINSIM
	keyMap[NES_SAVESTATE] = 59;		// maps to F3
	keyMap[NES_LOADSTATE] = 49;		// maps to F4
#endif

	for (int i = 0; i < (int)MAX_SETTINGS; i++) {
		DebugAssert(infos[i].type == i);
		values[i] = infos[i].defaultValue;
	}
}

void EmulatorSettings::IncSetting(SettingType type) {
	values[type]++;
	if (values[type] >= infos[type].numValues) {
		values[type] = 0;
	}
}

void EmulatorSettings::SetSetting(SettingType type, int value) {
	if (value >= 0 && value < infos[type].numValues) {
		values[type] = (uint8)value;
	}
}

void EmulatorSettings::SetCustomSpeed(int percent) {
	if (percent < 1) percent = 1;
	if (percent > 400) percent = 400;
	customSpeed = (uint16)percent;
}

int EmulatorSettings::GetSpeedPercent() const {
	int index = values[ST_Speed];
	if (index == 0) {
		int percent = customSpeed;
		if (percent < 1) percent = 1;
		if (percent > 400) percent = 400;
		return percent;
	}
	if (index >= 8) {
		return 100;
	}
	return SpeedPercents[index];
}

void EmulatorSettings::SetTemporarySpeed(int percent) {
	if (percent < 1) percent = 1;
	if (percent > 400) percent = 400;
	temporarySpeed = (uint16)percent;
}

void EmulatorSettings::ClearTemporarySpeed() {
	temporarySpeed = 0;
}

bool EmulatorSettings::IsFullAccuracy() const {
	return values[ST_Accuracy] != 0;
}

int EmulatorSettings::GetEffectiveSetting(SettingType type) const {
	if (IsFullAccuracy()) {
		if (type == ST_Speed) return 5;
		if (type == ST_FrameSkip) return 1;
		if (type == ST_OverClock) return 0;
		if (type == ST_SoundQuality) return 1;
	}
	return values[type];
}

int EmulatorSettings::GetEffectiveSpeedPercent() const {
	if (IsFullAccuracy()) {
		return 100;
	}
	if (temporarySpeed >= 1 && temporarySpeed <= 400) {
		return temporarySpeed;
	}
	return GetSpeedPercent();
}

static const char* settingsDir = "Nesizm";
static const char* settingsFile = "Settings";

static bool RecentFileExists(const char* relPath) {
	if (!relPath || !relPath[0]) {
		return false;
	}
	char full[160];
	strncpy(full, "\\\\fls0\\", sizeof(full) - 1);
	full[sizeof(full) - 1] = 0;
	strncat(full, relPath, sizeof(full) - 8);
	unsigned short name[256];
	Bfile_StrToName_ncpy(name, full, 255);
	int file = Bfile_OpenFile_OS(name, READ, 0);
	if (file < 0) {
		return false;
	}
	Bfile_CloseFile_OS(file);
	return true;
}

void EmulatorSettings::Load() {
	SetDefaults();

	int len = 0;
	if (!MCSGetDlen2((unsigned char*)settingsDir, (unsigned char*)settingsFile, &len) && len > 0 && len < 1024) {
		uint8 contents[1024];
		ProgressGuard progress(len);

		if (!MCSGetData1(0, len, &contents[0])) {
			advanceProgress(len);
			int cur = 0;
			uint8 numItems = contents[cur++];
			for (int i = 0; i < numItems && cur + 2 <= len; i++) {
				uint8 setting = contents[cur++];
				uint8 value = contents[cur++];
				if (setting < MAX_SETTINGS) {
					values[setting] = value;
				}
			}
			if (cur >= len) {
				contents[0] = 0;
			} else {
				uint8 numKeys = contents[cur++];
				if (numKeys == NES_MAX_KEYS || numKeys == NES_MAX_KEYS - 1) {
					for (int i = 0; i < numKeys && cur < len; i++) {
						keyMap[i] = contents[cur++];
					}
				}
			}

			int remain = len - cur;
			if (remain >= 128) {
				memcpy(continueFile, &contents[cur], 128);
				continueFile[127] = 0;
				cur += 128;
			} else if (remain >= 48) {
				memcpy(continueFile, &contents[cur], 48);
				continueFile[47] = 0;
				cur += 48;
			}

			// load faqOffset if in this version
			if (cur <= len - 4) {
				memcpy(&faqPosition, &contents[cur], 4);
				cur += 4;
			}

			// load custom speed if present
			if (cur <= len - 2) {
				uint16 storedSpeed = 0;
				memcpy(&storedSpeed, &contents[cur], 2);
				cur += 2;
				if (storedSpeed >= 1 && storedSpeed <= 400) {
					customSpeed = storedSpeed;
				}
			}

			if (cur <= len - (int)sizeof(recentFiles)) {
				memcpy(recentFiles, &contents[cur], sizeof(recentFiles));
				cur += sizeof(recentFiles);
			}
			for (int i = 0; i < 4; i++) {
				recentFiles[i][127] = 0;
			}

			char valid[MAX_RECENT_FILES][128];
			int validCount = 0;
			if (continueFile[0] && RecentFileExists(continueFile)) {
				strncpy(valid[validCount], continueFile, 127);
				valid[validCount][127] = 0;
				validCount++;
			}
			for (int i = 0; i < 4 && validCount < MAX_RECENT_FILES; i++) {
				if (!recentFiles[i][0] || !RecentFileExists(recentFiles[i])) {
					continue;
				}
				bool duplicate = false;
				for (int j = 0; j < validCount; j++) {
					if (strcmp(valid[j], recentFiles[i]) == 0) {
						duplicate = true;
						break;
					}
				}
				if (duplicate) {
					continue;
				}
				strncpy(valid[validCount], recentFiles[i], 127);
				valid[validCount][127] = 0;
				validCount++;
			}
			memset(continueFile, 0, sizeof(continueFile));
			memset(recentFiles, 0, sizeof(recentFiles));
			if (validCount > 0) {
				strncpy(continueFile, valid[0], 127);
				for (int i = 1; i < validCount; i++) {
					strncpy(recentFiles[i - 1], valid[i], 127);
				}
			}
		}
	}

	if (getDeviceType() == DT_CG50) {
		infos[ST_OverClock].available = false;
	} else {
		infos[ST_OverClock].available = true;
	}
}

const char* EmulatorSettings::GetContinueFile() {
	if (continueFile[0]) {
		return continueFile;
	} else {
		return 0;
	}
}

void EmulatorSettings::SetContinueFile(const char* romFile) {
	if (romFile && romFile[0] && strlen(romFile) < sizeof(continueFile)) {
		AddRecentFile(romFile);
	} else {
		continueFile[0] = 0;
	}
}

const char* EmulatorSettings::GetRecentFile(int index) const {
	if (index == 0) {
		return continueFile[0] ? continueFile : 0;
	}
	if (index < 1 || index >= MAX_RECENT_FILES) {
		return 0;
	}
	if (recentFiles[index - 1][0]) {
		return recentFiles[index - 1];
	}
	return 0;
}

void EmulatorSettings::AddRecentFile(const char* romFile) {
	if (!romFile || !romFile[0] || strlen(romFile) >= sizeof(continueFile)) {
		return;
	}
	char target[128];
	strncpy(target, romFile, sizeof(target) - 1);
	target[sizeof(target) - 1] = 0;
	if (strcmp(continueFile, target) == 0) {
		return;
	}
	int pos = 3;
	for (int i = 0; i < 4; i++) {
		if (strcmp(recentFiles[i], target) == 0) {
			pos = i;
			break;
		}
	}
	for (int i = pos; i > 0; i--) {
		strcpy(recentFiles[i], recentFiles[i - 1]);
	}
	strcpy(recentFiles[0], continueFile);
	strcpy(continueFile, target);
}

void EmulatorSettings::Save() {
	uint8 contents[1024];
	memset(contents, 0, sizeof(contents));
	int32 size = 1;
	contents[0] = 0;
	for (int32 i = 0; i < (int)MAX_SETTINGS; i++) {
		if (values[i] != infos[i].defaultValue) {
			contents[0]++;
			contents[size++] = i;
			contents[size++] = values[i];
		}
	}
	contents[size++] = NES_MAX_KEYS;
	for (int i = 0; i < NES_MAX_KEYS; i++) {
		contents[size++] = keyMap[i];
	}

	memcpy(&contents[size], continueFile, 128);
	size += 128;

	memcpy(&contents[size], &faqPosition, 4);
	size += 4;

	memcpy(&contents[size], &customSpeed, 2);
	size += 2;

	memcpy(&contents[size], recentFiles, sizeof(recentFiles));
	size += sizeof(recentFiles);

	while (size % 4 != 0) size++;
	DebugAssert(size < (int)sizeof(contents));
	if (size > (int)sizeof(contents)) return;

	MCS_CreateDirectory((unsigned char*)settingsDir);
	MCS_WriteItem((unsigned char*)settingsDir, (unsigned char*)settingsFile, 0, size, (int)(&contents[0]));
}