#define WIN32_LEAN_AND_MEAN
#include "../ext/MinHook/MinHook.h"
#if _WIN64 
#pragma comment(lib, "../ext/MinHook/libMinHook.x64.lib")
#else
#pragma comment(lib, "../ext/MinHook/libMinHook.x86.lib")
#endif

#include "../ext/ImGui/imgui.h"
#include "../ext/ImGui/imgui_impl_win32.h"
#include "../ext/ImGui/imgui_impl_dx11.h"
#include <d3d11.h>
#pragma comment(lib, "d3d11.lib")

#include <Windows.h>
#include <iostream>
#include <psapi.h>
#include <vector>
#include <cstdint>
#include <cmath> // For sin and cos functions
#include <mmsystem.h>  // for playing sounds
#pragma comment(lib, "Winmm.lib")  // for playing sounds

#include "globals.h"

#include <fstream>   // for std::ifstream
#include <string>    // for std::string, std::getline
#include <algorithm> // for std::clamp
#include "../ext/assets/Font.h"

// Globals
HINSTANCE dll_handle;
bool Detach_ImGui = false;
bool show = false; // used to toggle menu

// Gets "mgs4.exe" base module address
HMODULE hModule = GetModuleHandle(NULL);
uintptr_t moduleBase = reinterpret_cast<uintptr_t>(hModule);

// Invulnerable
uintptr_t JumpBack0{};
bool invulnerable_Flag{ 0 };

// Infinite Health
uintptr_t JumpBack1{};
bool infiniteHP_Flag{ false };

// Enemy State
bool enemy_Flag{ false };
bool KillAllEnemies_Flag{ false };
bool SleepAllEnemies_Flag{ false };
uintptr_t JumpBack14{};
// One Hit Kill
//bool ohk_Flag{ 0 };

// player stats
bool player_Flag{ false };
bool toggle0{};
static uint16_t hpValue{};
bool toggle11{};
static uint16_t MGR_hpValue{};
bool toggle1{};
static uint16_t psycheValue{};
bool toggle2{};
static uint16_t stressValue{};
bool toggle3{};
static uint16_t batteryValue{};
bool toggle9{};
static int dpValue{};
// items
bool items_Flag{ false };
bool itemsAddy_Flag{ false };
bool toggle10{};
static uint16_t stunGValue{};
bool toggle4{};
static uint16_t rationValue{};
bool toggle5{};
static uint16_t noodlesValue{};
bool toggle6{};
static uint16_t regainValue{};
bool toggle7{};
static uint16_t pentazeminValue{};
bool toggle8{};
static uint16_t compressValue{};

// No Reload
bool NoReload_Flag{ false };
uintptr_t conditionaljumpA{ moduleBase + 0x6E3C7 };
uintptr_t JumpBack3{};
// Infinite Ammo (Firearms)
bool infiniteAmmo_Flag{ false };
uintptr_t JumpBack4{};
// Infinite Ammo (Throwables)
uintptr_t JumpBack16{};
// Infinite Suppressors
bool InfiniteSuppressors_Flag{ false };
uintptr_t JumpBack8{};

// variables for Give Weapon, Bullets (Ammo) and Items (imgui combo)
static int masterCategoryIdx = 0;
static int masterItemIdx = 0;
static int masterWeaponStateIdx = 2; // defaults to 'Unlock' (2) for weapons
static uint32_t itemQuantity = 1; // defaults to 1 for items
static uint32_t bulletQuantity = 100;  // defaults to 100 bullets for ammo
static const uint32_t step = 1;
static const uint32_t step_fast = 10;
static ImGuiTextFilter masterFilter;

// Stealth Camo
bool stealthCamo_Flag{};
uintptr_t JumpBack5{};
// Stealth (Overdrive)
bool Stealth_Overdrive_Flag{ false };
uintptr_t JumpBack17{};
uintptr_t callback1{ moduleBase + 0xB3D490 };
// Stealth (Ghost)
bool Stealth_Ghost_Flag{ false };
uintptr_t JumpBack18{};
// No Alerts
uintptr_t JumpBack2{};

// Player Movement Speed
bool speed1_Flag{ false };
float playerSpeed{ 100.0f };
// Get View Angles
uintptr_t JumpBack6{};
uintptr_t pitch{};
// Get Player Coordinates
uintptr_t JumpBack7{};
uintptr_t pCoords{};

// Psyche LOctopus / RRaven
bool oht_Flag{ false };
uintptr_t JumpBack9{};
// Psyche CWolf
uintptr_t JumpBack10{};
// Psyche Vamp
uintptr_t JumpBack11{};
// Psyche Gekkos
uintptr_t JumpBack12{};
// Psyche Beautys
uintptr_t JumpBack13{};
// Psyche regular Enemy NPCs
uintptr_t JumpBack15{};

bool insertLast = false;
bool num0Last = false, num1Last = false, num2Last = false, num3Last = false, num4Last = false;
bool num5Last = false, num6Last = false, num7Last = false, num8Last = false, num9Last = false;
bool altNum0Last = false;

// Function for access rights to a specific memory with specific length ... setting bytes / hook/inject
bool Far_Hook(void* hookAddress, void* functionA, size_t len)
{

	if (len < 14)
	{
		return false;
	}

	DWORD protection;
	VirtualProtect(hookAddress, len, PAGE_EXECUTE_READWRITE, &protection);

	memset(hookAddress, 0x00, len);

	*(WORD*)hookAddress = 0x25FF; //Far jump
	*(uintptr_t*)((uintptr_t)hookAddress + 6) = (uintptr_t)(functionA);

	if (len > 14)
	{
		uintptr_t nop_offset = (uintptr_t)hookAddress + 14;

		memset((void*)nop_offset, 0x90, len - 14);
	}
	FlushInstructionCache(GetCurrentProcess(), hookAddress, len);

	DWORD temp;
	VirtualProtect(hookAddress, len, protection, &temp);

	return true;
}

// Function for restoring bytes back 
void setmemory_back(void* AddressHere, BYTE* value, unsigned int Length)
{
	DWORD Protector;
	VirtualProtect(AddressHere, Length, PAGE_EXECUTE_READWRITE, &Protector);

	memcpy(AddressHere, value, Length); // No need to cast value to BYTE*
	FlushInstructionCache(GetCurrentProcess(), AddressHere, Length);

	DWORD Temporary;
	VirtualProtect(AddressHere, Length, Protector, &Temporary);
}

namespace mem
{
	uintptr_t FindAddress(uintptr_t ptr, std::vector<unsigned int> offsets)
	{
		uintptr_t address = ptr;
		for (unsigned int i = 0; i < offsets.size(); ++i)
		{
			address = *(uintptr_t*)address;

			if (address == NULL)
			{
				break;
			}

			address += offsets[i];
		}
		return address;
	}

	void Nop(BYTE* dst, unsigned int size)
	{
		DWORD oldprotect;
		VirtualProtect(dst, size, PAGE_EXECUTE_READWRITE, &oldprotect);
		memset(dst, 0x90, size);
		FlushInstructionCache(GetCurrentProcess(), dst, size);
		VirtualProtect(dst, size, oldprotect, &oldprotect);
	}

	void Patch(BYTE* dst, const BYTE* src, unsigned int size)
	{
		DWORD oldprotect;
		VirtualProtect(dst, size, PAGE_EXECUTE_READWRITE, &oldprotect);
		memcpy(dst, src, size);
		FlushInstructionCache(GetCurrentProcess(), dst, size);
		VirtualProtect(dst, size, oldprotect, &oldprotect);
	}

	// toggle function (helper function that handles both NOPing and restoring the bytes back)
	void ToggleNop(BYTE* dst, const BYTE* origBytes, unsigned int size, bool enable)
	{
		if (enable)
		{
			mem::Nop(dst, size);
		}
		else
		{
			mem::Patch(dst, origBytes, size);
		}
	}
}

void deactivate_All()
{
	invulnerable_Flag = false;
	//ohk_Flag = false;
	enemy_Flag = false;
	KillAllEnemies_Flag = false;
	SleepAllEnemies_Flag = false;
	infiniteHP_Flag = false;
	NoReload_Flag = false;
	infiniteAmmo_Flag = false;
	InfiniteSuppressors_Flag = false;
	stealthCamo_Flag = false;
	Stealth_Overdrive_Flag = false;
	Stealth_Ghost_Flag = false;
	speed1_Flag = false;
	player_Flag = false;
	items_Flag = false;
	itemsAddy_Flag = false;
	oht_Flag = false;
	toggle0 = false;
	toggle1 = false;
	toggle2 = false;
	toggle3 = false;
	toggle4 = false;
	toggle5 = false;
	toggle6 = false;
	toggle7 = false;
	toggle8 = false;
	toggle9 = false;
	toggle10 = false;
	toggle11 = false;

	mem::Patch(
		reinterpret_cast<BYTE*>(moduleBase + 0xB2A240),
		reinterpret_cast<const BYTE*>("\xE8\x1B\x31\x01\x00"),  // restore original bytes for silent footsteps stealth cheat
		5);

	mem::Patch(
		reinterpret_cast<BYTE*>(moduleBase + 0x6CE3B),
		reinterpret_cast<const BYTE*>("\x66\x89\x48\x14"),  // restore original bytes for infinite items cheat
		4);
}

void PlayerSpeed_Function()
{
	float currentSpeed = playerSpeed;

	if (GetAsyncKeyState('Z') & 0x8000)  // Speed up
	{
		currentSpeed = playerSpeed * 2.0f;
	}
	else if (GetAsyncKeyState('C') & 0x8000)  // Slow down
	{
		currentSpeed = playerSpeed / 2.0f;
	}
	
	if (GetAsyncKeyState(VK_CAPITAL) & 0x8000)  // Forwards (in the direction the mouse is facing)
	{
		if (pCoords && pitch)
		{
			float yawVX = *(float*)(uintptr_t)(pitch + 0x0);
			float yawVY = *(float*)(uintptr_t)(pitch + 0x8);
			
			float posX = *(float*)(uintptr_t)(pCoords + 0x0);
			float posZ = *(float*)(uintptr_t)(pCoords + 0x8);

			*(float*)((uintptr_t)pCoords + 0x0) = posX + currentSpeed * yawVY;
			*(float*)((uintptr_t)pCoords + 0x8) = posZ + currentSpeed * yawVX * -1.0f;
		}
	}

	if (GetAsyncKeyState('X') & 0x8000)  // Upwards (for flying)
	{
		if (pCoords)
		{
			float posY = *(float*)(uintptr_t)(pCoords + 0x4);
			
			*(float*)((uintptr_t)pCoords + 0x4) = posY + currentSpeed;
		}
	}

	if (GetAsyncKeyState('Y') & 0x8000)  // Downwards (in case player went to the roof of a building and needs to come back down)
	{
		if (pCoords)
		{
			float posY = *(float*)(uintptr_t)(pCoords + 0x4);

			*(float*)((uintptr_t)pCoords + 0x4) = posY - currentSpeed;
		}
	}
}

enum WeaponID : int
{
	// HANDGUNS
	MK_2_PISTOL = 0x2,
	OPERATOR = 0x3,
	GSR = 0x7,
	FIVE_SEVEN = 0x6,
	PMM = 0x5,
	PSS = 0xE,
	G18C = 0xF,
	MK_23 = 0x4,
	RACE_GUN = 0xC,
	TYPE_17 = 0x10,
	D_E = 0x8,
	D_E_L_B = 0x9,
	_1911_CUSTOM = 0xB,
	THOR_45_70 = 0xA,
	SOLAR_GUN = 0xD,

	// SUBMACHINE GUNS
	P90 = 0x14,
	M10 = 0x13,
	MP7 = 0x11,
	VZ_83 = 0x17,
	BIZON = 0x15,
	MP5SD2 = 0x12,
	PATRIOT = 0x16,

	// RIFLES
	AK102 = 0x19,
	M4_CUSTOM = 0x18,
	MK_17 = 0x1E,
	G3A3 = 0x1A,
	FAL_CARBINE = 0x1C,
	AN94 = 0x1B,
	XM8 = 0x1F,
	TANEGASHIMA = 0x1D,
	M14EBR = 0x2A,
	DSR_1 = 0x29,
	SVD = 0x2C,
	VSS = 0x27,
	MOSIN_NAGANT = 0x2B,
	M82A2 = 0x28,
	RAIL_GUN = 0x2D,

	// OTHER FIREARMS
	HK21E = 0x21,
	M60E4 = 0x23,
	PKM = 0x22,
	MK_46_MOD1 = 0x20,
	TWIN_BARREL = 0x24,
	M870_CUSTOM = 0x25,
	SAIGA12 = 0x26,
	XM25 = 0x2F,
	MGL_140 = 0x2E,
	RPG_7 = 0x32,
	M72A3 = 0x33,
	JAVELIN = 0x31,
	FIM_92A = 0x30,

	// EXPLOSIVES
	GRENADE = 0x34,
	PETRO_BOMB = 0x3D,
	WP_G = 0x35,
	STUN_G = 0x36,
	CHAFF_G = 0x37,
	SMOKE_G = 0x38,
	SMOKE_G_Y = 0x3B,
	SMOKE_G_R = 0x39,
	SMOKE_G_B = 0x3C,
	SMOKE_G_G = 0x3A,
	CLAYMORE = 0x40,
	S_G_MINE = 0x41,
	C4 = 0x42,
	S_G_SATCHEL = 0x43,
	
	// ETC
	STUN_KNIFE = 0x1,
	MAGAZINE = 0x3E,
	PLAYBOY = 0x45,
	EMOTION_MAG = 0x46,
	MANTIS_DOLL = 0x47,
	SORROW_DOLL = 0x48,
	//EMP_GRENADE = 0x3F,
	//SOP_DESTAB = 0x44,
};

enum BulletID : int
{
	ANEST_22 = 0x1,
	LAUGH_22 = 0x3,
	RAGE_22 = 0x4,
	CRY_22 = 0x5,
	SCREAM_22 = 0x2,
	ANEST_7_62MM = 0x6,
	LAUGH_7_62MM = 0x8,
	RAGE_7_62MM = 0x9,
	CRY_7_62MM = 0xA,
	SCREAM_7_62MM = 0x7,
	_9_X_23MM = 0xB,
	_45_70 = 0xD,
	_45ACP = 0xC,
	_50AE = 0xE,
	_50BMR = 0xF,
	_4_6_X_30MM = 0x10,
	_5_45_X_39MM = 0x11,
	_5_56_X_45MM = 0x12,
	_5_7_X_28MM = 0x13,
	_7_62_X_42MM = 0x14,
	_7_62_X_51MM = 0x15,
	_7_62_X_54R = 0x16,
	_7_62_X_67MM = 0x1A,
	_9_X_18MM = 0x17,
	_9_X_19MM = 0x18,
	_9_X_39MM = 0x19,
	RAIL_GUN_AMMO = 0x3C,
	LEAD_BALL = 0x1B,
	_12GA_00_BUCK = 0x1C,
	_12GA_SLUG = 0x1D,
	_12GA_V_RING = 0x1E,
	_40MM_GRENADE_GP30 = 0x1F,
	_40MM_GRENADE = 0x20,
	_40MM_WP_G = 0x21,
	_40MM_STUN_G = 0x22,
	_40MM_SMOKE_G = 0x23,
	_25MM_ABG = 0x24,
	RPG_7_AMMO = 0x27,
	M72A3_AMMO = 0x28,
	JAVELIN_AMMO = 0x26,
	FIM_92A_AMMO = 0x25,

	// EXPLOSIVES & MISC (AMMO)
	GRENADE_AMMO = 0x29,
	PETRO_BOMB_AMMO = 0x32,
	WP_G_AMMO = 0x2A,
	STUN_G_AMMO = 0x2B,
	CHAFF_G_AMMO = 0x2C,
	SMOKE_G_AMMO = 0x2D,
	SMOKE_G_Y_AMMO = 0x30,
	SMOKE_G_R_AMMO = 0x2E,
	SMOKE_G_B_AMMO = 0x31,
	SMOKE_G_G_AMMO = 0x2F,
	CLAYMORE_AMMO = 0x35,
	S_G_MINE_AMMO = 0x36,
	C4_AMMO = 0x37,
	S_G_SATCHEL_AMMO = 0x38,
	MAGAZINE_AMMO = 0x33,
	PLAYBOY_AMMO = 0x3A,
	EMOTION_MAG_AMMO = 0x3B,
	//SOP_DESTAB_AMMO = 0x39,
};

enum ItemID : int
{
	// CONSUMABLES & EQUIPMENT
	RATION = 0x01,
	NOODLES = 0x02,
	REGAIN_R = 0x03,
	PENTAZEMIN = 0x04,
	COMPRESS = 0x05,
	SOLID_EYE = 0x06,
	METAL_GEAR_MK_II = 0x07,
	CAMERA = 0x08,
	CARDBOARD_BOX = 0x09,
	DRUM_CAN = 0x0A,
	IPOD = 0x0B,
	SIGNAL_INT = 0x0C,
	CIGS = 0x0D,
	MUNA = 0x0E,
	BANDANA = 0x0F,
	STEALTH = 0x10,
	SYRINGE = 0x11,
	S_PLUG = 0x12,
	BINOCULARS = 0x13,
	SUPER_SCANNING_PLUG = 0x14,
	FACE_CAMO_EQUIPMENT = 0x15,
	ENHANCED_NIGHT_VISION_GOGGLES = 0x16,
	KEROTAN = 0x17,
	GA_KO = 0x18,

	// DISGUISES & FACE CAMOS
	OCTOCAMO = 0x19,
	DISGUISE_M_E = 0x1A,
	DISGUISE_S_A = 0x1B,
	DISGUISE_E_E = 0x1C,
	SUIT = 0x1E,
	ALTAIR = 0x1D,
	
	// FACECAMOS
	FACE_CAMO = 0x1F,
	YOUNG_SNAKE = 0x20,
	YOUNG_W_BANDANA = 0x25,
	MGS1 = 0x2A,
	L_BEAUTY = 0x22,
	R_BEAUTY = 0x23,
	C_BEAUTY = 0x24,
	S_BEAUTY = 0x21,
	OTACON = 0x26,
	CAMPBELL = 0x27,
	BIG_BOSS = 0x28,
	DREBIN = 0x29,
	RAIDEN_A = 0x2B,
	RAIDEN_B = 0x2C,

	// COMMAND VESTS
	KHAKI_VEST = 0x2D,
	OLIVE_DRAB_VEST = 0x2E,
	BLACK_VEST = 0x2F,
	GRAY_VEST = 0x30,
	NAVY_BLUE_VEST = 0x31,
	GREEN_VEST = 0x32,
	BLUE_VEST = 0x33,
	RED_VEST = 0x34,
	ORANGE_VEST = 0x35,
	TAN_VEST = 0x36,

	// DOLLS AND SPECIAL EQUIPMENT
	FROG_SOLDIER_DOLL = 0x37,
	LAUGHING_OCTOPUS_DOLL = 0x38,
	RAGING_RAVEN_DOLL = 0x39,
	CRYING_WOLF_DOLL = 0x3A,
	SCREAMING_MANTIS_DOLL = 0x3B,
	BATTERY = 0x3C,

	// IPOD SONGS (LOCKED/ACQUIRABLE TRACKS)
	WARHEAD_STORAGE = 0x3D,
	YELL_DEAD_CELL = 0x3E,
	MGS_MAIN_THEME_DOCUMENT_REMIX = 0x3F,
	ON_ALERT = 0x40,
	BON_DANCE = 0x41,
	SAILOR = 0x42,
	SHOW_TIME = 0x43,
	OLD_LA_2040 = 0x44,
	POLICENAUTS_END_TITLE = 0x45,
	MGS4_LOVE_THEME_ACTION_VERSION = 0x46,
	LUNAR_KNIGHTS_MAIN_THEME = 0x47,
	FLOWING_DESTINY = 0x48,
	BEYOND_THE_BOUNDS = 0x49,
	INORI_NO_UTA = 0x4A,
	BIO_HAZARD = 0x4B,
	ONE_NIGHT_IN_NEO_KOBE_CITY = 0x4C,
	THEME_OF_SOLID_SNAKE = 0x4D,
	ZANZIBARLAND_BREEZE = 0x4E,
	METAL_GEAR_20_YEARS_HISTORY_PART_2 = 0x4F,
	METAL_GEAR_20_YEARS_HISTORY_PART_3 = 0x50,
	BIG_BOSS_SONG = 0x51,
	THE_ESSENCE_OF_VINCE = 0x52,
	TEST_SUBJECTS_DUALITY = 0x53,
	THEME_OF_TARA = 0x54,
	SUBSISTENCE_ACTION = 0x55,
	SHIN_BOKURA_NO_TAIYOU_THEME = 0x56,
	MPO_PLUS_THEME = 0x57,
	THE_FURY = 0x58,
	LEVEL_3_WARNING = 0x59,
	THE_BEST_IS_YET_TO_COME = 0x5A,
	ROCK_ME_BABY = 0x5B,
	DESTINYS_CALL = 0x5C,
	BOKTAI_2_THEME = 0x5D,
	SNAKE_EATER = 0x5E,
	GEKKO = 0x5F,
	DESPERATE_CHASE = 0x60,
	MIDNIGHT_SHADOW = 0x61,
	MOBS_ALIVE = 0x62,
};

enum AttachmentID : int
{
	MASTERKEY_12GA = 0x4A,
	GP30 = 0x4C,
	XM320 = 0x4B,
	SUP_OP = 0x4D,
	SUP_MK23 = 0x4E,
	SUP_1911 = 0x4F,
	SUP_M10 = 0x50,
	SUP_P90 = 0x51,
	SUP_M4 = 0x52,
	SUP_M14 = 0x53,
	DOT_SIGHT = 0x55,
	D_SIGHT_MP7 = 0x56,
	SCOPE = 0x54,
	LASER_SIGHT = 0x58,
	FLIGHT_HG = 0x59,
	FLIGHT_LG = 0x57,
	FOREGRIP_A = 0x5A,
	FOREGRIP_B = 0x5B
};

// data structures for the UI combo box so it doesn't correspond the weapon ID with the wrong combo item selection
struct InventoryEntry {
	const char* name;
	int id;
	bool isWeapon;
};

struct InventoryCategory {
	const char* categoryName;
	std::vector<InventoryEntry> entries;
};

// WEAPON STATE
enum WeaponState : int
{
	Unacquire_Weapon = 0,
	Acquire_Weapon_Locked = 1,
	Acquire_Weapon_Unlock = 2,
	//Unowned_Weapon = 65535,
};

struct w_StateOption {
	const char* name;
	WeaponState stateValue;
};

static const w_StateOption w_StateOptions[] = {
	{ "Unacquire", WeaponState::Unacquire_Weapon },
	{ "Acquire Locked", WeaponState::Acquire_Weapon_Locked },
	{ "Acquire Unlock", WeaponState::Acquire_Weapon_Unlock },
	//{ "Un-Own", WeaponState::Unowned_Weapon },
};
  
static const std::vector<InventoryCategory> g_AllCategories = {
	// --- WEAPONS ---
	{
		"Handguns",
		{
			{"MK. 2 PISTOL", WeaponID::MK_2_PISTOL, true},
			{"OPERATOR", WeaponID::OPERATOR, true},
			{"GSR", WeaponID::GSR, true},
			{"FIVE SEVEN", WeaponID::FIVE_SEVEN, true},
			{"PMM", WeaponID::PMM, true},
			{"PSS", WeaponID::PSS, true},
			{"G18C", WeaponID::G18C, true},
			{"MK. 23", WeaponID::MK_23, true},
			{"RACE GUN", WeaponID::RACE_GUN, true},
			{"TYPE 17", WeaponID::TYPE_17, true},
			{"D.E.", WeaponID::D_E, true},
			{"D.E. (L.B.)", WeaponID::D_E_L_B, true},
			{"1911 CUSTOM", WeaponID::_1911_CUSTOM, true},
			{"THOR .45-70", WeaponID::THOR_45_70, true},
			{"SOLAR GUN", WeaponID::SOLAR_GUN, true}
		}
	},
	{
		"Submachine Guns",
		{
			{"P90", WeaponID::P90, true},
			{"M10", WeaponID::M10, true},
			{"MP7", WeaponID::MP7, true},
			{"VZ.83", WeaponID::VZ_83, true},
			{"BIZON", WeaponID::BIZON, true},
			{"MP5SD2", WeaponID::MP5SD2, true},
			{"PATRIOT", WeaponID::PATRIOT, true}
		}
	},
	{
		"Rifles",
		{
			{"AK102", WeaponID::AK102, true},
			{"M4 CUSTOM", WeaponID::M4_CUSTOM, true},
			{"MK. 17", WeaponID::MK_17, true},
			{"G3A3", WeaponID::G3A3, true},
			{"FAL CARBINE", WeaponID::FAL_CARBINE, true},
			{"AN94", WeaponID::AN94, true},
			{"XM8", WeaponID::XM8, true},
			{"TANEGASHIMA", WeaponID::TANEGASHIMA, true},
			{"M14EBR", WeaponID::M14EBR, true},
			{"DSR-1", WeaponID::DSR_1, true},
			{"SVD", WeaponID::SVD, true},
			{"VSS", WeaponID::VSS, true},
			{"MOSIN-NAGANT", WeaponID::MOSIN_NAGANT, true},
			{"M82A2", WeaponID::M82A2, true},
			{"RAIL GUN", WeaponID::RAIL_GUN, true}
		}
	},
	{
		"Other Firearms",
		{
			{"HK21E", WeaponID::HK21E, true},
			{"M60E4", WeaponID::M60E4, true},
			{"PKM", WeaponID::PKM, true},
			{"MK. 46 MOD1", WeaponID::MK_46_MOD1, true},
			{"TWIN BARREL", WeaponID::TWIN_BARREL, true},
			{"M870 CUSTOM", WeaponID::M870_CUSTOM, true},
			{"SAIGA12", WeaponID::SAIGA12, true},
			{"XM25", WeaponID::XM25, true},
			{"MGL-140", WeaponID::MGL_140, true},
			{"RPG-7", WeaponID::RPG_7, true},
			{"M72A3", WeaponID::M72A3, true},
			{"JAVELIN", WeaponID::JAVELIN, true},
			{"FIM-92A", WeaponID::FIM_92A, true}
		}
	},
	{
		"Explosives",
		{
			{"GRENADE", WeaponID::GRENADE, true},
			{"PETRO BOMB", WeaponID::PETRO_BOMB, true},
			{"WP G.", WeaponID::WP_G, true},
			{"STUN G.", WeaponID::STUN_G, true},
			{"CHAFF G.", WeaponID::CHAFF_G, true},
			{"SMOKE G.", WeaponID::SMOKE_G, true},
			{"SMOKE G. (Y)", WeaponID::SMOKE_G_Y, true},
			{"SMOKE G. (R)", WeaponID::SMOKE_G_R, true},
			{"SMOKE G. (B)", WeaponID::SMOKE_G_B, true},
			{"SMOKE G. (G)", WeaponID::SMOKE_G_G, true},
			{"CLAYMORE", WeaponID::CLAYMORE, true},
			{"S.G. MINE", WeaponID::S_G_MINE, true},
			{"C4", WeaponID::C4, true},
			{"S.G. SATCHEL", WeaponID::S_G_SATCHEL, true},
		}
	},
	{
		"Etc.",
		{
			{"STUN KNIFE", WeaponID::STUN_KNIFE, true},
			{"MAGAZINE", WeaponID::MAGAZINE, true},
			{"PLAYBOY", WeaponID::PLAYBOY, true},
			{"EMOTION MAG", WeaponID::EMOTION_MAG, true},
			{"MANTIS DOLL", WeaponID::MANTIS_DOLL, true},
			{"SORROW DOLL", WeaponID::SORROW_DOLL, true},
			//{"EMP GRENADE", WeaponID::EMP_GRENADE, true},
			//{"SOP DESTAB", WeaponID::SOP_DESTAB, true }
		}
	},
	
	// --- BULLETS ---
	{
		"Bullets",
		{
			{"ANEST. (.22)", BulletID::ANEST_22, false},
			{"LAUGH (.22)", BulletID::LAUGH_22, false},
			{"RAGE (.22)", BulletID::RAGE_22, false},
			{"CRY (.22)", BulletID::CRY_22, false},
			{"SCREAM (.22)", BulletID::SCREAM_22, false},
			{"ANEST. (7.62mm)", BulletID::ANEST_7_62MM, false},
			{"LAUGH (7.62mm)", BulletID::LAUGH_7_62MM, false},
			{"RAGE (7.62mm)", BulletID::RAGE_7_62MM, false},
			{"CRY (7.62mm)", BulletID::CRY_7_62MM, false},
			{"SCREAM (7.62mm)", BulletID::SCREAM_7_62MM, false},
			{"9 x 23mm", BulletID::_9_X_23MM, false},
			{".45-70", BulletID::_45_70, false},
			{".45ACP", BulletID::_45ACP, false},
			{".50AE", BulletID::_50AE, false},
			{".50BMR", BulletID::_50BMR, false},
			{"4.6 x 30mm", BulletID::_4_6_X_30MM, false},
			{"5.45 x 39mm", BulletID::_5_45_X_39MM, false},
			{"5.56 x 45mm", BulletID::_5_56_X_45MM, false},
			{"5.7 x 28mm", BulletID::_5_7_X_28MM, false},
			{"7.62 x 42mm", BulletID::_7_62_X_42MM, false},
			{"7.62 x 51mm", BulletID::_7_62_X_51MM, false},
			{"7.62 x 54R", BulletID::_7_62_X_54R, false},
			{"7.62 x 67mm", BulletID::_7_62_X_67MM, false},
			{"9 x 18mm", BulletID::_9_X_18MM, false},
			{"9 x 19mm", BulletID::_9_X_19MM, false},
			{"9 x 39mm", BulletID::_9_X_39MM, false},
			{"RAIL GUN AMMO.", BulletID::RAIL_GUN_AMMO, false},
			{"LEAD BALL", BulletID::LEAD_BALL, false},
			{"12GA. (00 BUCK)", BulletID::_12GA_00_BUCK, false},
			{"12GA. (SLUG)", BulletID::_12GA_SLUG, false},
			{"12GA. (V.RING)", BulletID::_12GA_V_RING, false},
			{"40mm G. (GP30)", BulletID::_40MM_GRENADE_GP30, false},
			{"40mm (GRENADE)", BulletID::_40MM_GRENADE, false},
			{"40mm (WP G)", BulletID::_40MM_WP_G, false},
			{"40mm (STUN G)", BulletID::_40MM_STUN_G, false},
			{"40mm (SMOKE G)", BulletID::_40MM_SMOKE_G, false},
			{"25mm A.B.G.", BulletID::_25MM_ABG, false},
			{"RPG-7 AMMO.", BulletID::RPG_7_AMMO, false},
			{"M72A3", BulletID::M72A3_AMMO, false},
			{"JAVELIN", BulletID::JAVELIN_AMMO, false},
			{"FIM-92A", BulletID::FIM_92A_AMMO, false},

			// EXPLOSIVES & MISC (ammo)
			{"GRENADE", BulletID::GRENADE_AMMO, false},
			{"PETRO BOMB", BulletID::PETRO_BOMB_AMMO, false},
			{"WP G.", BulletID::WP_G_AMMO, false},
			{"STUN G.", BulletID::STUN_G_AMMO, false},
			{"CHAFF G.", BulletID::CHAFF_G_AMMO, false},
			{"SMOKE G.", BulletID::SMOKE_G_AMMO, false},
			{"SMOKE G. (Y)", BulletID::SMOKE_G_Y_AMMO, false},
			{"SMOKE G. (R)", BulletID::SMOKE_G_R_AMMO, false},
			{"SMOKE G. (B)", BulletID::SMOKE_G_B_AMMO, false},
			{"SMOKE G. (G)", BulletID::SMOKE_G_G_AMMO, false},
			{"CLAYMORE", BulletID::CLAYMORE_AMMO, false},
			{"S.G. MINE", BulletID::S_G_MINE_AMMO, false},
			{"C4", BulletID::C4_AMMO, false},
			{"S.G. SATCHEL", BulletID::S_G_SATCHEL_AMMO, false},
			{"MAGAZINE", BulletID::MAGAZINE_AMMO, false},
			{"PLAYBOY", BulletID::PLAYBOY_AMMO, false},
			{"EMOTION MAG", BulletID::EMOTION_MAG_AMMO, false},
			//{"SOP DESTAB", BulletID::SOP_DESTAB_AMMO, false},
			// don't know emp grenade ID yet
		}
	},

	// --- ATTACHMENTS ---
	{
		"Attachments",
		{
			{"MASTERKEY 12GA. (00 BUCK)", AttachmentID::MASTERKEY_12GA, true},
			{"GP30 (40mm G. GP30)", AttachmentID::GP30, true},
			{"XM320 (40mm GRENADE)", AttachmentID::XM320, true},
			{"SUP. (Op)", AttachmentID::SUP_OP, false},
			{"SUP. (Mk. 23)", AttachmentID::SUP_MK23, false},
			{"SUP. (1911)", AttachmentID::SUP_1911, false},
			{"SUP. (M10)", AttachmentID::SUP_M10, false},
			{"SUP. (P90)", AttachmentID::SUP_P90, false},
			{"SUP. (M4)", AttachmentID::SUP_M4, false},
			{"SUP. (M14)", AttachmentID::SUP_M14, false},
			{"DOT SIGHT", AttachmentID::DOT_SIGHT, true},
			{"D.SIGHT (MP7)", AttachmentID::D_SIGHT_MP7, true},
			{"SCOPE", AttachmentID::SCOPE, true},
			{"LASER SIGHT", AttachmentID::LASER_SIGHT, true},
			{"F.LIGHT (H.G.)", AttachmentID::FLIGHT_HG, true},
			{"F.LIGHT (L.G.)", AttachmentID::FLIGHT_LG, true},
			{"FOREGRIP A", AttachmentID::FOREGRIP_A, true},
			{"FOREGRIP B", AttachmentID::FOREGRIP_B, true}
		}
	},
	
	// --- ITEMS ---
	{
		"Items",
		{
			{"RATION", ItemID::RATION, false},
			{"NOODLES", ItemID::NOODLES, false},
			{"REGAIN (R)", ItemID::REGAIN_R, false},
			{"PENTAZEMIN", ItemID::PENTAZEMIN, false},
			{"COMPRESS", ItemID::COMPRESS, false},
			{"SOLID EYE", ItemID::SOLID_EYE, false},
			{"METAL GEAR MK II", ItemID::METAL_GEAR_MK_II, false},
			{"CAMERA", ItemID::CAMERA, false},
			{"CARDBOARD BOX", ItemID::CARDBOARD_BOX, false},
			{"DRUM CAN", ItemID::DRUM_CAN, false},
			{"IPOD", ItemID::IPOD, false},
			{"SIGNAL INT.", ItemID::SIGNAL_INT, false},
			{"CIGS", ItemID::CIGS, false},
			{"MUNA", ItemID::MUNA, false},
			{"BANDANA", ItemID::BANDANA, false},
			{"STEALTH", ItemID::STEALTH, false},
			{"SYRINGE", ItemID::SYRINGE, false},
			{"S. PLUG", ItemID::S_PLUG, false}
		}
	},

	// --- SPECIAL EQUIPMENT ---
	{
		"Special Equipment",
		{
			{"BINOCULARS", ItemID::BINOCULARS, false},
			{"SUPER SCANNING PLUG", ItemID::SUPER_SCANNING_PLUG, false},
			{"FACE CAMO EQUIPMENT", ItemID::FACE_CAMO_EQUIPMENT, false},
			{"ENHANCED NIGHT VISION GOGGLES", ItemID::ENHANCED_NIGHT_VISION_GOGGLES, false},
			{"KEROTAN", ItemID::KEROTAN, false},
			{"GA-KO", ItemID::GA_KO, false},
			{"OCTOCAMO", ItemID::OCTOCAMO, false},
			{"BATTERY", ItemID::BATTERY, false}
		}
	},
	
	// --- DISGUISES ---
	{
		"Disguises",
		{
			{"Middle East Disguise", ItemID::DISGUISE_M_E, false},
			{"South America Disguise", ItemID::DISGUISE_S_A, false},
			{"Eastern Europe Disguise", ItemID::DISGUISE_E_E, false},
			{"Altair", ItemID::ALTAIR, false},
			{"Suit", ItemID::SUIT, false}
		}
	},

	// --- FACE CAMOS ---
	{
		"FaceCamos",
		{
			{"FaceCamo", ItemID::FACE_CAMO, false},
			{"Young Snake", ItemID::YOUNG_SNAKE, false},
			{"Young Snake w/ Bandana", ItemID::YOUNG_W_BANDANA, false},
			{"MGS1 Snake", ItemID::MGS1, false},
			{"Laughing Beauty Mask", ItemID::L_BEAUTY, false},
			{"Raging Beauty Mask", ItemID::R_BEAUTY, false},
			{"Crying Beauty Mask", ItemID::C_BEAUTY, false},
			{"Screaming Beauty Mask", ItemID::S_BEAUTY, false},
			{"Otacon", ItemID::OTACON, false},
			{"Campbell", ItemID::CAMPBELL, false},
			{"Big Boss", ItemID::BIG_BOSS, false},
			{"Drebin", ItemID::DREBIN, false},
			{"Raiden A", ItemID::RAIDEN_A, false},
			{"Raiden B", ItemID::RAIDEN_B, false}
		}
	},

	// --- COMMAND VESTS ---
	{
		"Command Vests",
		{
			{"Khaki Vest", ItemID::KHAKI_VEST, false},
			{"Olive Drab Vest", ItemID::OLIVE_DRAB_VEST, false},
			{"Black Vest", ItemID::BLACK_VEST, false},
			{"Gray Vest", ItemID::GRAY_VEST, false},
			{"Navy Blue Vest", ItemID::NAVY_BLUE_VEST, false},
			{"Green Vest", ItemID::GREEN_VEST, false},
			{"Blue Vest", ItemID::BLUE_VEST, false},
			{"Red Vest", ItemID::RED_VEST, false},
			{"Orange Vest", ItemID::ORANGE_VEST, false},
			{"Tan Vest", ItemID::TAN_VEST, false}
		}
	},

	// --- DOLLS ---
	{
		"Dolls",
		{
			{"Frog Soldier Doll", ItemID::FROG_SOLDIER_DOLL, false},
			{"Laughing Octopus Doll", ItemID::LAUGHING_OCTOPUS_DOLL, false},
			{"Raging Raven Doll", ItemID::RAGING_RAVEN_DOLL, false},
			{"Crying Wolf Doll", ItemID::CRYING_WOLF_DOLL, false},
			{"Screaming Mantis Doll", ItemID::SCREAMING_MANTIS_DOLL, false}
		}
	},

	// --- IPOD SONGS ---
	{
		"iPod Songs",
		{
			{"Warhead Storage", ItemID::WARHEAD_STORAGE, false},
			{"Yell \"Dead Cell\"", ItemID::YELL_DEAD_CELL, false},
			{"Metal Gear Solid Main Theme (The Document Remix)", ItemID::MGS_MAIN_THEME_DOCUMENT_REMIX, false},
			{"On Alert", ItemID::ON_ALERT, false},
			{"Bon Dance", ItemID::BON_DANCE, false},
			{"Sailor", ItemID::SAILOR, false},
			{"Show Time", ItemID::SHOW_TIME, false},
			{"Old L.A. 2040", ItemID::OLD_LA_2040, false},
			{"POLICENAUTS End Title", ItemID::POLICENAUTS_END_TITLE, false},
			{"MGS4 Love Theme (Action Version)", ItemID::MGS4_LOVE_THEME_ACTION_VERSION, false},
			{"Lunar Knights Main Theme", ItemID::LUNAR_KNIGHTS_MAIN_THEME, false},
			{"flowing destiny", ItemID::FLOWING_DESTINY, false},
			{"Beyond the Bounds", ItemID::BEYOND_THE_BOUNDS, false},
			{"Inori no Uta", ItemID::INORI_NO_UTA, false},
			{"Bio Hazard", ItemID::BIO_HAZARD, false},
			{"One Night in Neo Kobe City", ItemID::ONE_NIGHT_IN_NEO_KOBE_CITY, false},
			{"Theme of Solid Snake", ItemID::THEME_OF_SOLID_SNAKE, false},
			{"Zanzibarland Breeze", ItemID::ZANZIBARLAND_BREEZE, false},
			{"Metal Gear 20 Years History (Part 2)", ItemID::METAL_GEAR_20_YEARS_HISTORY_PART_2, false},
			{"Metal Gear 20 Years History (Part 3)", ItemID::METAL_GEAR_20_YEARS_HISTORY_PART_3, false},
			{"Big Boss", ItemID::BIG_BOSS_SONG, false},
			{"The Essence of Vince", ItemID::THE_ESSENCE_OF_VINCE, false},
			{"Test Subjects Duality", ItemID::TEST_SUBJECTS_DUALITY, false},
			{"Theme of Tara", ItemID::THEME_OF_TARA, false},
			{"Subsistence Action", ItemID::SUBSISTENCE_ACTION, false},
			{"Shin Bokura no Taiyou Theme", ItemID::SHIN_BOKURA_NO_TAIYOU_THEME, false},
			{"MPO+ Theme", ItemID::MPO_PLUS_THEME, false},
			{"The Fury", ItemID::THE_FURY, false},
			{"Level 3 Warning", ItemID::LEVEL_3_WARNING, false},
			{"The Best Is Yet To Come", ItemID::THE_BEST_IS_YET_TO_COME, false},
			{"Rock Me Baby", ItemID::ROCK_ME_BABY, false},
			{"Destiny's Call ~ Break for the Fortress", ItemID::DESTINYS_CALL, false},
			{"Boktai 2 Theme", ItemID::BOKTAI_2_THEME, false},
			{"Snake Eater", ItemID::SNAKE_EATER, false},
			{"Gekko", ItemID::GEKKO, false},
			{"Desperate Chase", ItemID::DESPERATE_CHASE, false},
			{"Midnight Shadow", ItemID::MIDNIGHT_SHADOW, false},
			{"Mobs Alive", ItemID::MOBS_ALIVE, false}
		}
	}
};

// Acquire weapon and change state function
typedef int(__fastcall* _Acquire_Weapon)(int weapon_ID, int weapon_state, float pickup_state_scalar);
_Acquire_Weapon Acquire_Weapon;

// First-acquisition bookkeeping and HUD notification functions.
typedef void(__fastcall* _Mark_Weapon_Discovered)(int weapon_ID);
typedef int(__fastcall* _Queue_Acquisition_Notification)(int acquisition_type, int entry_ID);
_Mark_Weapon_Discovered Mark_Weapon_Discovered;
_Queue_Acquisition_Notification Queue_Acquisition_Notification;

constexpr uintptr_t InventoryStatePointerOffset = 0x1C28B28;
constexpr uintptr_t ItemDiscoveredBitsOffset = 0xB00;

bool Is_Weapon_In_Inventory(int weaponID)
{
	if (weaponID < 0 || weaponID > 0x5E)
		return false;

	uintptr_t baseArray = moduleBase + 0x1D82560;
	uintptr_t weaponStruct = baseArray + (static_cast<uintptr_t>(weaponID) * 0x50);
	const uint16_t state = *reinterpret_cast<uint16_t*>(weaponStruct + 0x2A);
	return state != WeaponState::Unacquire_Weapon && state != 0xFFFF;
}

void Mark_Item_Discovered(int itemID)
{
	if (itemID < 0 || itemID > 0x60)
		return;

	uintptr_t inventoryState = *reinterpret_cast<uintptr_t*>(moduleBase + InventoryStatePointerOffset);
	if (inventoryState == 0)
		return;

	auto bitset = reinterpret_cast<uint32_t*>(inventoryState + ItemDiscoveredBitsOffset);
	bitset[itemID >> 5] |= 1u << (itemID & 31);
}

void Force_Weapon_State(int weaponID, uint16_t newState)
{
	if (weaponID < 0 || weaponID > 0x5E) return;

	uintptr_t baseArray = moduleBase + 0x1D82560;
	uintptr_t weaponStruct = baseArray + (static_cast<uintptr_t>(weaponID) * 0x50);

	*reinterpret_cast<uint16_t*>(weaponStruct + 0x2A) = newState;
}

void Give_Weapon(int weaponID, WORD weapon_state, bool showFirstAcquisitionNotification = false)
{
	if (weaponID < 0 || weaponID > 0x5E)
		return;

	const bool isAcquiring = weapon_state != WeaponState::Unacquire_Weapon && weapon_state != 0xFFFF;
	const bool shouldNotify = showFirstAcquisitionNotification &&
		isAcquiring &&
		!Is_Weapon_In_Inventory(weaponID);

	Acquire_Weapon(weaponID, weapon_state, 1.0f);
	Force_Weapon_State(weaponID, weapon_state);

	// Silent bulk grants still need the game's discovered flag set so a later
	// normal pickup does not present this as a new weapon.
	if (isAcquiring)
	{
		Mark_Weapon_Discovered(weaponID);
	}

	if (shouldNotify)
	{
		Queue_Acquisition_Notification(2, weaponID); // 2 = weapon
	}
}

void Give_All_Weapons()
{
	uint16_t targetState = static_cast<uint16_t>(w_StateOptions[masterWeaponStateIdx].stateValue);

	for (const auto& category : g_AllCategories)
	{
		if (category.categoryName == std::string("Attachments"))
		{
			continue;
		}

		for (const auto& entry : category.entries)
		{
			if (entry.isWeapon)
			{
				Give_Weapon(entry.id, targetState);
			}
		}
	}
}

// Give Bullet (ammo) function
typedef void(__fastcall* _Acquire_Bullet)(int ammo_ID, int ammo, float ammo_grade_modifier);
_Acquire_Bullet Acquire_Bullet;

bool Is_Bullet_Category(size_t categoryIdx)
{
	return (categoryIdx < g_AllCategories.size()) && (g_AllCategories[categoryIdx].categoryName == std::string("Bullets"));
}

void Set_Bullet_Quantity(int ammoID, uint16_t newQuantity)
{
	if (ammoID < 0 || ammoID > 0x43) return;

	uintptr_t baseArray = moduleBase + 0x1D81F00;
	uintptr_t ammoAddress = baseArray + (static_cast<uintptr_t>(ammoID) * 0x18);

	*reinterpret_cast<uint16_t*>(ammoAddress + 0x10) = newQuantity;
}

void Give_Bullet(int ammoID, int ammo_amount, float ammo_grade_modifier = 1.0f)
{
	Acquire_Bullet(ammoID, ammo_amount, ammo_grade_modifier);
	Set_Bullet_Quantity(ammoID, static_cast<uint16_t>(ammo_amount));
}

void Give_All_Bullets()
{
	for (const auto& category : g_AllCategories)
	{
		if (category.categoryName == std::string("Bullets"))
		{
			for (const auto& entry : category.entries)
			{
				Give_Bullet(entry.id, bulletQuantity);
			}
		}
	}
}

// Give Item function
typedef int(__fastcall* _Acquire_Item)(int item_ID, uint16_t item_amount);
_Acquire_Item Acquire_Item;

bool Is_Consumable_Item(int itemID)
{
	return itemID == ItemID::RATION ||
		itemID == ItemID::NOODLES ||
		itemID == ItemID::REGAIN_R ||
		itemID == ItemID::PENTAZEMIN ||
		itemID == ItemID::COMPRESS;
}

uint16_t Get_Item_Quantity(int itemID)
{
	if (itemID < 0 || itemID > 0x62)
		return 0;

	uintptr_t baseArray = moduleBase + 0x1D84310;
	uintptr_t itemAddress = baseArray + (static_cast<uintptr_t>(itemID) * 0x48);
	return *reinterpret_cast<uint16_t*>(itemAddress + 0x14);
}

bool Is_Item_In_Inventory(int itemID)
{
	const uint16_t quantity = Get_Item_Quantity(itemID);
	return quantity != 0 && quantity != 0xFFFF;
}

void Set_Item_Quantity(int itemID, uint16_t newQuantity)
{
	if (itemID < 0 || itemID > 0x62) return;

	uintptr_t baseArray = moduleBase + 0x1D84310;
	uintptr_t itemAddress = baseArray + (static_cast<uintptr_t>(itemID) * 0x48);

	uint16_t maxQty = *reinterpret_cast<uint16_t*>(itemAddress + 0x16);

	if (!Is_Consumable_Item(itemID) && maxQty > 0)
	{
		if (newQuantity > maxQty)
		{
			newQuantity = maxQty;
		}
	}

	*reinterpret_cast<uint16_t*>(itemAddress + 0x14) = newQuantity;
}

void Give_Item(int itemID, uint16_t item_amount, bool showFirstAcquisitionNotification = false)
{
	if (itemID < 0 || itemID > 0x62)
		return;

	const bool isAcquiring = item_amount != 0;
	const bool shouldNotify = showFirstAcquisitionNotification &&
		isAcquiring &&
		!Is_Item_In_Inventory(itemID);

	uint16_t acquireAmount = Is_Consumable_Item(itemID) ? item_amount : 1;

	Acquire_Item(itemID, acquireAmount);
	Set_Item_Quantity(itemID, item_amount);

	// Keep the persistent discovery state consistent even when Give All is
	// intentionally silent. This prevents future world pickups from appearing new.
	if (isAcquiring)
	{
		Mark_Item_Discovered(itemID);
	}

	if (shouldNotify)
	{
		Queue_Acquisition_Notification(0, itemID); // 0 = item
	}
}

void Give_All_Items()
{
	for (const auto& category : g_AllCategories)
	{
		if (category.categoryName == "Items")
		{
			for (const auto& entry : category.entries)
			{
				if (entry.isWeapon) continue;

				uint16_t amountToGive = Is_Consumable_Item(entry.id) ? static_cast<uint16_t>(itemQuantity) : 1;

				Give_Item(entry.id, amountToGive);
			}
		}
	}
}

void Give_All_Consumables()
{
	for (const auto& category : g_AllCategories)
	{
		if (category.categoryName == "Items")
		{
			for (const auto& entry : category.entries)
			{
				if (Is_Consumable_Item(entry.id))
				{
					Give_Item(entry.id, static_cast<uint16_t>(itemQuantity));
				}
			}
		}
	}
}

void Give_All_Items_In_Category(const char* categoryName)
{
	for (const auto& category : g_AllCategories)
	{
		if (category.categoryName == std::string(categoryName))
		{
			for (const auto& entry : category.entries)
			{
				if (entry.isWeapon) continue;

				Give_Item(entry.id, 1);
			}
			return;
		}
	}
}

bool Is_Attachment_Category(size_t categoryIdx)
{
	return (categoryIdx < g_AllCategories.size()) && (g_AllCategories[categoryIdx].categoryName == std::string("Attachments"));
}

bool Is_Weapon_Subcategory(size_t categoryIdx)
{
	if (categoryIdx >= g_AllCategories.size())
		return false;

	const std::string categoryName = g_AllCategories[categoryIdx].categoryName;
	return categoryName == "Handguns" ||
		categoryName == "Submachine Guns" ||
		categoryName == "Rifles" ||
		categoryName == "Other Firearms" ||
		categoryName == "Explosives" ||
		categoryName == "Etc.";
}

int Get_Suppressor_Bullet_ID(int weaponAttachmentID)
{
	switch (weaponAttachmentID)
	{
	case 0x4D: return 0x3D; // SUP. (Op)
	case 0x4E: return 0x3E; // SUP. (Mk. 23)
	case 0x4F: return 0x3F; // SUP. (1911)
	case 0x50: return 0x40; // SUP. (M10)
	case 0x51: return 0x41; // SUP. (P90)
	case 0x52: return 0x42; // SUP. (M4)
	case 0x53: return 0x43; // SUP. (M14)
	default:   return weaponAttachmentID;
	}
}

void Give_All_Attachments()
{
	uint16_t targetState = static_cast<uint16_t>(w_StateOptions[masterWeaponStateIdx].stateValue);

	for (const auto& category : g_AllCategories)
	{
		if (category.categoryName == std::string("Attachments"))
		{
			for (const auto& entry : category.entries)
			{
				if (entry.isWeapon)
				{
					Give_Weapon(entry.id, targetState);
				}
				else
				{
					Give_Weapon(entry.id, 2);
					Give_Bullet(Get_Suppressor_Bullet_ID(entry.id), bulletQuantity);
				}
			}
		}
	}
}

// Hook into rendering process of DirectX | Retrieve function pointer to 'present' function which is used for DirectX apps
typedef long(__stdcall* present)(IDXGISwapChain*, UINT, UINT);
present p_present;
present p_present_target;
bool get_present_pointer()
{
	       // ============= Setup (cheat hooks/injection) ============= //

	// Invulnerable hook
	uintptr_t module_address0 = moduleBase + 0x96BCE0;
	JumpBack0 = module_address0 + 18; // Address + length
	Far_Hook((void*)module_address0, (void*)Invulnerable, 18);

	// Infinite Health hook
	uintptr_t module_address1 = moduleBase + 0x96C563;
	JumpBack1 = module_address1 + 15;
	Far_Hook((void*)module_address1, (void*)InfiniteHealth, 15);
	
	// Enemy State hook
	uintptr_t module_address14 = moduleBase + 0xB8824E;
	JumpBack14 = module_address14 + 15;
	Far_Hook((void*)module_address14, (void*)EnemyState, 15);

	// No Reload hook
	uintptr_t module_address3 = moduleBase + 0x6E25D;
	JumpBack3 = module_address3 + 20;
	Far_Hook((void*)module_address3, (void*)NoReload, 20);
	
	// Infinite Ammo (Firearms) hook
	uintptr_t module_address4 = moduleBase + 0x6E2C7;
	JumpBack4 = module_address4 + 18;
	Far_Hook((void*)module_address4, (void*)InfiniteAmmoF, 18);
	// Infinite Ammo (Throwables) hook
	uintptr_t module_address16 = moduleBase + 0x6E3B6;
	JumpBack16 = module_address16 + 17;
	Far_Hook((void*)module_address16, (void*)InfiniteAmmoT, 17);

	// Infinite Suppressors hook
	uintptr_t module_address8 = moduleBase + 0x6E2EA;
	JumpBack8 = module_address8 + 16;
	Far_Hook((void*)module_address8, (void*)InfiniteSuppressors, 16);

	// Stealth Camo hook
	uintptr_t module_address5 = moduleBase + 0x8DAB0D;
	JumpBack5 = module_address5 + 14;
	Far_Hook((void*)module_address5, (void*)StealthCamo, 14);
	// Stealth (Overdrive) hook
	uintptr_t module_address17 = moduleBase + 0xB3D360;
	JumpBack17 = module_address17 + 14;
	Far_Hook((void*)module_address17, (void*)StealthOverdrive, 14);
	// Stealth (Ghost) hook
	uintptr_t module_address18 = moduleBase + 0xB46440;
	JumpBack18 = module_address18 + 16;
	Far_Hook((void*)module_address18, (void*)StealthGhost, 16);
	// No Alerts hook
	uintptr_t module_address2 = moduleBase + 0xB5F120;
	JumpBack2 = module_address2 + 16;
	Far_Hook((void*)module_address2, (void*)NoAlerts, 16);

	// Get View Angles hook
	uintptr_t module_address6 = moduleBase + 0xBABCA;
	JumpBack6 = module_address6 + 18;
	Far_Hook((void*)module_address6, (void*)ViewAngles, 18);

	// Get Player Coordinates hook
	uintptr_t module_address7 = moduleBase + 0xD33C02;
	JumpBack7 = module_address7 + 15;
	Far_Hook((void*)module_address7, (void*)PlayerCoords, 15);
	
	// Psyche LOctopus / RRaven hook
	uintptr_t module_address9 = moduleBase + 0xB7F83B;
	JumpBack9 = module_address9 + 15;
	Far_Hook((void*)module_address9, (void*)oht_OctRav, 15);
	// Psyche CWolf hook
	uintptr_t module_address10 = moduleBase + 0xFE7BCC;
	JumpBack10 = module_address10 + 14;
	Far_Hook((void*)module_address10, (void*)oht_CWolf, 14);
	// Psyche Vamp hook
	uintptr_t module_address11 = moduleBase + 0x1122ACB;
	JumpBack11 = module_address11 + 14;
	Far_Hook((void*)module_address11, (void*)oht_Vamp, 14);
	// Psyche Gekkos hook
	uintptr_t module_address12 = moduleBase + 0xB88382;
	JumpBack12 = module_address12 + 14;
	Far_Hook((void*)module_address12, (void*)oht_Gekkos, 14);
	// Psyche Beautys hook
	uintptr_t module_address13 = moduleBase + 0x11733E7;
	JumpBack13 = module_address13 + 18;
	Far_Hook((void*)module_address13, (void*)oht_Beautys, 18);
	// Psyche regular enemy NPCs hook
	uintptr_t module_address15 = moduleBase + 0xC5C288;
	JumpBack15 = module_address15 + 15;
	Far_Hook((void*)module_address15, (void*)oht_Enemy, 15);

	// acquire weapon & change state call
	Acquire_Weapon = (_Acquire_Weapon)(moduleBase + 0x6DC30);
	// first-acquisition bookkeeping and HUD notification calls
	Mark_Weapon_Discovered = (_Mark_Weapon_Discovered)(moduleBase + 0x8BEFE0);
	Queue_Acquisition_Notification = (_Queue_Acquisition_Notification)(moduleBase + 0x4B7120);
	// acquire bullet (ammo) and set amount call
	Acquire_Bullet = (_Acquire_Bullet)(moduleBase + 0x6A700);
	// acquire item and set amount call
	Acquire_Item = (_Acquire_Item)(moduleBase + 0x6BEB0);

	DXGI_SWAP_CHAIN_DESC sd;
	ZeroMemory(&sd, sizeof(sd));
	sd.BufferCount = 2;
	sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	sd.OutputWindow = GetForegroundWindow();
	sd.SampleDesc.Count = 1;
	sd.Windowed = TRUE;
	sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

	IDXGISwapChain* swap_chain;
	ID3D11Device* device;

	const D3D_FEATURE_LEVEL feature_levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0, };
	if (D3D11CreateDeviceAndSwapChain(
		NULL,
		D3D_DRIVER_TYPE_HARDWARE,
		NULL,
		0,
		feature_levels,
		2,
		D3D11_SDK_VERSION,
		&sd,
		&swap_chain,
		&device,
		nullptr,
		nullptr) == S_OK)
	{
		void** p_vtable = *reinterpret_cast<void***>(swap_chain);
		swap_chain->Release();
		device->Release();
		//context->Release();
		p_present_target = (present)p_vtable[8];
		return true;
	}
	return false;
}

// ImGui event handling | message handling | allows interaction with the window's message loop
WNDPROC oWndProc;
extern LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
LRESULT __stdcall WndProc(const HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) 
{
	
	/*if (uMsg == WM_KEYDOWN)
	{
		if (wParam == VK_INSERT) 
		{
			show = !show;
		}
	}*/
	
	ImGui_ImplWin32_WndProcHandler(hWnd, uMsg, wParam, lParam);
	
	if (show)
	{
		switch (uMsg)
		{
			case WM_KEYDOWN:
			{
				return 0;
			}

			case WM_LBUTTONDOWN:
			{
				return 0;
			}

			case WM_RBUTTONDOWN:
			{
				return 0;
			}

			case WM_MOUSEWHEEL:
			{
				return 0;
			}

			case WM_MOUSEMOVE:
			{
				return 0;
			}

			case WM_INPUT:
			{
				return 0;
			}
		}
	}
	const auto result = CallWindowProc(oWndProc, hWnd, uMsg, wParam, lParam);
	return result;
}


// to align ImGui text
void align_text(const char* text, float width_avail, float padding = 0)
{
	ImVec2 size = ImGui::CalcTextSize(text);
	ImGui::SameLine(((width_avail / 1.1f) - (size.x / 1.1f)) + padding);
	ImGui::Text(text);
}

static void HelpMarker(const char* desc)
{
	ImGui::TextDisabled("(?)");
	if (ImGui::BeginItemTooltip())
	{
		ImGui::PushTextWrapPos(ImGui::GetFontSize() * 35.0f);
		ImGui::TextUnformatted(desc);
		ImGui::PopTextWrapPos();
		ImGui::EndTooltip();
	}
}

void PlayToggleSound(bool toggle)
{
	if (toggle)
		PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
	else
		PlaySoundA(MAKEINTRESOURCEA(101), dll_handle, SND_RESOURCE | SND_ASYNC);
}

class FontManager {
public:
	FontManager() noexcept;
	void LoadFont(ImGuiIO& io) noexcept;
	void UpdateFont(ImGuiIO& io) noexcept;
	void FontCombo() noexcept;
	float GetCurrentFontSize() const noexcept;

private:
	int selected_index{};
	bool font_needs_update{ false };

	float GetFontSizeFromIndex(int index) const noexcept;
	void SaveFontSetting(int index) const;  // save font index to .txt file
	int LoadFontSetting() const;  // load from .txt file containing font index
};

static FontManager fontManager;

FontManager::FontManager() noexcept {
	selected_index = LoadFontSetting();
}

float FontManager::GetFontSizeFromIndex(int index) const noexcept {
	switch (index)
	{
	case 0: return 15.0f;
	case 1: return 25.0f;
	case 2: return 35.0f;
	case 3: return 45.0f;
	case 4: return 55.0f;
	default: return 35.0f;
	}
}

float FontManager::GetCurrentFontSize() const noexcept {
	return GetFontSizeFromIndex(selected_index);
}

void FontManager::SaveFontSetting(int index) const {
	std::ofstream file("imgui_config.txt");
	file << "FontIndex=" << index << "\n";
}

int FontManager::LoadFontSetting() const {
	std::ifstream file("imgui_config.txt");
	std::string line;
	int index = 2;

	while (std::getline(file, line)) {
		if (line.find("FontIndex=") != std::string::npos) {
			index = std::stoi(line.substr(line.find('=') + 1));
			return std::clamp(index, 0, 4);
		}
	}
	return 2;
}

void FontManager::LoadFont(ImGuiIO& io) noexcept {
	float initial_font_size = GetFontSizeFromIndex(selected_index);

	ImFontConfig font_cfg;
	font_cfg.FontDataOwnedByAtlas = false;

	if (!io.Fonts->AddFontFromMemoryTTF(
		nameFont,
		nameFontSize,
		initial_font_size,
		&font_cfg)) {
		io.Fonts->AddFontDefault();  // fallback to default font if chosen memory font fails
	}
}

void FontManager::UpdateFont(ImGuiIO& io) noexcept {
	if (!font_needs_update) return;

	ImGui_ImplDX11_InvalidateDeviceObjects();
	io.Fonts->Clear();

	float size = GetFontSizeFromIndex(selected_index);

	ImFontConfig font_cfg;
	font_cfg.FontDataOwnedByAtlas = false;

	if (!io.Fonts->AddFontFromMemoryTTF(
		nameFont,
		nameFontSize,
		size,
		&font_cfg)) {
		io.Fonts->AddFontDefault();  // fallback
	}
	
	io.Fonts->Build();
	ImGui_ImplDX11_CreateDeviceObjects();
	font_needs_update = false;
}

void FontManager::FontCombo() noexcept {
	static const char* items[] = { "x1", "x2", "x3", "x4", "x5" };

	float current_font_size = GetFontSizeFromIndex(selected_index);
	float scale = current_font_size / 35.0f;

	ImGui::SetNextItemWidth(200.0f * scale);

	if (ImGui::Combo("Select a font size", &selected_index, items, IM_ARRAYSIZE(items))) {
		SaveFontSetting(selected_index);
		font_needs_update = true;

		PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
	}
}

// Prepares for rendering | initializes ImGui | intercept rendering calls, handle ImGui rendering
bool init = false;
HWND window = NULL;
ID3D11Device* p_device = NULL;
ID3D11DeviceContext* p_context = NULL;
ID3D11RenderTargetView* mainRenderTargetView = NULL;
static long __stdcall detour_present(IDXGISwapChain* p_swap_chain, UINT sync_interval, UINT flags) 
{
	if (!init) 
	{
		if (SUCCEEDED(p_swap_chain->GetDevice(__uuidof(ID3D11Device), (void**)&p_device)))
		{
			p_device->GetImmediateContext(&p_context);
			DXGI_SWAP_CHAIN_DESC sd;
			p_swap_chain->GetDesc(&sd);
			window = sd.OutputWindow;
			ID3D11Texture2D* pBackBuffer;
			p_swap_chain->GetBuffer(0, __uuidof(ID3D11Texture2D), (LPVOID*)&pBackBuffer);
			p_device->CreateRenderTargetView(pBackBuffer, NULL, &mainRenderTargetView);
			pBackBuffer->Release();
			oWndProc = (WNDPROC)SetWindowLongPtr(window, GWLP_WNDPROC, (LONG_PTR)WndProc);
			ImGui::CreateContext();
			ImGuiIO& io = ImGui::GetIO();
			fontManager.LoadFont(io);
			//io.ConfigFlags = ImGuiConfigFlags_NoMouseCursorChange;
			io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
			io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
			ImGui_ImplWin32_Init(window);
			ImGui_ImplDX11_Init(p_device, p_context);
			init = true;
		}
		else
			return p_present(p_swap_chain, sync_interval, flags);
	}

	// Hotkeys //
	if (GetAsyncKeyState(VK_INSERT) & 0x8000) {
		if (!insertLast) {
			show = !show;
			insertLast = true;
		}
	}
	else {
		insertLast = false;
	}
			
	if (!(GetAsyncKeyState(VK_MENU) & 0x8000))
	{
		// Hotkey: Invulnerable
		if (GetAsyncKeyState(VK_NUMPAD0) & 0x8000) {
			if (!num0Last) {
				invulnerable_Flag = !invulnerable_Flag;
				PlayToggleSound(invulnerable_Flag);
				num0Last = true;
			}
		}
		else {
			num0Last = false;
		}

		// Hotkey: Infinite Health
		if (GetAsyncKeyState(VK_NUMPAD1) & 0x8000) {
			if (!num1Last) {
				infiniteHP_Flag = !infiniteHP_Flag;
				PlayToggleSound(infiniteHP_Flag);
				num1Last = true;
			}
		}
		else {
			num1Last = false;
		}

		// Hotkey: One-Hit Kill
		/*if (GetAsyncKeyState(VK_NUMPAD2) & 0x8000) {
			if (!num2Last) {
				oht_Flag = !oht_Flag;
				PlayToggleSound(oht_Flag);
				num2Last = true;
			}
		}
		else {
			num2Last = false;
		}*/

		// Hotkey: One-Hit Tranq
		if (GetAsyncKeyState(VK_NUMPAD3) & 0x8000) {
			if (!num3Last) {
				oht_Flag = !oht_Flag;
				PlayToggleSound(oht_Flag);
				num3Last = true;
			}
		}
		else {
			num3Last = false;
		}

		// Hotkey: Stealth Camo
		if (GetAsyncKeyState(VK_NUMPAD4) & 0x8000) {
			if (!num4Last) {
				stealthCamo_Flag = !stealthCamo_Flag;
				
				if (stealthCamo_Flag) {
					mem::Patch(
						reinterpret_cast<BYTE*>(moduleBase + 0xB2A240),  // Destination Address
						reinterpret_cast<const BYTE*>("\x31\xC0\x90\x90\x90"),  // Original Bytes to patch
						5);
				}
				else {
					mem::Patch(
						reinterpret_cast<BYTE*>(moduleBase + 0xB2A240),
						reinterpret_cast<const BYTE*>("\xE8\x1B\x31\x01\x00"),
						5);
				}

				PlayToggleSound(stealthCamo_Flag);
				num4Last = true;
			}
		}
		else {
			num4Last = false;
		}

		// Hotkey: No Reload
		if (GetAsyncKeyState(VK_NUMPAD5) & 0x8000) {
			if (!num5Last) {
				NoReload_Flag = !NoReload_Flag;
				PlayToggleSound(NoReload_Flag);
				num5Last = true;
			}
		}
		else {
			num5Last = false;
		}

		// Hotkey: Infinite Ammo (Firearms)
		if (GetAsyncKeyState(VK_NUMPAD6) & 0x8000) {
			if (!num6Last) {
				infiniteAmmo_Flag = !infiniteAmmo_Flag;
				PlayToggleSound(infiniteAmmo_Flag);
				num6Last = true;
			}
		}
		else {
			num6Last = false;
		}

		// Hotkey: Infinite Suppressors
		if (GetAsyncKeyState(VK_NUMPAD7) & 0x8000) {
			if (!num7Last) {
				InfiniteSuppressors_Flag = !InfiniteSuppressors_Flag;
				PlayToggleSound(InfiniteSuppressors_Flag);
				num7Last = true;
			}
		}
		else {
			num7Last = false;
		}
		
		// Hotkey: Infinite Items
		if (GetAsyncKeyState(VK_NUMPAD8) & 0x8000) {
			if (!num8Last) {
				items_Flag = !items_Flag;

				mem::ToggleNop(
					reinterpret_cast<BYTE*>(moduleBase + 0x6CE3B),  // destination address
					reinterpret_cast<const BYTE*>("\x66\x89\x48\x14"),  // original bytes to restore
					4,  // instruction length (4 bytes)
					items_Flag
				);

				PlayToggleSound(items_Flag);
				num8Last = true;
			}
		}
		else {
			num8Last = false;
		}

		// Hotkey: Fly/Super Run
		if (GetAsyncKeyState(VK_NUMPAD9) & 0x8000) {
			if (!num9Last) {
				speed1_Flag = !speed1_Flag;
				PlayToggleSound(speed1_Flag);
				num9Last = true;
			}
		}
		else {
			num9Last = false;
		}
	}

	//if (GetAsyncKeyState(VK_MENU) & 0x8000)
	//{
	//	// Hotkey: Fly/Super Run
	//	if (GetAsyncKeyState(VK_NUMPAD0) & 0x8000) {
	//		if (!altNum0Last) {
	//			speed1_Flag = !speed1_Flag;
	//			PlayToggleSound(speed1_Flag);
	//			altNum0Last = true;
	//		}
	//	}
	//	else {
	//		altNum0Last = false;
	//	}
	//}

	// player stats
	if (toggle0)
	{
		uintptr_t health_ptr = mem::FindAddress(moduleBase + 0x23FED468, { });
		*(uint16_t*)health_ptr = hpValue;
	}
	if (toggle11)
	{
		uintptr_t MGR_Health_ptr = mem::FindAddress(moduleBase + 0x23FED490,{ });
		*(int*)MGR_Health_ptr = MGR_hpValue;
	}
	if (toggle1)
	{
		uintptr_t psyche_ptr = mem::FindAddress(moduleBase + 0x23FED46C, { });
		*(uint16_t*)psyche_ptr = psycheValue;
	}
	if (toggle2)
	{
		uintptr_t stress_ptr = mem::FindAddress(moduleBase + 0x23FED470, { });
		*(uint16_t*)stress_ptr = stressValue;
	}
	if (toggle3)
	{
		uintptr_t battery_ptr = mem::FindAddress(moduleBase + 0x23FED472, { });
		*(uint16_t*)battery_ptr = batteryValue;
	}
	if (toggle9)
	{
		uintptr_t drebinPoints_ptr = mem::FindAddress(moduleBase + 0x23FECAE0, { });
		*(int*)drebinPoints_ptr = dpValue;
	}
	
	// items
	if (toggle10)
	{
		uintptr_t stunG_ptr = mem::FindAddress(moduleBase + 0x1D82318, { });
		*(uint16_t*)stunG_ptr = stunGValue;
	}
	if (toggle4)
	{
		uintptr_t ration_ptr = mem::FindAddress(moduleBase + 0x1D8436C, { });
		*(uint16_t*)ration_ptr = rationValue;
	}
	if (toggle5)
	{
		uintptr_t noodles_ptr = mem::FindAddress(moduleBase + 0x1D843B4, { });
		*(uint16_t*)noodles_ptr = noodlesValue;
	}
	if (toggle6)
	{
		uintptr_t regain_ptr = mem::FindAddress(moduleBase + 0x1D843FC, { });
		*(uint16_t*)regain_ptr = regainValue;
	}
	if (toggle7)
	{
		uintptr_t pentazemin_ptr = mem::FindAddress(moduleBase + 0x1D84444, { });
		*(uint16_t*)pentazemin_ptr = pentazeminValue;
	}
	if (toggle8)
	{
		uintptr_t compress_ptr = mem::FindAddress(moduleBase + 0x1D8448C, { });
		*(uint16_t*)compress_ptr = compressValue;
	}
	
	if (speed1_Flag)
	{
		PlayerSpeed_Function();
	}
			
	if (GetAsyncKeyState(VK_MENU) & 0x8000 && GetAsyncKeyState(VK_HOME) & 0x8000) 
	{
		deactivate_All();  // Deactivate all cheats/checkboxes

		PlaySoundA(MAKEINTRESOURCEA(101), dll_handle, SND_RESOURCE | SND_ASYNC);
	}

	ImGuiIO& io = ImGui::GetIO();
	fontManager.UpdateFont(io);

	ImGui_ImplDX11_NewFrame();
	ImGui_ImplWin32_NewFrame();

	ImGui::NewFrame();

	ImGui::GetIO().MouseDrawCursor = show;
	if (show)
	{
		ImGui::SetNextWindowSize(ImVec2(1000, 1000), ImGuiCond_FirstUseEver);

		ImGui::PushStyleColor(ImGuiCol_Text, ImColor(222, 0, 0).Value);  // push red
		ImGui::PushStyleColor(ImGuiCol_TitleBgActive, ImColor(255, 255, 255, 180).Value);  // push transparent grey
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ImColor(0, 0, 0, 210).Value);  // push transparent black
		ImGui::PushStyleColor(ImGuiCol_ResizeGrip, ImColor(133, 0, 0, 180).Value);  // push red
		ImGui::PushStyleColor(ImGuiCol_ResizeGripActive, ImColor(60, 60, 60, 180).Value);  // push darker grey)
		ImGui::PushStyleColor(ImGuiCol_ResizeGripHovered, ImColor(90, 90, 90, 180).Value);  // push lighter grey)
		ImGuiStyle* style = &ImGui::GetStyle();
		style->WindowTitleAlign = ImVec2(0.5, 0.5);
				
		if (ImGui::Begin("Metal Gear Solid 4: Guns of the Patriots (ImGui Trainer)", NULL, ImGuiWindowFlags_NoCollapse))
		{
			ImGui::PopStyleColor(6);
			ImGui::PushStyleColor(ImGuiCol_Text, ImColor(255, 255, 255).Value);  // push white
			ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, ImColor(133, 0, 0).Value);  // push red
			ImGui::PushStyleColor(ImGuiCol_CheckMark, ImColor(222, 0, 0).Value);  // push red
			ImGui::PushStyleColor(ImGuiCol_FrameBg, ImColor(80, 80, 80, 170).Value);  // push darker grey
			ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImColor(40, 40, 40).Value);  // push darker grey
			ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImColor(100, 100, 100).Value);  // push light grey
			ImGui::PushStyleColor(ImGuiCol_SliderGrab, ImColor(133, 0, 0, 220).Value);  // push darker red
			ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImColor(133, 0, 0, 255).Value);  // push red
			ImGui::PushStyleColor(ImGuiCol_Tab, ImColor(70, 70, 70, 200).Value);  // push grey
			ImGui::PushStyleColor(ImGuiCol_TabActive, ImColor(200, 0, 0, 180).Value);  // push red
			ImGui::PushStyleColor(ImGuiCol_TabHovered, ImColor(133, 0, 0, 130).Value);  // push dark red
			ImGui::PushStyleColor(ImGuiCol_Button, ImColor(60, 60, 60, 200).Value);  // push dark grey
			ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImColor(200, 0, 0, 180).Value);  // push brighter red
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImColor(90, 90, 90).Value);  // push lighter grey
			ImGui::PushStyleColor(ImGuiCol_Header, ImColor(46, 46, 46, 200).Value);  // push grey
			ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImColor(200, 0, 0, 180).Value);  // push red
			ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImColor(133, 0, 0, 130).Value);  // push dark red
			
			float defaultHeight = ImGui::GetFrameHeight();
			float scale = fontManager.GetCurrentFontSize() / 35.0f;

			if (ImGui::BeginTabBar("MyTabBar"))
			{
				if (ImGui::BeginTabItem("Main"))
				{
					if (ImGui::Checkbox("Invulnerable", &invulnerable_Flag))
					{
						PlayToggleSound(invulnerable_Flag);
					}
					align_text("Numpad 0", ImGui::GetContentRegionAvail().x);

					if (ImGui::Checkbox("Infinite Health", &infiniteHP_Flag))
					{
						PlayToggleSound(infiniteHP_Flag);
					}
					align_text("Numpad 1", ImGui::GetContentRegionAvail().x);

					if (ImGui::Checkbox("Enemy", &enemy_Flag))
					{
						PlayToggleSound(enemy_Flag);
					}
					ImGui::Indent(42.0f);
					if (enemy_Flag)
					{
						/*if (ImGui::Checkbox("One-Hit Kill", &ohk_Flag))
						{
							PlayToggleSound(ohk_Flag);
						}
						ImGui::SameLine();
						HelpMarker("works on villain Beast forms like Laughing Octopus, Raging Raven, Crying Wolf, all their Beauty forms; Vamp, big Gekkos, and enemy NPCs");
						align_text("Numpad 3", ImGui::GetContentRegionAvail().x + 42.0f);*/

						if (ImGui::Checkbox("One-Hit Tranq", &oht_Flag))
						{
							PlayToggleSound(oht_Flag);
						}
						ImGui::SameLine();
						HelpMarker("works on villain Beast forms like Laughing Octopus, Raging Raven, Crying Wolf, all their Beauty forms; Vamp, big Gekkos, and enemy NPCs");
						align_text("Numpad 3", ImGui::GetContentRegionAvail().x + 42.0f);

						if (ImGui::Checkbox("Kill All Enemies", &KillAllEnemies_Flag))
						{
							PlayToggleSound(KillAllEnemies_Flag);
						}
						ImGui::SameLine();
						HelpMarker("To kill all, enable both 'Kill All Enemies' and 'Sleep All Enemies' simultaneously. if you still don't see an effect, try reloading checkpoint or your saved game after enabling both");

						if (ImGui::Checkbox("Sleep All Enemies", &SleepAllEnemies_Flag))
						{
							PlayToggleSound(SleepAllEnemies_Flag);
						}
						ImGui::SameLine();
						HelpMarker("For this, you don't need to enable both (this and the checkbox above) simultaneously. if you don't see an effect, try reloading checkpoint or your saved game after enabling both. this works fine on regular enemy NPCs, but I don't recommend using this with boss fights, for that, use One-Hit Tranq instead");
					}
					ImGui::Unindent(42.0f);

					if (ImGui::Checkbox("Player", &player_Flag))
					{
						PlayToggleSound(player_Flag);
					}
					
					ImGui::Indent(42.0f);
					if (player_Flag) {
						uintptr_t health_ptr = mem::FindAddress(moduleBase + 0x23FED468, { });
						if (ImGui::Checkbox("##playerhealth", &toggle0))
						{
							if (health_ptr)
								hpValue = *(uint16_t*)health_ptr;

							PlayToggleSound(toggle0);
						}
						ImGui::SameLine();
						if (health_ptr) // check if null ptr
						{
							ImGui::Text("0x%llX", (unsigned long long)(uintptr_t)health_ptr);
							ImGui::SameLine();
							ImGui::SetNextItemWidth(150.0f);
							if (ImGui::InputScalar("Player Health", ImGuiDataType_U16, (WORD*)((uintptr_t)health_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}

						uintptr_t MGR_Health_ptr = mem::FindAddress(moduleBase + 0x23FED490, { });
						if (ImGui::Checkbox("##MGRHealth", &toggle11))
						{
							if (MGR_Health_ptr)
								MGR_hpValue = *(int*)MGR_Health_ptr;

							PlayToggleSound(toggle11);
						}
						ImGui::SameLine();
						if (MGR_Health_ptr) // check if null ptr
						{
							ImGui::Text("0x%llX", (unsigned long long)(uintptr_t)MGR_Health_ptr);
							ImGui::SameLine();
							ImGui::SetNextItemWidth(150.0f);
							if (ImGui::InputScalar("Metal Gear Rex Health", ImGuiDataType_S32, (int*)((uintptr_t)MGR_Health_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}
						
						uintptr_t psyche_ptr = mem::FindAddress(moduleBase + 0x23FED46C, { });
						if (ImGui::Checkbox("##psyche", &toggle1))
						{
							if (psyche_ptr)
								psycheValue = *(uint16_t*)psyche_ptr;

							PlayToggleSound(toggle1);
						}
						ImGui::SameLine();
						if (psyche_ptr) // check if null ptr
						{
							ImGui::Text("0x%llX", (unsigned long long)(uintptr_t)psyche_ptr);
							ImGui::SameLine();
							ImGui::SetNextItemWidth(150.0f);
							if (ImGui::InputScalar("Psyche", ImGuiDataType_U16, (WORD*)((uintptr_t)psyche_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}
						
						uintptr_t stress_ptr = mem::FindAddress(moduleBase + 0x23FED470, { });
						if (ImGui::Checkbox("##stress", &toggle2))
						{
							if (stress_ptr)
								stressValue = *(uint16_t*)stress_ptr;

							PlayToggleSound(toggle2);
						}
						ImGui::SameLine();
						if (stress_ptr) // check if null ptr
						{
							ImGui::Text("0x%llX", (unsigned long long)(uintptr_t)stress_ptr);
							ImGui::SameLine();
							ImGui::SetNextItemWidth(150.0f);
							if (ImGui::InputScalar("Stress", ImGuiDataType_U16, (WORD*)((uintptr_t)stress_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}

						uintptr_t battery_ptr = mem::FindAddress(moduleBase + 0x23FED472, { });
						if (ImGui::Checkbox("##battery", &toggle3))
						{
							if (battery_ptr)
								batteryValue = *(uint16_t*)battery_ptr;

							PlayToggleSound(toggle3);
						}
						ImGui::SameLine();
						if (battery_ptr) // check if null ptr
						{
							ImGui::Text("0x%llX", (unsigned long long)(uintptr_t)battery_ptr);
							ImGui::SameLine();
							ImGui::SetNextItemWidth(150.0f);
							if (ImGui::InputScalar("Battery", ImGuiDataType_U16, (WORD*)((uintptr_t)battery_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}

						uintptr_t drebinPoints_ptr = mem::FindAddress(moduleBase + 0x23FECAE0, { });
						if (ImGui::Checkbox("##drebinpoints", &toggle9))
						{
							if (drebinPoints_ptr)
								dpValue = *(int*)drebinPoints_ptr;

							PlayToggleSound(toggle9);
						}
						ImGui::SameLine();
						if (drebinPoints_ptr) // check if null ptr
						{
							ImGui::Text("0x%llX", (unsigned long long)(uintptr_t)drebinPoints_ptr);
							ImGui::SameLine();
							ImGui::SetNextItemWidth(300.0f);
							if (ImGui::InputScalar("Drebin Points (DP)", ImGuiDataType_S32, (int*)((uintptr_t)drebinPoints_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}
						ImGui::SameLine();
						HelpMarker("Check the corresponding box for any player stat to freeze its value");
					}
					ImGui::Unindent(42.0f);
										
					if (ImGui::Checkbox("Stealth Camo", &stealthCamo_Flag))
					{
						if (stealthCamo_Flag) {
							mem::Patch(
								reinterpret_cast<BYTE*>(moduleBase + 0xB2A240),  // destination address
								reinterpret_cast<const BYTE*>("\x31\xC0\x90\x90\x90"),  // xor eax,eax and nops. replacement bytes to patch
								5);
						}
						else {
							mem::Patch(
								reinterpret_cast<BYTE*>(moduleBase + 0xB2A240),
								reinterpret_cast<const BYTE*>("\xE8\x1B\x31\x01\x00"),  // restore original bytes
								5);
						}

						PlayToggleSound(stealthCamo_Flag);
					}
					ImGui::SameLine();
					HelpMarker("machines (like Gekkos, Dwarf Gekkos etc) or shooting your weapon near an enemy can still make the alert chime go off, but it won't trigger an alert phase. regular enemy NPCs won't be able to spot you. This also gives silent footsteps. Do NOT activate while already in an alert phase because it will freeze and restart the timer");
					align_text("Numpad 4", ImGui::GetContentRegionAvail().x);

					if (ImGui::Checkbox("Stealth (Overdrive)", &Stealth_Overdrive_Flag))
					{
						PlayToggleSound(Stealth_Overdrive_Flag);
					}
					ImGui::SameLine();
					HelpMarker("Experimental. FYI, this breaks the game a little. a second Stealth cheat. if you want, use it with Stealth Camo for Ultimate Stealth. with this Stealth cheat, enemies and machines (like Gekkos, Dwarf Gekkos etc) will not be able to see you (most of the time) or hear your footsteps, but you also won't be able to interact with them fully, you won't be able to CQC or hold enemies up. NPCs will usually ignore everyone, like PMC won't fight with the Resistance/Rebel Forces, but sometimes they do depending on the situation. They also usually ignore the player, but some enemies might still shoot at you, even though no alert phase is triggered. This can also reset the timer if activated during any active threat phase");
					
					if (ImGui::Checkbox("Stealth (Ghost)", &Stealth_Ghost_Flag))
					{
						PlayToggleSound(Stealth_Ghost_Flag);
					}
					ImGui::SameLine();
					HelpMarker("third Stealth cheat. this is ok, but for a better Stealth cheat, just use Stealth Camo");

					ImGui::NewLine();
					if (ImGui::Button("Deactivate All Cheats"))
					{
						deactivate_All();  // Deactivate all cheats/checkboxes

						PlaySoundA(MAKEINTRESOURCEA(101), dll_handle, SND_RESOURCE | SND_ASYNC);
					}
					//ImGui::SameLine();
					//HelpMarker("");
					align_text("Alt+Home", ImGui::GetContentRegionAvail().x);

					fontManager.FontCombo();

					ImGui::EndTabItem();
				}

				if (ImGui::BeginTabItem("Weapon/Item"))
				{
					if (ImGui::Checkbox("No Reload", &NoReload_Flag))
					{
						PlayToggleSound(NoReload_Flag);
					}
					ImGui::SameLine();
					HelpMarker("Enable then fire weapon in order to see the effect. You must have at least 1 bullet of the selected weapon");
					align_text("Numpad 5", ImGui::GetContentRegionAvail().x);

					if (ImGui::Checkbox("Infinite Ammo", &infiniteAmmo_Flag))
					{
						PlayToggleSound(infiniteAmmo_Flag);
					}
					ImGui::SameLine();
					HelpMarker("Enable then fire weapon in order to see the effect. You must have at least 1 bullet of the selected weapon");
					align_text("Numpad 6", ImGui::GetContentRegionAvail().x);

					if (ImGui::Checkbox("Infinite Suppressors", &InfiniteSuppressors_Flag))
					{
						PlayToggleSound(InfiniteSuppressors_Flag);
					}
					ImGui::SameLine();
					HelpMarker("This does not automatically give suppressors. You have to buy at least 1 suppressor from Drebin's shop for the weapon, attach it to the weapon and then fire weapon in order to see the effect");
					align_text("Numpad 7", ImGui::GetContentRegionAvail().x);
					
					if (ImGui::Checkbox("Infinite Items", &items_Flag))
					{
						mem::ToggleNop(
							reinterpret_cast<BYTE*>(moduleBase + 0x6CE3B),  // Destination Address
							reinterpret_cast<const BYTE*>("\x66\x89\x48\x14"),  // Original Bytes to restore
							4,  // Instruction Length (4 bytes)
							items_Flag
						);

						PlayToggleSound(items_Flag);
					}
					ImGui::SameLine();
					HelpMarker("Enable then use any item to see effect. You must have at least 1 of the selected item");
					align_text("Numpad 8", ImGui::GetContentRegionAvail().x);
					
					if (ImGui::Checkbox("some Item addresses", &itemsAddy_Flag))
					{
						PlayToggleSound(itemsAddy_Flag);
					}

					ImGui::Indent(42.0f);
					if (itemsAddy_Flag) {
						uintptr_t stunG_ptr = mem::FindAddress(moduleBase + 0x1D82318, { });
						if (ImGui::Checkbox("##stunG", &toggle10))
						{
							if (stunG_ptr)
								stunGValue = *(uint16_t*)stunG_ptr;
							PlayToggleSound(toggle10);
						}
						ImGui::SameLine();
						if (stunG_ptr) // check if null ptr
						{
							ImGui::Text("0x%llX", (unsigned long long)(uintptr_t)stunG_ptr);
							ImGui::SameLine();
							ImGui::SetNextItemWidth(150.0f);
							if (ImGui::InputScalar("Stun G.", ImGuiDataType_U16, (WORD*)((uintptr_t)stunG_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}

						uintptr_t ration_ptr = mem::FindAddress(moduleBase + 0x1D8436C, { });
						if (ImGui::Checkbox("##ration", &toggle4))
						{
							if (ration_ptr)
								rationValue = *(uint16_t*)ration_ptr;

							PlayToggleSound(toggle4);
						}
						ImGui::SameLine();
						if (ration_ptr) // check if null ptr
						{
							ImGui::Text("0x%llX", (unsigned long long)(uintptr_t)ration_ptr);
							ImGui::SameLine();
							ImGui::SetNextItemWidth(150.0f);
							if (ImGui::InputScalar("Ration", ImGuiDataType_U16, (WORD*)((uintptr_t)ration_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}

						uintptr_t noodles_ptr = mem::FindAddress(moduleBase + 0x1D843B4, { });
						if (ImGui::Checkbox("##noodles", &toggle5))
						{
							if (noodles_ptr)
								noodlesValue = *(uint16_t*)noodles_ptr;

							PlayToggleSound(toggle5);
						}
						ImGui::SameLine();
						if (noodles_ptr) // check if null ptr
						{
							ImGui::Text("0x%llX", (unsigned long long)(uintptr_t)noodles_ptr);
							ImGui::SameLine();
							ImGui::SetNextItemWidth(150.0f);
							if (ImGui::InputScalar("Noodles", ImGuiDataType_U16, (WORD*)((uintptr_t)noodles_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}

						uintptr_t regain_ptr = mem::FindAddress(moduleBase + 0x1D843FC, { });
						if (ImGui::Checkbox("##regain", &toggle6))
						{
							if (regain_ptr)
								regainValue = *(uint16_t*)regain_ptr;
							PlayToggleSound(toggle6);
						}
						ImGui::SameLine();
						if (regain_ptr) // check if null ptr
						{
							ImGui::Text("0x%llX", (unsigned long long)(uintptr_t)regain_ptr);
							ImGui::SameLine();
							ImGui::SetNextItemWidth(150.0f);
							if (ImGui::InputScalar("Regain", ImGuiDataType_U16, (WORD*)((uintptr_t)regain_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}

						uintptr_t pentazemin_ptr = mem::FindAddress(moduleBase + 0x1D84444, { });
						if (ImGui::Checkbox("##pentazemin", &toggle7))
						{
							if (pentazemin_ptr)
								pentazeminValue = *(uint16_t*)pentazemin_ptr;
							PlayToggleSound(toggle7);
						}
						ImGui::SameLine();
						if (pentazemin_ptr) // check if null ptr
						{
							ImGui::Text("0x%llX", (unsigned long long)(uintptr_t)pentazemin_ptr);
							ImGui::SameLine();
							ImGui::SetNextItemWidth(150.0f);
							if (ImGui::InputScalar("Pentazemin", ImGuiDataType_U16, (WORD*)((uintptr_t)pentazemin_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}

						uintptr_t compress_ptr = mem::FindAddress(moduleBase + 0x1D8448C, { });
						if (ImGui::Checkbox("##compress", &toggle8))
						{
							if (compress_ptr)
								compressValue = *(uint16_t*)compress_ptr;
							PlayToggleSound(toggle8);
						}
						ImGui::SameLine();
						if (compress_ptr) // check if null ptr
						{
							ImGui::Text("0x%llX", (unsigned long long)(uintptr_t)compress_ptr);
							ImGui::SameLine();
							ImGui::SetNextItemWidth(150.0f);
							if (ImGui::InputScalar("Compress", ImGuiDataType_U16, (WORD*)((uintptr_t)compress_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}
						ImGui::SameLine();
						HelpMarker("Check the corresponding box for any item to freeze its value");
					}
					ImGui::Unindent(42.0f);

					ImGui::NewLine();
					ImGui::PushID("MasterInventoryManager");
					ImGui::Text("Get Any Item");
					ImGui::Text("Select Category");
					ImGui::SetNextItemWidth(450.0f * scale);
					bool isWeaponSubcategory = Is_Weapon_Subcategory(masterCategoryIdx);
					const char* categoryPreview = isWeaponSubcategory ? "Weapons" : g_AllCategories[masterCategoryIdx].categoryName;
					if (ImGui::BeginCombo("##MasterCategoryCombo", categoryPreview))
					{
						if (ImGui::Selectable("Weapons", isWeaponSubcategory))
						{
							if (!isWeaponSubcategory)
							{
								for (size_t i = 0; i < g_AllCategories.size(); ++i)
								{
									if (Is_Weapon_Subcategory(i))
									{
										masterCategoryIdx = static_cast<int>(i);
										break;
									}
								}
								masterItemIdx = 0;
								masterFilter.Clear();
							}
						}
						if (isWeaponSubcategory) ImGui::SetItemDefaultFocus();

						for (size_t i = 0; i < g_AllCategories.size(); ++i)
						{
							if (Is_Weapon_Subcategory(i))
								continue;

							bool is_selected = (masterCategoryIdx == static_cast<int>(i));
							if (ImGui::Selectable(g_AllCategories[i].categoryName, is_selected))
							{
								if (masterCategoryIdx != static_cast<int>(i))
								{
									masterCategoryIdx = static_cast<int>(i);
									masterItemIdx = 0;
									masterFilter.Clear();
								}
							}
							if (is_selected) ImGui::SetItemDefaultFocus();
						}
						ImGui::EndCombo();
					}

					isWeaponSubcategory = Is_Weapon_Subcategory(masterCategoryIdx);
					if (isWeaponSubcategory)
					{
						ImGui::Text("Select Weapon Category");
						ImGui::SetNextItemWidth(450.0f * scale);
						if (ImGui::BeginCombo("##MasterWeaponCategoryCombo", g_AllCategories[masterCategoryIdx].categoryName))
						{
							for (size_t i = 0; i < g_AllCategories.size(); ++i)
							{
								if (!Is_Weapon_Subcategory(i))
									continue;

								bool is_selected = (masterCategoryIdx == static_cast<int>(i));
								if (ImGui::Selectable(g_AllCategories[i].categoryName, is_selected))
								{
									if (masterCategoryIdx != static_cast<int>(i))
									{
										masterCategoryIdx = static_cast<int>(i);
										masterItemIdx = 0;
										masterFilter.Clear();
									}
								}
								if (is_selected) ImGui::SetItemDefaultFocus();
							}
							ImGui::EndCombo();
						}
					}

					const auto& activeCategory = g_AllCategories[masterCategoryIdx];

					ImGui::Text("Select Item/Weapon");
					ImGui::SetNextItemWidth(450.0f * scale);
					if (ImGui::BeginCombo("##MasterItemCombo", activeCategory.entries[masterItemIdx].name))
					{
						ImGui::SetNextItemWidth(350.0f * scale);
						ImGui::InputText("Search", masterFilter.InputBuf, IM_ARRAYSIZE(masterFilter.InputBuf));
						masterFilter.Build();

						for (size_t n = 0; n < activeCategory.entries.size(); ++n)
						{
							const char* entryName = activeCategory.entries[n].name;
							if (masterFilter.PassFilter(entryName) || masterFilter.InputBuf[0] == '\0')
							{
								bool is_selected = (masterItemIdx == static_cast<int>(n));
								if (ImGui::Selectable(entryName, is_selected))
								{
									masterItemIdx = static_cast<int>(n);
								}
								if (is_selected) ImGui::SetItemDefaultFocus();
							}
						}
						ImGui::EndCombo();
					}

					bool isBulletCategory = Is_Bullet_Category(masterCategoryIdx);
					bool isAttachmentCategory = Is_Attachment_Category(masterCategoryIdx);
					const auto& selectedEntry = activeCategory.entries[masterItemIdx];
					if (selectedEntry.isWeapon)
					{
						ImGui::Text("Select Weapon State");
						ImGui::SetNextItemWidth(450.0f * scale);
						if (ImGui::BeginCombo("##MasterWeaponStateCombo", w_StateOptions[masterWeaponStateIdx].name))
						{
							for (int i = 0; i < IM_ARRAYSIZE(w_StateOptions); ++i)
							{
								bool is_selected = (masterWeaponStateIdx == i);
								if (ImGui::Selectable(w_StateOptions[i].name, is_selected))
								{
									masterWeaponStateIdx = i;
								}
								if (is_selected) ImGui::SetItemDefaultFocus();
							}
							ImGui::EndCombo();
						}
					}
					else if (isBulletCategory || (isAttachmentCategory && !selectedEntry.isWeapon))
					{
						ImGui::Text("Set Bullet (Ammo) Quantity");
						ImGui::SetNextItemWidth(250.0f * scale);
						ImGui::InputScalar(
							"##BulletQuantityInput",
							ImGuiDataType_U32,
							&bulletQuantity,
							&step,
							&step_fast,
							"%u"
						);
					}
					else if (Is_Consumable_Item(selectedEntry.id))
					{
						ImGui::Text("Set Item Quantity");
						ImGui::SetNextItemWidth(250.0f * scale);
						ImGui::InputScalar(
							"##ItemQuantityInput",
							ImGuiDataType_U32,
							&itemQuantity,
							&step,
							&step_fast,
							"%u"
						);
					}

					if (ImGui::Button("Apply Individual Selection"))
					{
						if (isAttachmentCategory && !selectedEntry.isWeapon)
						{
							Give_Weapon(selectedEntry.id, 2, true);
							Give_Bullet(Get_Suppressor_Bullet_ID(selectedEntry.id), bulletQuantity);
						}
						else if (selectedEntry.isWeapon)
						{
							uint16_t targetState = static_cast<uint16_t>(w_StateOptions[masterWeaponStateIdx].stateValue);
							Give_Weapon(selectedEntry.id, targetState, true);
						}
						else if (isBulletCategory)
						{
							Give_Bullet(selectedEntry.id, bulletQuantity);
						}
						else
						{
							uint16_t amountToGive = Is_Consumable_Item(selectedEntry.id) ? static_cast<uint16_t>(itemQuantity) : 1;
							Give_Item(selectedEntry.id, amountToGive, true);
						}

						PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
					}

					if (isAttachmentCategory)
					{
						if (ImGui::Button("Give All Attachments"))
						{
							Give_All_Attachments();
							PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
						}
						ImGui::SameLine();
						HelpMarker("Your selection above sets quantity or weapon state for all attachments here");
					}
					else if (selectedEntry.isWeapon)
					{
						if (ImGui::Button("Give All Weapons"))
						{
							Give_All_Weapons();
							PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
						}
						ImGui::SameLine();
						HelpMarker("Your selection above sets Weapon State for all weapons here");
					}
					else if (isBulletCategory)
					{
						if (ImGui::Button("Give All Bullets"))
						{
							Give_All_Bullets();
							PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
						}
						ImGui::SameLine();
						HelpMarker("Your selection above sets Ammo Quantity for all ammo types here");
					}
					else if (activeCategory.categoryName == std::string("Items"))
					{
						if (Is_Consumable_Item(selectedEntry.id))
						{
							if (ImGui::Button("Give All Consumables"))
							{
								Give_All_Consumables();
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
							ImGui::SameLine();
							HelpMarker("Sets every consumable item to the Item Quantity above");
						}
						else
						{
							if (ImGui::Button("Give All Items"))
							{
								Give_All_Items();
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
							ImGui::SameLine();
							HelpMarker("Gives every item; consumables use the last Item Quantity value");
						}
					}
					else
					{
						const std::string giveAllLabel = "Give All " + std::string(activeCategory.categoryName);
						if (ImGui::Button(giveAllLabel.c_str()))
						{
							Give_All_Items_In_Category(activeCategory.categoryName);
							PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
						}
						ImGui::SameLine();
						HelpMarker("Gives every entry in this category without queuing acquisition notifications");
					}
					ImGui::PopID();

					ImGui::EndTabItem();
				}

				if (ImGui::BeginTabItem("Movement"))
				{
					if (ImGui::Checkbox("Fly/Super Run", &speed1_Flag))
					{
						PlayToggleSound(speed1_Flag);
					}
					ImGui::SameLine();
					HelpMarker("Fly controls: \nCaps Lock - Forwards\nX - Upwards\nY - Downwards\nZ - Speed up\nC - Slow down\n\nYou can clip through walls with this. Also, lol don't press the hotkey during a cutscene. You might get stuck.");
					align_text("Numpad 9", ImGui::GetContentRegionAvail().x);

					if (speed1_Flag)
					{
						ImGui::Text("Edit Speed Modifier");
						ImGui::SameLine();
						ImGui::SetNextItemWidth(400.0f * scale);
						ImGui::SliderFloat("##SpeedSlider", &playerSpeed, 20.0f, 400.0f, "%.1f");
						
					}

					if (ImGui::TreeNode("Player Coordinates"))
					{
						if (pCoords)
						{
							float* posx_ptr = reinterpret_cast<float*>((uintptr_t)pCoords + 0x0);
							float* posy_ptr = reinterpret_cast<float*>((uintptr_t)pCoords + 0x4);
							float* posz_ptr = reinterpret_cast<float*>((uintptr_t)pCoords + 0x8);

							ImGui::Text("0x%llX", (unsigned long long)(uintptr_t)posx_ptr);
							ImGui::SameLine();
							ImGui::SetNextItemWidth(200.0f);
							ImGui::InputFloat("Player X", posx_ptr, 0.0f, 0.0f, "%.2f", ImGuiInputTextFlags_EnterReturnsTrue);

							ImGui::Text("0x%llX", (unsigned long long)(uintptr_t)posy_ptr);
							ImGui::SameLine();
							ImGui::SetNextItemWidth(200.0f);
							ImGui::InputFloat("Player Y", posy_ptr, 0.0f, 0.0f, "%.2f", ImGuiInputTextFlags_EnterReturnsTrue);

							ImGui::Text("0x%llX", (unsigned long long)(uintptr_t)posz_ptr);
							ImGui::SameLine();
							ImGui::SetNextItemWidth(200.0f);
							ImGui::InputFloat("Player Z", posz_ptr, 0.0f, 0.0f, "%.2f", ImGuiInputTextFlags_EnterReturnsTrue);
						}
						ImGui::TreePop();
					}
					ImGui::SameLine();
					HelpMarker("Enable Fly/Super Run and then move a little to see player coordinates show up here");
					
					ImGui::EndTabItem();
				}

				if (ImGui::BeginTabItem("Notes"))
				{
					ImGui::Text("Check the corresponding box for any player stat (psyche, stress, etc) or item (ration, noodles, etc) to freeze the value");
					ImGui::EndTabItem();
				}
				
				ImGui::EndTabBar();
			}
			ImGui::PopStyleColor(17);

			ImGui::End();
		}
	}
	ImGui::EndFrame();
	ImGui::Render();

	p_context->OMSetRenderTargets(1, &mainRenderTargetView, NULL);
	ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

	const auto result = p_present(p_swap_chain, sync_interval, flags);
	if (Detach_ImGui)
		Shutdown();
	return result;
}

DWORD __stdcall EjectThread(LPVOID lpParameter)
{
	Sleep(750);
	FreeLibraryAndExitThread(dll_handle, 0);
	return 0;
}

void Shutdown()
{
	// Cleanup
	if (MH_DisableHook(MH_ALL_HOOKS) != MH_OK)
	{
		return;
	}
	if (MH_Uninitialize() != MH_OK)
	{
		return;
	}

	// ******* Restore bytes back when uninjecting cheat ******** //

	// Invulnerable hook
	uintptr_t module_address0 = moduleBase + 0x96BCE0;
	setmemory_back((void*)module_address0, (BYTE*)"\x48\x8B\xC4\x55\x53\x56\x57\x48\x8D\x68\xA1\x48\x81\xEC\xD8\x00\x00\x00",18);

	// Infinite Health hook
	uintptr_t module_address1 = moduleBase + 0x96C563;
	setmemory_back((void*)module_address1, (BYTE*)"\x66\x41\x89\x89\x48\x0B\x00\x00\xF6\x87\x04\x02\x00\x00\x04", 15);
	
	// Enemy State hook
	uintptr_t module_address14 = moduleBase + 0xB8824E;
	setmemory_back((void*)module_address14, (BYTE*)"\x8B\x87\x24\x03\x00\x00\xF7\xD8\x48\x63\xC8\x48\xC1\xF9\x3F", 15);

	// No Reload hook
	uintptr_t module_address3 = moduleBase + 0x6E25D;
	setmemory_back((void*)module_address3, (BYTE*)"\x66\x89\x4B\x30\x45\x85\xD2\x0F\x8E\x5D\x01\x00\x00\x48\x8B\x05\xA7\x7C\xD1\x01", 20);

	// Infinite Ammo (Firearms) hook
	uintptr_t module_address4 = moduleBase + 0x6E2C7;
	setmemory_back((void*)module_address4, (BYTE*)"\x66\x41\x89\x80\xA0\x00\x00\x00\x40\x84\x73\x2C\x0F\x84\xEE\x00\x00\x00", 18);
	// Infinite Ammo (Throwables) hook
	uintptr_t module_address16 = moduleBase + 0x6E3B6;
	setmemory_back((void*)module_address16, (BYTE*)"\x66\x41\x0F\x45\x80\xA0\x00\x00\x00\x66\x41\x89\x80\xA0\x00\x00\x00", 17);

	// Infinite Suppressors hook
	uintptr_t module_address8 = moduleBase + 0x6E2EA;
	setmemory_back((void*)module_address8, (BYTE*)"\x66\xFF\x48\x30\x48\x8D\x14\x49\x66\xFF\x8C\xD7\xA0\x00\x00\x00",16);

	// Stealth Camo hook
	uintptr_t module_address5 = moduleBase + 0x8DAB0D;
	setmemory_back((void*)module_address5, (BYTE*)"\x41\xD3\xE0\x48\x8D\x05\xA5\xA6\x5D\x23\x42\x8B\x04\x88", 14);
	// Stealth (Overdrive) hook
	uintptr_t module_address17 = moduleBase + 0xB3D360;
	setmemory_back((void*)module_address17, (BYTE*)"\x40\x53\x48\x83\xEC\x20\x48\x8B\xD9\xE8\x22\x01\x00\x00", 14);
	// Stealth (Ghost) hook
	uintptr_t module_address18 = moduleBase + 0xB46440;
	setmemory_back((void*)module_address18, (BYTE*)"\x40\x55\x56\x57\x41\x56\x48\x83\xEC\x68\x45\x33\xF6\x48\x8B\xFA", 16);
	// No Alerts hook
	uintptr_t module_address2 = moduleBase + 0xB5F120;
	setmemory_back((void*)module_address2, (BYTE*)"\x48\x89\x4C\x24\x08\x53\x48\x81\xEC\x90\x00\x00\x00\x48\x8B\xD9", 16);
	
	mem::Patch(
		reinterpret_cast<BYTE*>(moduleBase + 0xB2A240),
		reinterpret_cast<const BYTE*>("\xE8\x1B\x31\x01\x00"),  // restore original bytes for silent footsteps stealth cheat
		5);

	mem::Patch(
		reinterpret_cast<BYTE*>(moduleBase + 0x6CE3B),
		reinterpret_cast<const BYTE*>("\x66\x89\x48\x14"),  // restore bytes for infinite items cheat
		4);

	// Get View Angles hook
	uintptr_t module_address6 = moduleBase + 0xBABCA;
	setmemory_back((void*)module_address6, (BYTE*)"\xF3\x0F\x7F\x51\x10\x0F\x28\x15\x1A\x75\x5A\x01\x66\x41\x0F\x38\x00\xD7", 18);

	// Get Player Coordinates hook
	uintptr_t module_address7 = moduleBase + 0xD33C02;
	setmemory_back((void*)module_address7, (BYTE*)"\xF3\x0F\x11\x53\x18\x48\x8B\x93\x98\x01\x00\x00\x48\x85\xD2", 15);

	// Psyche LOctopus/RRaven hook
	uintptr_t module_address9 = moduleBase + 0xB7F83B;
	setmemory_back((void*)module_address9, (BYTE*)"\x48\xC1\xF9\x3F\x23\xC8\x03\xCA\x41\x89\x88\x1C\x03\x00\x00", 15);
	// Psyche CWolf hook
	uintptr_t module_address10 = moduleBase + 0xFE7BCC;
	setmemory_back((void*)module_address10, (BYTE*)"\x23\xC1\x48\x8B\xCF\x89\x83\x1C\x03\x00\x00\x8D\x42\x01", 14);
	// Psyche Vamp hook
	uintptr_t module_address11 = moduleBase + 0x1122ACB;
	setmemory_back((void*)module_address11, (BYTE*)"\x48\xC1\xF9\x3F\x23\xC8\x89\x8B\x24\x03\x00\x00\x8B\xD1", 14);
	// Psyche Gekkos hook
	uintptr_t module_address12 = moduleBase + 0xB88382;
	setmemory_back((void*)module_address12, (BYTE*)"\x66\x89\x97\x40\x03\x00\x00\x0F\xB7\x87\x42\x03\x00\x00", 14);
	// Psyche Beautys hook
	uintptr_t module_address13 = moduleBase + 0x11733E7;
	setmemory_back((void*)module_address13, (BYTE*)"\x89\x85\x1C\x03\x00\x00\x01\x9F\x7C\x46\x00\x00\x8B\x95\x1C\x03\x00\x00", 18);
	// Psyche regular Enemy NPCs hook
	uintptr_t module_address15 = moduleBase + 0xC5C288;
	setmemory_back((void*)module_address15, (BYTE*)"\x8B\x83\x24\x03\x00\x00\xF7\xD8\x48\x63\xC8\x48\xC1\xF9\x3F", 15);

	ImGui_ImplDX11_Shutdown();
	ImGui_ImplWin32_Shutdown();
	ImGui::DestroyContext();

	if (mainRenderTargetView) { mainRenderTargetView->Release(); mainRenderTargetView = NULL; }
	if (p_context) { p_context->Release(); p_context = NULL; }
	if (p_device) { p_device->Release(); p_device = NULL; }
	SetWindowLongPtr(window, GWLP_WNDPROC, (LONG_PTR)(oWndProc));

	CreateThread(0, 0, EjectThread, 0, 0, 0);
}

//"main" loop
int WINAPI main()
{
	Sleep(3000);

	if (!get_present_pointer())
	{
		return 1;
	}

	MH_STATUS status = MH_Initialize();
	if (status != MH_OK)
	{
		return 1;
	}

	if (MH_CreateHook(reinterpret_cast<void**>(p_present_target), &detour_present, reinterpret_cast<void**>(&p_present)) != MH_OK) {
		return 1;
	}

	if (MH_EnableHook(p_present_target) != MH_OK) {
		return 1;
	}
		
	while (true)
	{
		if (GetAsyncKeyState(VK_MENU) & 0x8000 && GetAsyncKeyState(VK_END) & 0x8000)
		{
			Detach_ImGui = true;
			break;
		}
	}
}


BOOL __stdcall DllMain(HINSTANCE hModule, DWORD dwReason, LPVOID lpReserved)
{
	if (dwReason == DLL_PROCESS_ATTACH)
	{
		dll_handle = hModule;
		CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)main, NULL, 0, NULL);
	}
	else if (dwReason == DLL_PROCESS_DETACH)
	{

	}
	return TRUE;
}
