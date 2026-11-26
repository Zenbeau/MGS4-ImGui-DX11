#include "TrainerRenderGate.h"
#define TRAINER_MENU_INPUT_IMPLEMENTATION
#include "TrainerMenuInput.h"
#define WIN32_LEAN_AND_MEAN
#include "TrainerLog.h"
#include "TrainerNavigation.h"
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
#include <array>
#include <sstream>
#include <cstdint>
#include <atomic>
#include <mutex>
#include <cstring>
#include <cstdlib>
#include <cmath> // For sin and cos functions
#include <mmsystem.h>  // for playing sounds
#pragma comment(lib, "Winmm.lib")  // for playing sounds

#include "globals.h"
#include "TrainerFlight.h"

#include <fstream>   // for std::ifstream
#include <string>    // for std::string, std::getline
#include <algorithm> // for std::clamp
#include "../ext/assets/Font.h"
#include "TrainerLayout.h"
#include "appearance.h"

// Globals
HINSTANCE dll_handle;
std::atomic<bool> Detach_ImGui{ false };
bool disableAllHotkeys = false;
bool blockHotkeysLast = false;
bool deactivateHomeLast = false;
bool show = false; // used to toggle menu

// Custom FPS limit. Keep the edit buffer separate until Enter is pressed.
bool customFpsEnabled = false;
// Fixed at startup, before installing hooks. ASI mods are loaded for the session.
bool mgsFpsUnlockLoaded = false;
int fpsLimitInput = 60;
int committedFpsLimit = 60;
std::atomic<int> fpsTargetOverride{ -1 }; // -1 uses the game's original target
float measuredGameFps = 0.0f;
LONGLONG lastFpsPacedCounter = 0;
LONGLONG fpsSampleStartCounter = 0;
int fpsSampleFrameCount = 0;

// Gets "mgs4.exe" base module address
HMODULE hModule = GetModuleHandle(NULL);
uintptr_t moduleBase = reinterpret_cast<uintptr_t>(hModule);

uintptr_t playerStateSlot{};
uintptr_t playerHealthOffset{};
uintptr_t beautyStressOffset{};
uintptr_t weaponArrayBase{};
uintptr_t ammoArrayBase{};
uintptr_t itemArrayBase{};
uintptr_t goldCamoFlag{};
uintptr_t runGclScriptAddress{};
uintptr_t registerActorAddress{};
uintptr_t restoreActorVitalsAddress{};

// Which cheats resolved against the running game build. A cheat whose signature
// stops matching after an update stays false: its hook is never installed and its
// menu controls and hotkey are disabled, while everything else keeps working.
struct FeatureAvailability
{
	bool invulnerable{}, infiniteHealth{}, enemyState{}, oneHitTranq{};
	bool stealthCamo{}, overdrive{}, ghost{}, noAlerts{};
	bool noReload{}, infiniteAmmo{}, suppressors{}, infiniteItems{};
	bool playerCoords{}, inventory{}, goldCamo{}, movement{}, fpsLimit{}, npcSpawn{};
};
FeatureAvailability g_Available;

// Invulnerable
uintptr_t JumpBack0{};
bool invulnerable_Flag{ 0 };

// Infinite Health
uintptr_t JumpBack1{};
bool infiniteHP_Flag{ false };

// Enemy State
bool KillAllEnemies_Flag{ false };
bool SleepAllEnemies_Flag{ false };
uintptr_t JumpBack14{};
// One Hit Kill
//bool ohk_Flag{ 0 };

// player stats
bool toggle0{};
static uint16_t hpValue{};
bool toggle11{};
static int MGR_hpValue{};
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
uintptr_t conditionaljumpA{};
uintptr_t conditionaljumpAmmo{};
uintptr_t noReloadData{};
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
uintptr_t callback1{};
// Stealth (Ghost)
bool Stealth_Ghost_Flag{ false };
uintptr_t JumpBack18{};
// No Alerts
bool NoAlerts_Flag{ false };
uintptr_t JumpBack2{};

// Player Movement Speed
bool speed1_Flag{ false };
bool playerFly_Flag{ false };
float playerSpeed{ 200.0f };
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

struct CodePatch
{
	BYTE* address{};
	std::vector<BYTE> original;
};

static CodePatch footstepPatch;
static CodePatch infiniteItemsPatch;

// Search only the executable's .text section and reject ambiguous signatures.
uintptr_t FindAob(const char* pattern)
{
	const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(moduleBase);
	if (!dos || dos->e_magic != IMAGE_DOS_SIGNATURE)
		return 0;
	const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(moduleBase + dos->e_lfanew);
	if (nt->Signature != IMAGE_NT_SIGNATURE)
		return 0;

	std::vector<int> bytes;
	std::istringstream input(pattern);
	std::string token;
	while (input >> token)
	{
		if (token.find('?') != std::string::npos)
			bytes.push_back(-1);
		else
		{
			char* end = nullptr;
			const auto value = std::strtoul(token.c_str(), &end, 16);
			if (*end || value > 0xFF)
				return 0;
			bytes.push_back(static_cast<int>(value));
		}
	}
	if (bytes.empty())
		return 0;
	const auto anchor = std::find_if(bytes.begin(), bytes.end(), [](int value) { return value >= 0; });
	if (anchor == bytes.end())
		return 0;
	const size_t anchorIndex = static_cast<size_t>(anchor - bytes.begin());

	uintptr_t found = 0;
	const auto sections = IMAGE_FIRST_SECTION(nt);
	for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
	{
		if (std::memcmp(sections[i].Name, ".text", 5) != 0)
			continue;
		const auto start = reinterpret_cast<const BYTE*>(moduleBase + sections[i].VirtualAddress);
		const size_t length = sections[i].Misc.VirtualSize;
		if (length < bytes.size())
			return 0;
		for (size_t j = 0; j <= length - bytes.size(); ++j)
		{
			const auto hit = static_cast<const BYTE*>(std::memchr(start + j + anchorIndex,
				*anchor, length - j - anchorIndex));
			if (!hit)
				break;
			j = static_cast<size_t>(hit - start) - anchorIndex;
			if (j > length - bytes.size())
				break;
			size_t k = 0;
			for (; k < bytes.size(); ++k)
				if (bytes[k] >= 0 && start[j + k] != bytes[k])
					break;
			if (k == bytes.size())
			{
				if (found)
					return 0;
				found = reinterpret_cast<uintptr_t>(start + j);
			}
		}
	}
	return found;
}

// CE readmem equivalent: keep the exact bytes from this build for restoration.
std::vector<BYTE> ReadMem(uintptr_t address, size_t length)
{
	const auto first = reinterpret_cast<const BYTE*>(address);
	return { first, first + length };
}

// CE reassemble equivalent for the rel32 branch/call and RIP-relative loads used below.
uintptr_t ReassembleRelativeTarget(uintptr_t instruction, size_t displacementOffset, size_t instructionLength)
{
	int32_t displacement{};
	std::memcpy(&displacement, reinterpret_cast<const void*>(instruction + displacementOffset), sizeof(displacement));
	return instruction + instructionLength + displacement;
}

bool InstallAobHook(const char* pattern, size_t offset, size_t length, void* detour, uintptr_t& jumpBack,
	uintptr_t* matchedSite = nullptr)
{
	const uintptr_t match = TRAINER_LOG_BOOL("Signature lookup pattern", FindAob(pattern));
	TrainerLog::Write("Lookup match: %s", match ? "found" : "missing/ambiguous");
	if (!match)
		return false;
	const uintptr_t site = match + offset;
	if (matchedSite)
		*matchedSite = site;
	const auto original = ReadMem(site, length);
	if (TRAINER_LOG_STATUS("MH_CreateHook detour", MH_CreateHook(reinterpret_cast<void*>(site), detour, nullptr)) != MH_OK)
		return false;
	jumpBack = site + original.size();
	return true;
}

bool CaptureCodePatch(const char* pattern, size_t offset, size_t length, CodePatch& patch)
{
	const uintptr_t match = TRAINER_LOG_BOOL("Signature lookup pattern", FindAob(pattern));
	TrainerLog::Write("Lookup match: %s", match ? "found" : "missing/ambiguous");
	if (!match)
		return false;
	patch.address = reinterpret_cast<BYTE*>(match + offset);
	patch.original = ReadMem(match + offset, length);
	return true;
}

void ToggleCodePatch(const CodePatch& patch, bool enabled, const BYTE* replacement)
{
	if (!patch.address || patch.original.empty())
		return;
	DWORD oldProtection{};
	if (!TRAINER_LOG_WIN32("VirtualProtect", VirtualProtect(patch.address, patch.original.size(), PAGE_EXECUTE_READWRITE, &oldProtection)))
		return;
	std::memcpy(patch.address, enabled ? replacement : patch.original.data(), patch.original.size());
	FlushInstructionCache(GetCurrentProcess(), patch.address, patch.original.size());
	DWORD unused{};
	TRAINER_LOG_WIN32("VirtualProtect", VirtualProtect(patch.address, patch.original.size(), oldProtection, &unused));
}

void SetSilentFootsteps(bool enabled)
{
	static const BYTE replacement[] = { 0x31, 0xC0, 0x90, 0x90, 0x90 };
	ToggleCodePatch(footstepPatch, enabled, replacement);
}

void SetInfiniteItems(bool enabled)
{
	static const BYTE replacement[] = { 0x90, 0x90, 0x90, 0x90 };
	ToggleCodePatch(infiniteItemsPatch, enabled, replacement);
}

struct PickupNotice
{
	uint32_t category{};
	uint32_t id{};
	uint32_t quantity{};
	uint32_t ammoId{};
	uint32_t reserved{};
	uint32_t mode{};
	uint8_t padding[9]{};
	uint8_t flags{};
	uint8_t trailing[6]{};
};
static_assert(sizeof(PickupNotice) == 0x28 && offsetof(PickupNotice, flags) == 0x21);

std::mutex pickupNoticeMutex;
std::vector<PickupNotice> pendingPickupNotices;
std::atomic<bool> pickupNoticePending{ false };
void ProcessPickupNotices();

void ClearPickupNotices()
{
	std::lock_guard<std::mutex> lock(pickupNoticeMutex);
	pendingPickupNotices.clear();
	pickupNoticePending.store(false, std::memory_order_release);
}

uintptr_t PlayerStatAddress(uintptr_t offset)
{
	const uintptr_t state = playerStateSlot ? *reinterpret_cast<const uintptr_t*>(playerStateSlot) : 0;
	return state ? state + offset : 0;
}

// Health, psyche, stress, battery and Rex health sit at offsets taken from the health signature.
uintptr_t HealthStatAddress(uintptr_t offset)
{
	return playerHealthOffset ? PlayerStatAddress(playerHealthOffset + offset) : 0;
}

void DrawGeneralStats(float scale)
{
	struct Stat { const char* name; uintptr_t offset; ImGuiDataType type; };
	static const Stat stats[] = {
		{ "Completed Playthroughs", 0x0000, ImGuiDataType_U32 },
		{ "Continues", 0x0158, ImGuiDataType_U16 },
		{ "Total Play Time (Ticks)", 0x0168, ImGuiDataType_U32 },
		{ "Alert Phases", 0x016E, ImGuiDataType_U16 },
		{ "Kills", 0x0178, ImGuiDataType_U16 },
		{ "Special Items Used (Bandana=1, Stealth Camo=2, All=3)", 0x017A, ImGuiDataType_U16 },
		{ "CQC Uses", 0x0180, ImGuiDataType_U16 },
		{ "Headshots", 0x0182, ImGuiDataType_U16 },
		{ "Knife Kills", 0x0184, ImGuiDataType_U16 },
		{ "Knife Knockouts", 0x0186, ImGuiDataType_U16 },
		{ "Prone Side Rolls", 0x0188, ImGuiDataType_U16 },
		{ "Forward Rolls", 0x018A, ImGuiDataType_U16 },
		{ "Combat Highs", 0x018C, ImGuiDataType_U16 },
		{ "Weapon Pickups", 0x018E, ImGuiDataType_U16 },
		{ "Item Pickups", 0x0190, ImGuiDataType_U16 },
		{ "Hold-ups", 0x0192, ImGuiDataType_U16 },
		{ "Body Searches", 0x0194, ImGuiDataType_U16 },
		{ "Praises", 0x0196, ImGuiDataType_U16 },
		{ "Items Donated", 0x0198, ImGuiDataType_U16 },
		{ "Syringe Uses", 0x019A, ImGuiDataType_U16 },
		{ "Scanning Plug Uses", 0x019C, ImGuiDataType_U16 },
		{ "Playboy Pages Turned", 0x019E, ImGuiDataType_U16 },
		{ "Emotion Magazine Pages Turned", 0x01A0, ImGuiDataType_U16 },
		{ "Crouch Time (Ticks)", 0x01A8, ImGuiDataType_U32 },
		{ "Crawl Time (Ticks)", 0x01AC, ImGuiDataType_U32 },
		{ "Wall-Press Time (Ticks)", 0x01B4, ImGuiDataType_U32 },
		{ "Box/Drum Time 1 (Ticks)", 0x01B8, ImGuiDataType_U32 },
		{ "Box/Drum Time 2 (Ticks)", 0x01BC, ImGuiDataType_U32 },
		{ "Recovery Items Used", 0x0AE0, ImGuiDataType_U16 },
		{ "Flashbacks Viewed", 0x5A34, ImGuiDataType_U16 }
	};
	if (!PlayerStatAddress(0))
	{
		ImGui::TextDisabled("Player statistics unavailable");
		return;
	}
	for (const auto& stat : stats)
	{
		ImGui::SetNextItemWidth(150.0f * scale);
		if (ImGui::InputScalar(stat.name, stat.type,
			reinterpret_cast<void*>(PlayerStatAddress(stat.offset)),
			nullptr, nullptr, nullptr, ImGuiInputTextFlags_EnterReturnsTrue))
			PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
	}
}

bool ReadMovementController(XINPUT_STATE& state)
{
    return TrainerInputCapture::ReadMovementController(state);
}

// NPC Spawner - GCL actor program hashes.
// An actor can only be spawned safely when its archive is loaded by the current stage.
enum class NpcProgramId : uint32_t
{
	MiddleEastMilitia = 0x1AD855,
	MiddleEastOperator = 0xCE46A1,
	MiddleEastPMC = 0x3E2D3E,
	SouthAmericaRebel = 0xABDA77,
	SouthAmericaPMC = 0xA64BBE,
	EasternEuropePMC = 0x83833E,
	HavenTrooper = 0xD0B817,
	EventHavenTrooper = 0x2E5617,
	EventPoweredSuitSoldier = 0xC4B5EB,
	D9 = 0x44D7AF,
};

struct NpcDefinition
{
	const char* stage;
	const char* name;
	NpcProgramId programId;
	bool hasSpawnProfile;
};

static constexpr NpcDefinition g_NpcDefinitions[] =
{
	{ "Act 1 - Middle East", "Militia", NpcProgramId::MiddleEastMilitia, false },
	{ "Act 1 - Middle East", "Operator", NpcProgramId::MiddleEastOperator, false },
	{ "Act 1 - Middle East", "PMC", NpcProgramId::MiddleEastPMC, false },
	{ "Act 2 - South America", "Rebel", NpcProgramId::SouthAmericaRebel, false },
	{ "Act 2 - South America", "PMC", NpcProgramId::SouthAmericaPMC, true },
	{ "Act 3 - Eastern Europe", "PMC", NpcProgramId::EasternEuropePMC, false },
	{ "Act 5 - Outer Haven", "Haven Trooper", NpcProgramId::HavenTrooper, false },
	{ "Event / Other", "Event Haven Trooper", NpcProgramId::EventHavenTrooper, false },
	{ "Event / Other", "Powered Suit Soldier", NpcProgramId::EventPoweredSuitSoldier, false },
	{ "Event / Other", "Dwarf Gekko (D9)", NpcProgramId::D9, false },
};

enum class NpcSpawnStatus : uint32_t
{
	Idle,
	Queued,
	Success,
	PlayerUnavailable,
	ActorCaptureFailed,
	ActorInitializationFailed,
	UnsupportedSpawnProfile,
};

static std::atomic<bool> g_NpcSpawnRequested{ false };
static std::atomic<uint32_t> g_QueuedNpcProgram{ static_cast<uint32_t>(NpcProgramId::SouthAmericaPMC) };
static std::atomic<uintptr_t> g_CapturedNpcActor{ 0 };
static std::atomic<bool> g_CaptureNpcAllocation{ false };
static std::atomic<DWORD> g_NpcSpawnThreadId{ 0 };
static std::atomic<NpcSpawnStatus> g_NpcSpawnStatus{ NpcSpawnStatus::Idle };
// Seed the generated strcode from the DLL load time so hot-reloading a test DLL
// cannot reuse the previous build's first actor identity inside the same stage.
static std::atomic<uint32_t> g_NpcInstanceCounter{
	(static_cast<uint32_t>(GetTickCount64()) & 0x00FFFFFEu) | 1u
};
static float g_NpcSpawnDistance = 1500.0f;
static int g_SelectedNpcCategory = 1;
static int g_SelectedNpc = 1;

using GameAllocator = void* (__fastcall*)(int32_t pool, uint64_t size);
using RunGclScript = uint64_t(__fastcall*)(uint8_t* script, void* context, uint32_t mode);
using StageRecordLookup = void* (__fastcall*)(uint32_t recordType, uint32_t stageId, uint32_t actorIdentity);
static GameAllocator g_OriginalGameAllocator = nullptr;
static StageRecordLookup g_OriginalStageRecordLookup = nullptr;
alignas(16) static uint8_t g_NpcSyntheticStagePayload[0x24]{};
static std::atomic<uint32_t> g_NpcSyntheticStageIdentity{ 0 };
static std::atomic<bool> g_NpcSyntheticStageRecordActive{ false };

void* __fastcall HookStageRecordLookup(uint32_t recordType, uint32_t stageId, uint32_t actorIdentity)
{
	if (g_NpcSyntheticStageRecordActive.load(std::memory_order_acquire) &&
		recordType == 0x0016B90D &&
		actorIdentity == g_NpcSyntheticStageIdentity.load(std::memory_order_relaxed))
	{
		return g_NpcSyntheticStagePayload;
	}
	return g_OriginalStageRecordLookup(recordType, stageId, actorIdentity);
}

void* __fastcall HookGameAllocator(int32_t pool, uint64_t size)
{
	void* allocation = g_OriginalGameAllocator(pool, size);
	if (allocation && g_CaptureNpcAllocation.load(std::memory_order_acquire) &&
		GetCurrentThreadId() == g_NpcSpawnThreadId.load(std::memory_order_relaxed))
	{
		if (size == 0xE830)
			g_CapturedNpcActor.store(reinterpret_cast<uintptr_t>(allocation), std::memory_order_release);
	}
	return allocation;
}

static bool IsReadableCommittedAddress(uintptr_t address)
{
	MEMORY_BASIC_INFORMATION memoryInfo{};
	if (!VirtualQuery(reinterpret_cast<void*>(address), &memoryInfo, sizeof(memoryInfo)) ||
		memoryInfo.State != MEM_COMMIT || (memoryInfo.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
	{
		return false;
	}

	const DWORD protection = memoryInfo.Protect & 0xFF;
	return protection == PAGE_READONLY || protection == PAGE_READWRITE || protection == PAGE_WRITECOPY ||
		protection == PAGE_EXECUTE_READ || protection == PAGE_EXECUTE_READWRITE ||
		protection == PAGE_EXECUTE_WRITECOPY;
}

struct PmcSharedContext
{
	uintptr_t navigationContext;
	uintptr_t controller;
};

static bool ControllerContainsActor(uintptr_t controller, uintptr_t actor)
{
	if (!controller || !actor || !IsReadableCommittedAddress(controller + 0x68))
		return false;

	for (uintptr_t slot = controller + 0x30; slot <= controller + 0x60; slot += 0x10)
	{
		if (*reinterpret_cast<const uintptr_t*>(slot) == actor)
			return true;
	}
	return false;
}

static bool ControllerHasFreeActorSlot(uintptr_t controller)
{
	if (!controller || !IsReadableCommittedAddress(controller + 0x68))
		return false;

	for (uintptr_t slot = controller + 0x30; slot <= controller + 0x60; slot += 0x10)
	{
		if (*reinterpret_cast<const uintptr_t*>(slot) == 0)
			return true;
	}
	return false;
}

static PmcSharedContext FindLoadedPmcSharedContext(uintptr_t excludedActor)
{
	if (!excludedActor || !IsReadableCommittedAddress(excludedActor))
		return {};
	const uintptr_t pmcVtable = *reinterpret_cast<const uintptr_t*>(excludedActor);
	if (!pmcVtable)
		return {};
	const uint8_t firstVtableByte = static_cast<uint8_t>(pmcVtable);
	SYSTEM_INFO systemInfo{};
	GetSystemInfo(&systemInfo);

	uintptr_t queryAddress = reinterpret_cast<uintptr_t>(systemInfo.lpMinimumApplicationAddress);
	const uintptr_t maximumAddress = reinterpret_cast<uintptr_t>(systemInfo.lpMaximumApplicationAddress);
	while (queryAddress < maximumAddress)
	{
		MEMORY_BASIC_INFORMATION memoryInfo{};
		if (!VirtualQuery(reinterpret_cast<void*>(queryAddress), &memoryInfo, sizeof(memoryInfo)))
			break;

		const uintptr_t regionStart = reinterpret_cast<uintptr_t>(memoryInfo.BaseAddress);
		const uintptr_t regionEnd = regionStart + memoryInfo.RegionSize;
		const DWORD protection = memoryInfo.Protect & 0xFF;
		const bool readablePrivateRegion = memoryInfo.State == MEM_COMMIT && memoryInfo.Type == MEM_PRIVATE &&
			!(memoryInfo.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
			(protection == PAGE_READWRITE || protection == PAGE_WRITECOPY ||
				protection == PAGE_EXECUTE_READWRITE || protection == PAGE_EXECUTE_WRITECOPY);

		if (readablePrivateRegion && memoryInfo.RegionSize >= 0xE830)
		{
			const uint8_t* cursor = reinterpret_cast<const uint8_t*>(regionStart);
			const uint8_t* end = reinterpret_cast<const uint8_t*>(regionEnd);
			while (cursor < end)
			{
				const void* match = std::memchr(cursor, firstVtableByte, static_cast<size_t>(end - cursor));
				if (!match)
					break;

				const uintptr_t candidate = reinterpret_cast<uintptr_t>(match);
				cursor = reinterpret_cast<const uint8_t*>(candidate + 1);
				if ((candidate & 7) != 0 || candidate == excludedActor || candidate + 0x4588 > regionEnd ||
					*reinterpret_cast<const uintptr_t*>(candidate) != pmcVtable)
				{
					continue;
				}

				const uintptr_t navigationContext = *reinterpret_cast<const uintptr_t*>(candidate + 0x4578);
				const uintptr_t controller = *reinterpret_cast<const uintptr_t*>(candidate + 0x4580);
				if (*reinterpret_cast<const uintptr_t*>(candidate + 0x42B8) != 0 &&
					*reinterpret_cast<const uintptr_t*>(candidate + 0x42C8) != 0 &&
					navigationContext != 0 && controller != 0 &&
					IsReadableCommittedAddress(navigationContext + 0xB30) &&
					IsReadableCommittedAddress(controller + 0x68) &&
					ControllerHasFreeActorSlot(controller))
				{
					return { navigationContext, controller };
				}
			}
		}

		if (regionEnd <= queryAddress)
			break;
		queryAddress = regionEnd;
	}

	return {};
}

extern "C" void ProcessNpcSpawnQueue()
{
	ProcessPickupNotices();
	if (!g_NpcSpawnRequested.exchange(false, std::memory_order_acq_rel) || !g_Available.npcSpawn)
		return;

	if (!pCoords)
	{
		g_NpcSpawnStatus.store(NpcSpawnStatus::PlayerUnavailable, std::memory_order_release);
		return;
	}

	// Snapshot the player transform before entering GCL. proc661 performs
	// synchronous actor initialization that can re-enter PlayerCoords and replace
	// the global pCoords pointer with another entity before the procedure returns.
	const uintptr_t playerCoordsSnapshot = pCoords;
	const float playerX = *reinterpret_cast<float*>(playerCoordsSnapshot + 0x0);
	const float playerY = *reinterpret_cast<float*>(playerCoordsSnapshot + 0x4);
	const float playerZ = *reinterpret_cast<float*>(playerCoordsSnapshot + 0x8);
	float forwardX = 1.0f;
	float forwardZ = 0.0f;
	if (pitch)
	{
		forwardX = *reinterpret_cast<float*>(pitch + 0x8);
		forwardZ = -*reinterpret_cast<float*>(pitch + 0x0);
	}
	const float spawnX = playerX + (forwardX * g_NpcSpawnDistance);
	const float spawnY = playerY;
	const float spawnZ = playerZ + (forwardZ * g_NpcSpawnDistance);

	const uint32_t programId = g_QueuedNpcProgram.load(std::memory_order_relaxed) & 0x00FFFFFF;
	uint32_t instanceId = g_NpcInstanceCounter.fetch_add(1, std::memory_order_relaxed) & 0x00FFFFFF;
	if (instanceId == 0)
		instanceId = 1;
	// The lower 24 bits are a generated stage-local strcode and the high byte is
	// the indexed-ID slot. Do not reuse [2792D5][1]: Cove Valley already owns it,
	// so AI/registry lookups can resolve the dormant stage actor instead.
	const uint32_t actorIdentity = 0x01000000u | instanceId;

	// Rebuild Cove Valley's complete native PMC command. The actor program alone
	// allocates an object, but omitting these stage options leaves its AI and
	// navigation fields uninitialized.
	std::vector<uint8_t> script;
	std::vector<size_t> commandOffsets;
	if (programId == static_cast<uint32_t>(NpcProgramId::SouthAmericaPMC))
	{
		// Invoke Cove Valley's proc661 exactly as the stage does. Calling the inner
		// [A64BBE] command directly leaves its varbuf/localvar operands without the
		// procedure frame required to build the model and render components.
		//
		// Use the original single-body Cove Valley PMC profile recovered from e8.
		// The later varbuf[0xEC]/[13A8AE] profile (introduced in e10) is the archived
		// build regression boundary for the extra corpse presentation. Keep the
		// generated indexed identity while restoring the earlier model/behavior operands.
		script =
		{
			0x7D, 0x2C, 0x95, 0x02,             // Call proc661; 0x2C-byte payload.
			0x0D, 0x00, 0x00, 0x00, 0x01,       // Generated indexed actor identity.
			0x01, 0x80, 0x3E,                   // 16000
			0x01, 0xE0, 0x2E,                   // 12000
			0x09, 0x30, 0x91, 0x00, 0x00,       // 37168
			0xC4, 0xC1, 0xC1,                   // 3, 0, 0
			0x06, 0x0E, 0x01, 0x46,             // [46010E]
			0x06, 0x37, 0x81, 0x8A,             // [8A8137]
			0xC6,                               // 5
			0x06, 0xF3, 0xA0, 0xE3,             // [E3A0F3]
			0x01, 0x58, 0x1B,                   // 7000
			0xC4,                               // 3
			0x08, 0x66, 0x02,                   // 614
			0xC1, 0xC2,                         // 0, 1
			0x00,                               // End procedure arguments.
			0x00,                               // End standalone script.
		};
		script[5] = static_cast<uint8_t>(actorIdentity);
		script[6] = static_cast<uint8_t>(actorIdentity >> 8);
		script[7] = static_cast<uint8_t>(actorIdentity >> 16);
		script[8] = static_cast<uint8_t>(actorIdentity >> 24);
		commandOffsets.push_back(0);
	}
	else
	{
		g_NpcSpawnStatus.store(NpcSpawnStatus::UnsupportedSpawnProfile, std::memory_order_release);
		return;
	}

	// The stage does not stop at proc661. It immediately binds the new actor's
	// behavior profile, configures its navigation object, and arms that object for
	// the navigation manager's next update. Without the arm command the entry stays
	// at flags=0/route=null and the actor remains dormant until contact wakes it.
	auto appendStrcode = [](std::vector<uint8_t>& output, uint32_t value)
		{
			output.push_back(0x06);
			output.push_back(static_cast<uint8_t>(value));
			output.push_back(static_cast<uint8_t>(value >> 8));
			output.push_back(static_cast<uint8_t>(value >> 16));
		};
	auto indexedIdBytes = [actorIdentity]()
		{
			return std::vector<uint8_t>
			{
				0x0D,
					static_cast<uint8_t>(actorIdentity),
					static_cast<uint8_t>(actorIdentity >> 8),
					static_cast<uint8_t>(actorIdentity >> 16),
					static_cast<uint8_t>(actorIdentity >> 24),
			};
		};
	auto appendParameter = [](std::vector<uint8_t>& output, char letter, uint32_t hash,
		const std::vector<uint8_t>& values)
		{
			const size_t parameterSize = 4 + values.size();
			if (parameterSize < 0x0D)
				output.push_back(static_cast<uint8_t>(0x50 | parameterSize));
			else
			{
				output.push_back(0x5D);
				output.push_back(static_cast<uint8_t>(parameterSize));
			}
			output.push_back(static_cast<uint8_t>(letter));
			output.push_back(static_cast<uint8_t>(hash));
			output.push_back(static_cast<uint8_t>(hash >> 8));
			output.push_back(static_cast<uint8_t>(hash >> 16));
			output.insert(output.end(), values.begin(), values.end());
		};
	auto beginDirectCommand = [&script, &appendStrcode](uint32_t commandId)
		{
			const size_t commandOffset = script.size();
			script.insert(script.end(), { 0x6D, 0x00, 0xC9, 0x2B, 0x08, 0x04 });
			appendStrcode(script, commandId);
			return commandOffset;
		};
	auto finishDirectCommand = [&script](size_t commandOffset, size_t expectedPayloadSize)
		{
			script.push_back(0x00);
			const size_t payloadSize = script.size() - commandOffset - 2;
			if (payloadSize != expectedPayloadSize || payloadSize > 0xFF)
				return false;
			script[commandOffset + 1] = static_cast<uint8_t>(payloadSize);
			return true;
		};

	const std::vector<uint8_t> actorIdOperand = indexedIdBytes();
	size_t commandOffset = beginDirectCommand(0x5D8043);
	commandOffsets.push_back(commandOffset);
	appendParameter(script, 'n', 0x389205, actorIdOperand);
	appendParameter(script, 'p', 0x5459FB, { 0x0D, 0xDD, 0x57, 0x8A, 0x01 });
	if (!finishDirectCommand(commandOffset, 0x1D))
	{
		g_NpcSpawnStatus.store(NpcSpawnStatus::UnsupportedSpawnProfile, std::memory_order_release);
		return;
	}

	commandOffset = beginDirectCommand(0x0FAB73);
	commandOffsets.push_back(commandOffset);
	appendParameter(script, 'e', 0x88A21F, actorIdOperand);
	appendParameter(script, 't', 0x55F950, { 0x06, 0x34, 0x90, 0xE3 });
	appendParameter(script, 's', 0xE7B32A, { 0x01, 0x58, 0x1B });
	appendParameter(script, 'u', 0x373B97, { 0x01, 0x40, 0x1F });
	if (!finishDirectCommand(commandOffset, 0x2C))
	{
		g_NpcSpawnStatus.store(NpcSpawnStatus::UnsupportedSpawnProfile, std::memory_order_release);
		return;
	}

	// 0x8CA46C -> FUN_140E8D450 -> FUN_140E8AF80. This is the native enable/arm
	// path: it sets navigation-entry bit 0 and seeds the entry from actor +0x47F0.
	// 0x91A758 calls FUN_140E8AEF0 instead, which clears that bit; invoking it here
	// cancels activation before the navigation manager can select a route.
	commandOffset = beginDirectCommand(0x8CA46C);
	commandOffsets.push_back(commandOffset);
	appendParameter(script, 'e', 0x88A21F, actorIdOperand);
	if (!finishDirectCommand(commandOffset, 0x13))
	{
		g_NpcSpawnStatus.store(NpcSpawnStatus::UnsupportedSpawnProfile, std::memory_order_release);
		return;
	}

#if 0 // Legacy direct-command reconstruction retained temporarily for RE comparison.
	if (programId == static_cast<uint32_t>(NpcProgramId::SouthAmericaPMC))
	{
		auto appendStrcode = [](std::vector<uint8_t>& output, uint32_t value)
			{
				output.push_back(0x06);
				output.push_back(static_cast<uint8_t>(value));
				output.push_back(static_cast<uint8_t>(value >> 8));
				output.push_back(static_cast<uint8_t>(value >> 16));
			};
		auto appendParameter = [](std::vector<uint8_t>& output, char letter, uint32_t hash,
			std::initializer_list<uint8_t> values)
			{
				const size_t parameterSize = 4 + values.size();
				if (parameterSize < 0x0D)
					output.push_back(static_cast<uint8_t>(0x50 | parameterSize));
				else
				{
					output.push_back(0x5D);
					output.push_back(static_cast<uint8_t>(parameterSize));
				}
				output.push_back(static_cast<uint8_t>(letter));
				output.push_back(static_cast<uint8_t>(hash));
				output.push_back(static_cast<uint8_t>(hash >> 8));
				output.push_back(static_cast<uint8_t>(hash >> 16));
				output.insert(output.end(), values.begin(), values.end());
			};
		auto appendDynamicParameter = [](std::vector<uint8_t>& output, char letter, uint32_t hash,
			const std::vector<uint8_t>& values)
			{
				const size_t parameterSize = 4 + values.size();
				if (parameterSize < 0x0D)
					output.push_back(static_cast<uint8_t>(0x50 | parameterSize));
				else
				{
					output.push_back(0x5D);
					output.push_back(static_cast<uint8_t>(parameterSize));
				}
				output.push_back(static_cast<uint8_t>(letter));
				output.push_back(static_cast<uint8_t>(hash));
				output.push_back(static_cast<uint8_t>(hash >> 8));
				output.push_back(static_cast<uint8_t>(hash >> 16));
				output.insert(output.end(), values.begin(), values.end());
			};
		auto beginDirectCommand = [&script, &appendStrcode](uint32_t commandId)
			{
				const size_t sizeIndex = script.size() + 1;
				script.insert(script.end(), { 0x6D, 0x00, 0xC9, 0x2B, 0x08, 0x04 });
				appendStrcode(script, commandId);
				return sizeIndex;
			};
		auto endDirectCommand = [&script](size_t sizeIndex, size_t expectedSize)
			{
				script.push_back(0x00);
				const size_t payloadSize = script.size() - (sizeIndex + 1);
				if (payloadSize != expectedSize || payloadSize > 0xFF)
					return false;
				script[sizeIndex] = static_cast<uint8_t>(payloadSize);
				return true;
			};
		auto strcodeBytes = [&appendStrcode](uint32_t value)
			{
				std::vector<uint8_t> bytes;
				appendStrcode(bytes, value);
				return bytes;
			};

		// 0x6D uses the following byte as the command payload length.
		script = { 0x6D, 0x00, 0xC9, 0x2B, 0x08, 0x08 };
		commandOffsets.push_back(0);
		appendStrcode(script, programId);
		appendStrcode(script, instanceId);

		appendParameter(script, 'e', 0x01A385, { 0x19, 0x00, 0x02, 0xC0 });
		appendParameter(script, 'h', 0x35A092, { 0x19, 0x00, 0x02, 0xC4 });
		appendParameter(script, 'h', 0x4AA5A3, { 0x19, 0x00, 0x02, 0xC8 });
		appendParameter(script, 'n', 0x38CAC5, { 0x19, 0x00, 0x02, 0xCC });
		appendParameter(script, 'e', 0x01A385, { 0x19, 0x00, 0x02, 0xD0 });
		appendParameter(script, 'h', 0x35A092, { 0x19, 0x00, 0x02, 0xD4 });
		appendParameter(script, 'l', 0x37B125, { 0x19, 0x00, 0x03, 0x0C, 0x19, 0x00, 0x03, 0x10 });
		appendParameter(script, 's', 0x67A117, { 0x19, 0x00, 0x03, 0x14 });
		appendParameter(script, 'i', 0x365D0D,
			{ 0x08, 0xAC, 0x01, 0x02, 0x64, 0x08, 0xAD, 0x01, 0x02, 0x64,
			  0x08, 0xAE, 0x01, 0x02, 0x64, 0x08, 0xAF, 0x01, 0x02, 0x64 });
		appendParameter(script, 'n', 0x613FEB, { 0x09, 0x40, 0x9C, 0x00, 0x00 });
		appendParameter(script, 'n', 0x292D5E, { 0x01, 0x70, 0x17 });
		appendParameter(script, 'v', 0x9930CC, { 0xC2 });
		appendParameter(script, 'w', 0x824F42, { 0x09, 0x30, 0x91, 0x00, 0x00 });
		appendParameter(script, 'e', 0x8A6196, { 0xC4 });
		appendParameter(script, 'e', 0x2F36B5, { 0xC1 });
		appendParameter(script, 'm', 0x3E2C91, { 0xC1 });
		appendParameter(script, 'e', 0x838B49, { 0xC2 });
		appendParameter(script, 'r', 0x5962EC, { 0x06, 0x11, 0xC9, 0xA5, 0x11, 0x10, 0x00, 0xDE });
		appendParameter(script, 'h', 0x2DEE13, { 0x19, 0x00, 0x03, 0x3F });
		appendParameter(script, 'n', 0xED26DF, { 0x19, 0x00, 0x03, 0x44 });
		appendParameter(script, 'g', 0xAC12AA, { 0x06, 0x34, 0x90, 0xE3, 0x01, 0x58, 0x1B });
		appendParameter(script, 'p', 0x39D643, { 0xC4, 0x08, 0x9E, 0x02 });

		script.push_back(0x00); // End of command parameters.
		const size_t commandPayloadSize = script.size() - 2;
		// The reconstructed native command must remain exactly 0xE1 bytes.
		if (commandPayloadSize != 0xE1)
		{
			g_NpcSpawnStatus.store(NpcSpawnStatus::UnsupportedSpawnProfile, std::memory_order_release);
			return;
		}
		script[1] = static_cast<uint8_t>(commandPayloadSize);

		// proc661 continues with these commands after actor construction. They bind
		// the actor to the stage systems, configure its behavior, and activate it.
		size_t commandSizeIndex = beginDirectCommand(0x5D8043);
		commandOffsets.push_back(commandSizeIndex - 1);
		appendDynamicParameter(script, 'n', 0x389205, strcodeBytes(instanceId));
		appendParameter(script, 'p', 0x5459FB, { 0x0D, 0xDD, 0x57, 0x8A, 0x01 });
		if (!endDirectCommand(commandSizeIndex, 0x1C))
		{
			g_NpcSpawnStatus.store(NpcSpawnStatus::UnsupportedSpawnProfile, std::memory_order_release);
			return;
		}

		commandSizeIndex = beginDirectCommand(0x0FAB73);
		commandOffsets.push_back(commandSizeIndex - 1);
		appendDynamicParameter(script, 'e', 0x88A21F, strcodeBytes(instanceId));
		appendParameter(script, 't', 0x55F950, { 0x06, 0x34, 0x90, 0xE3 });
		appendParameter(script, 's', 0xE7B32A, { 0x01, 0x58, 0x1B });
		appendParameter(script, 'u', 0x373B97, { 0x01, 0x40, 0x1F });
		if (!endDirectCommand(commandSizeIndex, 0x2B))
		{
			g_NpcSpawnStatus.store(NpcSpawnStatus::UnsupportedSpawnProfile, std::memory_order_release);
			return;
		}

		for (int activation = 0; activation < 2; ++activation)
		{
			commandSizeIndex = beginDirectCommand(0x91A758);
			commandOffsets.push_back(commandSizeIndex - 1);
			appendDynamicParameter(script, 'e', 0x88A21F, strcodeBytes(instanceId));
			if (!endDirectCommand(commandSizeIndex, 0x12))
			{
				g_NpcSpawnStatus.store(NpcSpawnStatus::UnsupportedSpawnProfile, std::memory_order_release);
				return;
			}
		}

		script.push_back(0x00); // End of standalone script.
	}
	else
	{
		g_NpcSpawnStatus.store(NpcSpawnStatus::UnsupportedSpawnProfile, std::memory_order_release);
		return;
	}
#endif
	// FUN_140B4BB90 (PMC vtable +0x368) obtains its activation payload through
	// FUN_140BBB9D0(recordType, stageId, actorIdentity). Return a private payload
	// only for this generated identity instead of rewriting a real Cove Valley
	// record and synchronously waking that record's dormant owner.
	const uintptr_t stageRoot = *reinterpret_cast<uintptr_t*>(playerStateSlot);
	const uintptr_t templateRecord = stageRoot ? stageRoot + 0xBA4 : 0;
	if (!stageRoot || !IsReadableCommittedAddress(templateRecord + 0x37) ||
		*reinterpret_cast<const uint32_t*>(templateRecord) != 0x0016B90D)
	{
		g_NpcSpawnStatus.store(NpcSpawnStatus::UnsupportedSpawnProfile, std::memory_order_release);
		return;
	}
	std::memcpy(g_NpcSyntheticStagePayload,
		reinterpret_cast<const void*>(templateRecord + 0x14), sizeof(g_NpcSyntheticStagePayload));
	*reinterpret_cast<float*>(g_NpcSyntheticStagePayload + 0x04) = spawnX;
	*reinterpret_cast<float*>(g_NpcSyntheticStagePayload + 0x08) = spawnY;
	*reinterpret_cast<float*>(g_NpcSyntheticStagePayload + 0x0C) = spawnZ;
	// Activation state 5 is the stage "spawn dead" path: FUN_140B4BB90 calls
	// FUN_140B851C0 (current HP = 0) and the PMC +0x258 corpse constructor.
	// State 3 uses the common live transform/activation path without either death
	// operation or state 6's additional 0x20000000 stage-entry presentation bit.
	g_NpcSyntheticStagePayload[0x18] = 3;
	g_NpcSyntheticStagePayload[0x19] = 2;
	g_NpcSyntheticStagePayload[0x1A] = 1;
	g_NpcSyntheticStageIdentity.store(actorIdentity, std::memory_order_relaxed);
	g_NpcSyntheticStageRecordActive.store(true, std::memory_order_release);

	g_CapturedNpcActor.store(0, std::memory_order_relaxed);
	g_NpcSpawnThreadId.store(GetCurrentThreadId(), std::memory_order_relaxed);
	g_CaptureNpcAllocation.store(true, std::memory_order_release);

	auto runGclScript = reinterpret_cast<RunGclScript>(runGclScriptAddress);
	// The standalone entry point executes one top-level command per invocation;
	// a command's trailing zero terminates that invocation.
	for (size_t commandIndex = 0; commandIndex < commandOffsets.size(); ++commandIndex)
	{
		runGclScript(script.data() + commandOffsets[commandIndex], nullptr, 0);
	}

	g_NpcSyntheticStageRecordActive.store(false, std::memory_order_release);
	g_CaptureNpcAllocation.store(false, std::memory_order_release);
	g_NpcSpawnThreadId.store(0, std::memory_order_relaxed);

	const uintptr_t actor = g_CapturedNpcActor.load(std::memory_order_acquire);
	if (!actor)
	{
		g_NpcSpawnStatus.store(NpcSpawnStatus::ActorCaptureFailed, std::memory_order_release);
		return;
	}

	uintptr_t& navigationContext = *reinterpret_cast<uintptr_t*>(actor + 0x4578);
	uintptr_t& controller = *reinterpret_cast<uintptr_t*>(actor + 0x4580);
	if (!ControllerContainsActor(controller, actor))
	{
		const PmcSharedContext sharedContext = FindLoadedPmcSharedContext(actor);
		if (sharedContext.controller != 0)
		{
			// FUN_140B1E240 registers the actor with the active controller. The broader
			// FUN_140B526C0 world wrapper cannot be replayed here: it expects an entity
			// handle established earlier in native construction and virtual-calls it.
			using RegisterActorWithController = void(__fastcall*)(void* controller, void* actor);
			auto registerActor = reinterpret_cast<RegisterActorWithController>(registerActorAddress);
			registerActor(reinterpret_cast<void*>(sharedContext.controller), reinterpret_cast<void*>(actor));
		}
	}

	if (navigationContext == 0 || controller == 0 || !ControllerContainsActor(controller, actor))
	{
		using DestroyActor = void(__fastcall*)(void* actor, int releaseMemory);
		const uintptr_t vtable = *reinterpret_cast<uintptr_t*>(actor);
		if (vtable)
		{
			auto destroyActor = *reinterpret_cast<DestroyActor*>(vtable);
			if (destroyActor)
				destroyActor(reinterpret_cast<void*>(actor), 1);
		}
		g_NpcSpawnStatus.store(NpcSpawnStatus::ActorInitializationFailed, std::memory_order_release);
		return;
	}

	float* actorPosition = reinterpret_cast<float*>(actor + 0x210);
	actorPosition[0] = spawnX;
	actorPosition[1] = spawnY;
	actorPosition[2] = spawnZ;

	// Restore all three vital systems through the game's native routine. Besides
	// copying each maximum to its current value, FUN_140B84040 synchronizes the
	// linked combat state/callbacks that raw field writes miss. AI wake-up is kept
	// separate while its first-contact transition is traced dynamically.
	const uintptr_t combatContext = *reinterpret_cast<const uintptr_t*>(actor + 0x42B0);
	if (!combatContext || !IsReadableCommittedAddress(combatContext + 0x358))
	{
		g_NpcSpawnStatus.store(NpcSpawnStatus::ActorInitializationFailed, std::memory_order_release);
		return;
	}
	using RestoreActorVitals = void(__fastcall*)(void* combatContext);
	auto restoreActorVitals = reinterpret_cast<RestoreActorVitals>(restoreActorVitalsAddress);
	restoreActorVitals(reinterpret_cast<void*>(combatContext));

	// Do not replay the stage actor-presentation/behavior phases here. Dynamic
	// testing proved that FUN_140B4A7F0/FUN_140B4AE40 require transient stage
	// construction state that no longer exists after proc661 returns; calling
	// them from this post-spawn path can dereference stale action data and crash.
	// Perception activation is handled separately after its event-registration
	// path has been recovered and validated.
	g_NpcSpawnStatus.store(NpcSpawnStatus::Success, std::memory_order_release);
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

constexpr int GoldCamoMenuID = -1; // Saved-data bonus flag, not an inventory item.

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
			{"GOLDCAMO", GoldCamoMenuID, false},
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

using _Queue_Pickup_Message = void(__fastcall*)(const PickupNotice* notice);
using _Play_Pickup_Sound = void(__fastcall*)(const float* position, int soundId, float volume, int variation);
_Queue_Pickup_Message Queue_Pickup_Message{};
_Play_Pickup_Sound Play_Pickup_Sound{};

void QueuePickupNotice(uint32_t category, uint32_t id, uint32_t quantity)
{
	if (!Queue_Pickup_Message || !Play_Pickup_Sound || !g_Available.playerCoords)
		return;
	PickupNotice notice{};
	notice.category = category;
	notice.id = id;
	notice.quantity = quantity;

	std::lock_guard<std::mutex> lock(pickupNoticeMutex);
	pendingPickupNotices.push_back(notice);
	pickupNoticePending.store(true, std::memory_order_release);
}

void ProcessPickupNotices()
{
	if (!pickupNoticePending.exchange(false, std::memory_order_acq_rel))
		return;

	std::vector<PickupNotice> notices;
	{
		std::lock_guard<std::mutex> lock(pickupNoticeMutex);
		notices.swap(pendingPickupNotices);
	}

	if (!Queue_Pickup_Message || !Play_Pickup_Sound || !pCoords)
		return;

	const float position[4] = {
		*reinterpret_cast<const float*>(pCoords),
		*reinterpret_cast<const float*>(pCoords + 4),
		*reinterpret_cast<const float*>(pCoords + 8),
		1.0f
	};
	if (!std::isfinite(position[0]) || !std::isfinite(position[1]) || !std::isfinite(position[2]))
		return;

	for (const PickupNotice& notice : notices)
	{
		Queue_Pickup_Message(&notice);
		Play_Pickup_Sound(position, 99, 1.0f, 0);
	}
}

constexpr uintptr_t ItemDiscoveredBitsOffset = 0xB00;

bool Is_Weapon_In_Inventory(int weaponID)
{
	if (weaponID < 0 || weaponID > 0x5E)
		return false;

	uintptr_t baseArray = weaponArrayBase;
	uintptr_t weaponStruct = baseArray + (static_cast<uintptr_t>(weaponID) * 0x50);
	const uint16_t state = *reinterpret_cast<uint16_t*>(weaponStruct + 0x2A);
	return state != WeaponState::Unacquire_Weapon && state != 0xFFFF;
}

void Mark_Item_Discovered(int itemID)
{
	if (itemID < 0 || itemID > 0x60)
		return;

	uintptr_t inventoryState = *reinterpret_cast<uintptr_t*>(playerStateSlot);
	if (inventoryState == 0)
		return;

	auto bitset = reinterpret_cast<uint32_t*>(inventoryState + ItemDiscoveredBitsOffset);
	bitset[itemID >> 5] |= 1u << (itemID & 31);
}

void Force_Weapon_State(int weaponID, uint16_t newState)
{
	if (weaponID < 0 || weaponID > 0x5E) return;

	uintptr_t baseArray = weaponArrayBase;
	uintptr_t weaponStruct = baseArray + (static_cast<uintptr_t>(weaponID) * 0x50);

	*reinterpret_cast<uint16_t*>(weaponStruct + 0x2A) = newState;
}

void Give_Weapon(int weaponID, WORD weapon_state, bool showFirstAcquisitionNotification = false)
{
	if (!g_Available.inventory || weaponID < 0 || weaponID > 0x5E)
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

bool Is_One_Time_Item_Category(size_t categoryIdx)
{
	if (categoryIdx >= g_AllCategories.size())
		return false;

	const auto& name = g_AllCategories[categoryIdx].categoryName;
	return name == "FaceCamos" || name == "Disguises" || name == "iPod Songs" ||
		name == "Dolls" || name == "Command Vests" || name == "Special Equipment";
}

void Set_Bullet_Quantity(int ammoID, uint16_t newQuantity)
{
	if (ammoID < 0 || ammoID > 0x43) return;

	uintptr_t baseArray = ammoArrayBase;
	uintptr_t ammoAddress = baseArray + (static_cast<uintptr_t>(ammoID) * 0x18);

	*reinterpret_cast<uint16_t*>(ammoAddress + 0x10) = newQuantity;
}

void Give_Bullet(int ammoID, int ammo_amount, float ammo_grade_modifier = 1.0f)
{
	if (!g_Available.inventory)
		return;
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

	uintptr_t baseArray = itemArrayBase;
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

	uintptr_t baseArray = itemArrayBase;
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
	if (!g_Available.inventory || itemID < 0 || itemID > 0x62)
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

void Unlock_GoldCamo()
{
	if (goldCamoFlag)
		*reinterpret_cast<uint8_t*>(goldCamoFlag) = 1;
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
				if (entry.id == GoldCamoMenuID)
				{
					Unlock_GoldCamo();
					continue;
				}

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

using TargetFpsFunction = int(__fastcall*)();
TargetFpsFunction originalTargetFps{};
using DemoUpdateFunction = void(__fastcall*)(uint8_t*);
DemoUpdateFunction originalDemoUpdate{};
const volatile int32_t* nativeSceneTick{};
using SceneMessagePollFunction = int32_t(__fastcall*)(uint32_t, uint8_t**);
SceneMessagePollFunction originalSceneMessagePoll{};

struct SceneMessageBuffer
{
	uint8_t* scene{};
	uint32_t key{};
	size_t count{};
	std::array<int32_t, 16> codes{};
	std::array<int32_t, 16> payloads{};
	std::array<uint8_t, 16 * 0x18> records{};
};

thread_local SceneMessageBuffer pendingSceneMessages;
thread_local uint8_t* pollingScene{};
thread_local bool deferSceneMessages{};

int32_t __fastcall HookSceneMessagePoll(uint32_t key, uint8_t** messages)
{
	int32_t count = originalSceneMessagePoll(key, messages);
	if (!pollingScene || !messages || key != *reinterpret_cast<const uint32_t*>(pollingScene + 0x44530))
		return count;
	auto& pending = pendingSceneMessages;
	if (pending.count && (pending.scene != pollingScene || pending.key != key))
		pending.count = 0;
	if (deferSceneMessages)
	{
		if (count > 0 && *messages)
		{
			pending.scene = pollingScene;
			pending.key = key;
			for (int32_t i = 0; i < count && pending.count < pending.codes.size(); ++i)
			{
				int32_t* payload{};
				std::memcpy(&payload, *messages + static_cast<size_t>(i) * 0x18 + 8, sizeof(payload));
				if (payload)
					pending.codes[pending.count++] = *payload;
			}
		}
		*messages = nullptr;
		return 0;
	}
	if (!pending.count)
		return count;
	const size_t nativeCount = count > 0 ? static_cast<size_t>(count) : 0;
	if ((nativeCount && !*messages) || nativeCount + pending.count > pending.codes.size())
		return count;
	if (nativeCount)
		std::memcpy(pending.records.data(), *messages, nativeCount * 0x18);
	for (size_t i = 0; i < pending.count; ++i)
	{
		const size_t index = nativeCount + i;
		pending.payloads[index] = pending.codes[i];
		int32_t* payload = &pending.payloads[index];
		std::memcpy(pending.records.data() + index * 0x18 + 8, &payload, sizeof(payload));
	}
	count = static_cast<int32_t>(nativeCount + pending.count);
	*messages = pending.records.data();
	pending.count = 0;
	return count;
}

void __fastcall HookDemoUpdate(uint8_t* demo)
{
	const int target = fpsTargetOverride.load(std::memory_order_relaxed);
	if (!demo || (target != 0 && target <= 60) || target < 0 || !nativeSceneTick)
	{
		originalDemoUpdate(demo);
		return;
	}
	const bool reset = *reinterpret_cast<const int32_t*>(demo + 0x44590) != 0;
	if (reset)
		pendingSceneMessages.count = 0;
	const bool update = reset || *nativeSceneTick != 0;
	const bool pauseMaintenance = !update && *reinterpret_cast<const int32_t*>(demo + 0x445A0) != 0;
	const uint32_t key = *reinterpret_cast<const uint32_t*>(demo + 0x44530);
	if (!update && !pauseMaintenance)
	{
		if (key && originalSceneMessagePoll)
		{
			uint8_t* unused{};
			pollingScene = demo;
			deferSceneMessages = true;
			HookSceneMessagePoll(key, &unused);
			deferSceneMessages = false;
			pollingScene = nullptr;
		}
		return;
	}
	int32_t* countdown = reinterpret_cast<int32_t*>(demo + 0x445D4);
	const int32_t savedCountdown = pauseMaintenance ? *countdown : 0;
	if (pauseMaintenance)
		*countdown = 0;
	pollingScene = demo;
	deferSceneMessages = pauseMaintenance;
	originalDemoUpdate(demo);
	deferSceneMessages = false;
	pollingScene = nullptr;
	if (pauseMaintenance)
		*countdown = savedCountdown;
}

int __fastcall HookTargetFps()
{
	const int target = fpsTargetOverride.load(std::memory_order_relaxed);
	return target < 0 ? originalTargetFps() : (target == 0 ? 1000 : target);
}

void UpdateCustomFpsLimit()
{
	static LARGE_INTEGER frequency{};
	if (frequency.QuadPart == 0 && !QueryPerformanceFrequency(&frequency))
		return;

	LARGE_INTEGER now{};
	QueryPerformanceCounter(&now);

	if (!mgsFpsUnlockLoaded && customFpsEnabled && committedFpsLimit > 0)
	{
		const LONGLONG frameTicks = frequency.QuadPart / committedFpsLimit;
		if (lastFpsPacedCounter != 0 && frameTicks > 0)
		{
			const LONGLONG deadline = lastFpsPacedCounter + frameTicks;
			while (now.QuadPart < deadline)
			{
				if (deadline - now.QuadPart > frequency.QuadPart / 500)
					Sleep(1);
				else
					SwitchToThread();
				QueryPerformanceCounter(&now);
			}
		}
		lastFpsPacedCounter = now.QuadPart;
	}
	else
	{
		lastFpsPacedCounter = 0;
	}

	if (fpsSampleStartCounter == 0)
	{
		fpsSampleStartCounter = now.QuadPart;
		fpsSampleFrameCount = 0;
	}
	else if (now.QuadPart > fpsSampleStartCounter)
	{
		++fpsSampleFrameCount;
		const double elapsedSeconds = static_cast<double>(now.QuadPart - fpsSampleStartCounter) /
			static_cast<double>(frequency.QuadPart);
		if (elapsedSeconds >= 0.5)
		{
			measuredGameFps = static_cast<float>(fpsSampleFrameCount / elapsedSeconds);
			fpsSampleStartCounter = now.QuadPart;
			fpsSampleFrameCount = 0;
		}
	}
}

void deactivate_All()
{
	ClearPickupNotices();
	customFpsEnabled = false;
	fpsTargetOverride.store(-1, std::memory_order_relaxed);
	lastFpsPacedCounter = 0;
	invulnerable_Flag = false;
	//ohk_Flag = false;
	oht_Flag = false;
	KillAllEnemies_Flag = false;
	SleepAllEnemies_Flag = false;
	infiniteHP_Flag = false;
	NoReload_Flag = false;
	infiniteAmmo_Flag = false;
	InfiniteSuppressors_Flag = false;
	stealthCamo_Flag = false;
	Stealth_Overdrive_Flag = false;
	Stealth_Ghost_Flag = false;
	NoAlerts_Flag = false;
	speed1_Flag = false;
	playerFly_Flag = false;
	items_Flag = false;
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

	SetSilentFootsteps(false);
	SetInfiniteItems(false);
}

// Hook into rendering process of DirectX | Retrieve function pointer to 'present' function which is used for DirectX apps
typedef long(__stdcall* present)(IDXGISwapChain*, UINT, UINT);
present p_present;
present p_present_target;
bool get_present_pointer()
{
	// Resolve each site uniquely before touching the game's code.
	// Hook signatures.
	constexpr auto noReloadSig = "66 89 4B 30 45 85 D2 0F 8E ?? ?? ?? ?? 48 8B 05 ?? ?? ?? ?? 45 33 C9";
	constexpr auto ammoSig = "66 41 89 80 A0 00 00 00 40 84 73 2C 0F 84 ?? ?? ?? ??";
	constexpr auto camoFlagsSig = "21 02 45 8B 01 44 89 44 24 10 45 85 C0 75 ?? 33 C0 C3";
	constexpr auto overdriveSig = "40 53 48 83 EC 20 48 8B D9 E8 ?? ?? ?? ?? 84 C0 0F 84 ?? ?? ?? ?? 48 8B 05 ?? ?? ?? ??";
	constexpr auto invulnerableSig = "48 8B C4 55 53 56 57 48 8D 68 A1 48 81 EC D8 00 00 00";
	constexpr auto healthSig = "66 41 89 89 ?? ?? ?? ?? F6 87 04 02 00 00 04 75 ?? 48 8B 07";
	constexpr auto enemyStateSig = "8B 87 24 03 00 00 F7 D8 48 63 C8 48 C1 F9 3F 48 83 C1 01 74 ?? 83 4F 68 10";
	constexpr auto throwableAmmoSig = "48 85 C9 66 41 0F 45 80 A0 00 00 00 66 41 89 80 A0 00 00 00";
	constexpr auto suppressorsSig = "66 FF 48 30 48 8D 14 49 66 FF 8C D7 A0 00 00 00";
	constexpr auto ghostSig = "40 55 56 57 41 56 48 83 EC 68 45 33 F6";
	constexpr auto noAlertsSig = "48 89 4C 24 08 53 48 81 EC 90 00 00 00";
	constexpr auto viewAnglesSig = "4C 8D 46 40 48 8B D6 49 8B C8 E8 ?? ?? ?? ?? 4C 8D 8E 00 01 00 00";
	constexpr auto playerCoordsSig = "F3 0F 11 53 18 48 8B 93 98 01 00 00 48 85 D2";
	constexpr auto octopusRavenSig = "48 C1 F9 3F 23 C8 03 CA 41 89 88 1C 03 00 00";
	constexpr auto wolfSig = "23 C1 48 8B CF 89 83 1C 03 00 00 8D 42 01 89 83 28 04 00 00 E8 ?? ?? ?? ?? 84 C0";
	constexpr auto vampSig = "48 C1 F9 3F 23 C8 89 8B 24 03 00 00 8B D1";
	constexpr auto gekkoSig = "66 89 97 40 03 00 00 0F B7 87 42 03 00 00";
	constexpr auto beautySig = "89 85 1C 03 00 00 01 9F ?? ?? ?? ?? 8B 95 1C 03 00 00";
	constexpr auto enemyPsycheSig = "8B 83 24 03 00 00 F7 D8 48 63 C8 48 C1 F9 3F 48 83 C1 01 0F 85 ?? ?? ?? ?? 8B 83 1C 03 00 00 F7 D8 48 63 C8 48 C1 F9 3F 48 83 C1 01 0F 85 ?? ?? ?? ?? 0F BF 93 C0 00 00 00 41 BE 10 27 00 00";

	// Supporting lookups and code patches.
	constexpr auto targetFpsSig = "40 55 48 8B EC 48 83 EC 50 8B 05 ?? ?? ?? ?? 83 F8 FF 0F 85 ?? ?? ?? ?? E8 ?? ?? ?? ?? 3D 80 00 00 00";
	constexpr auto demoUpdateSig = "48 89 5C 24 20 55 56 57 41 54 41 57 48 83 EC 40 48 8B 1D ?? ?? ?? ?? 48 8D A9 90 00 00 00 33 F6";
	constexpr auto sceneMessagePollSig = "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 41 54 41 55 41 56 41 57 48 83 EC 20 4C 8B E2 8B F1 E8 ?? ?? ?? ?? 85 C0";
	// Previous function's tail, then two adjacent byte-flag getters; gold camo is the second.
	// The Nov 2026 patch dropped the `ret 0` stub that used to follow it, so don't anchor past it.
	constexpr auto goldCamoSig = "5B C3 CC 0F B6 05 ?? ?? ?? ?? C3 CC CC CC CC CC CC CC CC 0F B6 05 ?? ?? ?? ?? C3";
	constexpr size_t goldCamoGetterOffset = 0x13;
	constexpr auto footstepsSig = "32 C0 48 83 C4 20 5B C3 E8 ?? ?? ?? ?? 84 C0 74 ?? B0 01";
	constexpr auto infiniteItemsSig = "0F B7 48 14 66 85 C9 7F 03 33 C0 C3 66 2B CA 66 89 48 14";
	constexpr auto acquireWeaponSig = "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 30 48 63 F9 8B F2 0F 29 74 24 20 0F 28 F2 83 FF 5E";
	constexpr auto discoverWeaponSig = "40 53 48 83 EC 20 8B D9 E8 ?? ?? ?? ?? 44 8B C8 83 FB 60 7F ?? 8B C3 99 83 E2 1F";
	constexpr auto acquisitionNoticeSig = "48 83 3D ?? ?? ?? ?? 00 74 ?? 83 3D ?? ?? ?? ?? 00 75 ?? 45 33 C0 C7 05 ?? ?? ?? ?? 01 00 00 00";
	constexpr auto pickupMessageSig = "8B 05 ?? ?? ?? ?? 48 8B D1 85 C0 79 04 33 C0 EB 10 FF C0 25 1F 00 00 80";
	constexpr auto pickupSoundSig = "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 40 8B 05 ?? ?? ?? ?? 41 8B F9 0B 05 ?? ?? ?? ??";
	constexpr auto acquireBulletSig = "48 89 5C 24 08 57 48 83 EC 30 4C 63 D1 33 DB 0F 29 74 24 20 0F 28 F2 8B FA 41 83 FA 43";
	constexpr auto acquireItemSig = "48 89 5C 24 08 48 89 74 24 10 48 89 7C 24 18 41 56 48 83 EC 20 48 63 D9";
	constexpr auto runGclScriptSig = "48 89 5C 24 08 57 48 83 EC 20 48 8B C2 48 8B D9 48 8B C8 41 8B D0";
	constexpr auto registerActorSig = "40 53 56 41 54 48 83 EC 20 48 89 7C 24 48 48 8D 41 28 48 8B DA";
	constexpr auto restoreActorVitalsSig = "40 53 48 83 EC 20 8B 81 18 03 00 00 48 8B D9 8B 91 20 03 00 00";
	const uintptr_t noReloadSite = TRAINER_LOG_BOOL("Signature lookup noReloadSig", FindAob(noReloadSig));
	TrainerLog::Write("Lookup noReloadSite: %s", noReloadSite ? "found" : "missing/ambiguous");
	const uintptr_t ammoSite = TRAINER_LOG_BOOL("Signature lookup ammoSig", FindAob(ammoSig));
	TrainerLog::Write("Lookup ammoSite: %s", ammoSite ? "found" : "missing/ambiguous");
	const uintptr_t overdriveSite = TRAINER_LOG_BOOL("Signature lookup overdriveSig", FindAob(overdriveSig));
	TrainerLog::Write("Lookup overdriveSite: %s", overdriveSite ? "found" : "missing/ambiguous");
	const uintptr_t healthSite = TRAINER_LOG_BOOL("Signature lookup healthSig", FindAob(healthSig));
	TrainerLog::Write("Lookup healthSite: %s", healthSite ? "found" : "missing/ambiguous");
	const uintptr_t beautySite = TRAINER_LOG_BOOL("Signature lookup beautySig", FindAob(beautySig));
	TrainerLog::Write("Lookup beautySite: %s", beautySite ? "found" : "missing/ambiguous");
	const uintptr_t goldCamoMatch = TRAINER_LOG_BOOL("Signature lookup goldCamoSig", FindAob(goldCamoSig));
	uintptr_t goldCamoGetter = 0;
	// The two getters read neighbouring bytes; reject a match where they don't.
	if (goldCamoMatch &&
		ReassembleRelativeTarget(goldCamoMatch + goldCamoGetterOffset, 3, 7) ==
		ReassembleRelativeTarget(goldCamoMatch + goldCamoGetterOffset - 0x10, 3, 7) + 1)
		goldCamoGetter = goldCamoMatch + goldCamoGetterOffset;
	TrainerLog::Write("Lookup goldCamoGetter: %s", goldCamoGetter ? "found" : "missing/ambiguous");

	// Every value an asm detour reads comes from that detour's own signature, so a
	// missing signature only takes out its own cheat (its hook below fails too).
	goldCamoFlag = goldCamoGetter ? ReassembleRelativeTarget(goldCamoGetter, 3, 7) : 0;
	g_Available.goldCamo = goldCamoFlag != 0;
	int32_t displacement{};
	if (healthSite)
	{
		std::memcpy(&displacement, reinterpret_cast<const void*>(healthSite + 4), sizeof(displacement));
		playerHealthOffset = displacement;
	}
	if (beautySite)
	{
		std::memcpy(&displacement, reinterpret_cast<const void*>(beautySite + 8), sizeof(displacement));
		beautyStressOffset = displacement;
	}
	if (noReloadSite)
	{
		conditionaljumpA = ReassembleRelativeTarget(noReloadSite + 7, 2, 6);
		noReloadData = ReassembleRelativeTarget(noReloadSite + 13, 3, 7);
	}
	if (ammoSite)
		conditionaljumpAmmo = ReassembleRelativeTarget(ammoSite + 12, 2, 6);
	if (overdriveSite)
		callback1 = ReassembleRelativeTarget(overdriveSite + 9, 1, 5);

	// MGSFPSUnlock owns these shared game functions when present. Skip the
	// scans too: its detours may already have replaced the signature bytes.
	if (!mgsFpsUnlockLoaded)
	{
		const uintptr_t targetFpsSite = TRAINER_LOG_BOOL("Signature lookup targetFpsSig", FindAob(targetFpsSig));
		TrainerLog::Write("Lookup targetFpsSite: %s", targetFpsSite ? "found" : "missing/ambiguous");
		const uintptr_t demoUpdateSite = TRAINER_LOG_BOOL("Signature lookup demoUpdateSig", FindAob(demoUpdateSig));
		TrainerLog::Write("Lookup demoUpdateSite: %s", demoUpdateSite ? "found" : "missing/ambiguous");
		const uintptr_t sceneMessagePollSite = TRAINER_LOG_BOOL("Signature lookup sceneMessagePollSig", FindAob(sceneMessagePollSig));
		TrainerLog::Write("Lookup sceneMessagePollSite: %s", sceneMessagePollSite ? "found" : "missing/ambiguous");
		if (targetFpsSite && demoUpdateSite && sceneMessagePollSite &&
			std::memcmp(reinterpret_cast<const void*>(demoUpdateSite + 0x20), "\x4C\x8D\x3D", 3) == 0)
		{
			nativeSceneTick = reinterpret_cast<const volatile int32_t*>(
				ReassembleRelativeTarget(demoUpdateSite + 0x20, 3, 7) + 0x10);
			// The limiter needs all three hooks: install them together or not at all.
			g_Available.fpsLimit =
				TRAINER_LOG_STATUS("MH_CreateHook HookTargetFps", MH_CreateHook(reinterpret_cast<void*>(targetFpsSite), &HookTargetFps,
					reinterpret_cast<void**>(&originalTargetFps))) == MH_OK &&
				TRAINER_LOG_STATUS("MH_CreateHook HookDemoUpdate", MH_CreateHook(reinterpret_cast<void*>(demoUpdateSite), &HookDemoUpdate,
					reinterpret_cast<void**>(&originalDemoUpdate))) == MH_OK &&
				TRAINER_LOG_STATUS("MH_CreateHook HookSceneMessagePoll", MH_CreateHook(reinterpret_cast<void*>(sceneMessagePollSite), &HookSceneMessagePoll,
					reinterpret_cast<void**>(&originalSceneMessagePoll))) == MH_OK;
			if (!g_Available.fpsLimit)
			{
				MH_RemoveHook(reinterpret_cast<void*>(targetFpsSite));
				MH_RemoveHook(reinterpret_cast<void*>(demoUpdateSite));
				MH_RemoveHook(reinterpret_cast<void*>(sceneMessagePollSite));
				nativeSceneTick = nullptr;
			}
		}
	}

	struct HookSpec { const char* name; const char* signature; size_t offset; size_t length; void* detour; uintptr_t* jumpBack; bool* available; };
	const HookSpec hooks[] = {
		{ "Invulnerable", invulnerableSig, 0, 18, (void*)Invulnerable, &JumpBack0, &g_Available.invulnerable },
		{ "Infinite Health", healthSig, 0, 15, (void*)InfiniteHealth, &JumpBack1, &g_Available.infiniteHealth },
		{ "Enemy State", enemyStateSig, 0, 15, (void*)EnemyState, &JumpBack14, &g_Available.enemyState },
		{ "No Reload", noReloadSig, 0, 20, (void*)NoReload, &JumpBack3, &g_Available.noReload },
		{ "Infinite Ammo Firearms", ammoSig, 0, 18, (void*)InfiniteAmmoF, &JumpBack4, &g_Available.infiniteAmmo },
		{ "Infinite Ammo Throwables", throwableAmmoSig, 3, 17, (void*)InfiniteAmmoT, &JumpBack16, &g_Available.infiniteAmmo },
		{ "Infinite Suppressors", suppressorsSig, 0, 16, (void*)InfiniteSuppressors, &JumpBack8, &g_Available.suppressors },
		{ "Stealth Camo", camoFlagsSig, 0, 5, (void*)StealthCamo, &JumpBack5, &g_Available.stealthCamo },
		{ "Stealth Overdrive", overdriveSig, 0, 14, (void*)StealthOverdrive, &JumpBack17, &g_Available.overdrive },
		{ "Stealth Ghost", ghostSig, 0, 16, (void*)StealthGhost, &JumpBack18, &g_Available.ghost },
		{ "No Alerts", noAlertsSig, 0, 16, (void*)NoAlerts, &JumpBack2, &g_Available.noAlerts },
		{ "View Angles", viewAnglesSig, 0, 7, (void*)ViewAngles, &JumpBack6, nullptr },
		{ "Player Coordinates", playerCoordsSig, 0, 15, (void*)PlayerCoords, &JumpBack7, &g_Available.playerCoords },
		// One-Hit Tranq stays usable while any of its six enemy types still resolves.
		{ "Octopus Raven Psyche", octopusRavenSig, 0, 15, (void*)oht_OctRav, &JumpBack9, &g_Available.oneHitTranq },
		{ "Wolf Psyche", wolfSig, 0, 14, (void*)oht_CWolf, &JumpBack10, &g_Available.oneHitTranq },
		{ "Vamp Psyche", vampSig, 0, 14, (void*)oht_Vamp, &JumpBack11, &g_Available.oneHitTranq },
		{ "Gekko Tranq", gekkoSig, 0, 14, (void*)oht_Gekkos, &JumpBack12, &g_Available.oneHitTranq },
		{ "Beauty Psyche", beautySig, 0, 18, (void*)oht_Beautys, &JumpBack13, &g_Available.oneHitTranq },
		{ "Enemy Psyche", enemyPsycheSig, 0, 15, (void*)oht_Enemy, &JumpBack15, &g_Available.oneHitTranq }
	};
	for (const auto& hook : hooks)
	{
		if (InstallAobHook(hook.signature, hook.offset, hook.length, hook.detour, *hook.jumpBack))
		{
			if (hook.available)
				*hook.available = true;
			continue;
		}
		TrainerLog::Write("Game hook unavailable: %s", hook.name);
		std::string error = std::string("MGS4 hook unavailable: ") + hook.name;
		OutputDebugStringA(error.c_str());
	}

	// Silent footsteps is a bonus on top of Stealth Camo; SetSilentFootsteps skips an uncaptured patch.
	if (!CaptureCodePatch(footstepsSig, 8, 5, footstepPatch))
		TrainerLog::Write("Code patch unavailable: Silent Footsteps");
	g_Available.infiniteItems = CaptureCodePatch(infiniteItemsSig, 15, 4, infiniteItemsPatch);

	Acquire_Weapon = reinterpret_cast<_Acquire_Weapon>(TRAINER_LOG_BOOL("Signature lookup acquireWeaponSig", FindAob(acquireWeaponSig)));
	Mark_Weapon_Discovered = reinterpret_cast<_Mark_Weapon_Discovered>(TRAINER_LOG_BOOL("Signature lookup discoverWeaponSig", FindAob(discoverWeaponSig)));
	Queue_Acquisition_Notification = reinterpret_cast<_Queue_Acquisition_Notification>(TRAINER_LOG_BOOL("Signature lookup acquisitionNoticeSig", FindAob(acquisitionNoticeSig)));
	Queue_Pickup_Message = reinterpret_cast<_Queue_Pickup_Message>(TRAINER_LOG_BOOL("Signature lookup pickupMessageSig", FindAob(pickupMessageSig)));
	Play_Pickup_Sound = reinterpret_cast<_Play_Pickup_Sound>(TRAINER_LOG_BOOL("Signature lookup pickupSoundSig", FindAob(pickupSoundSig)));
	Acquire_Bullet = reinterpret_cast<_Acquire_Bullet>(TRAINER_LOG_BOOL("Signature lookup acquireBulletSig", FindAob(acquireBulletSig)));
	Acquire_Item = reinterpret_cast<_Acquire_Item>(TRAINER_LOG_BOOL("Signature lookup acquireItemSig", FindAob(acquireItemSig)));
	const uintptr_t weaponSite = reinterpret_cast<uintptr_t>(Acquire_Weapon);
	const uintptr_t ammoCallSite = reinterpret_cast<uintptr_t>(Acquire_Bullet);
	const uintptr_t itemSite = reinterpret_cast<uintptr_t>(Acquire_Item);
	const uintptr_t discoverySite = reinterpret_cast<uintptr_t>(Mark_Weapon_Discovered);
	// Resolve each data address on its own: player stats only need playerStateSlot.
	if (discoverySite && std::memcmp(reinterpret_cast<const void*>(discoverySite + 0x2A), "\x48\x8B\x0D", 3) == 0)
		playerStateSlot = ReassembleRelativeTarget(discoverySite + 0x2A, 3, 7);
	if (weaponSite && std::memcmp(reinterpret_cast<const void*>(weaponSite + 0x29), "\x48\x8D\x05", 3) == 0)
		weaponArrayBase = ReassembleRelativeTarget(weaponSite + 0x29, 3, 7);
	if (ammoCallSite && std::memcmp(reinterpret_cast<const void*>(ammoCallSite + 0x27), "\x48\x8D\x05", 3) == 0)
		ammoArrayBase = ReassembleRelativeTarget(ammoCallSite + 0x27, 3, 7);
	if (itemSite && std::memcmp(reinterpret_cast<const void*>(itemSite + 0x23), "\x48\x8D\x05", 3) == 0 &&
		std::memcmp(reinterpret_cast<const void*>(itemSite + 0x2E), "\x48\x8D\xB8", 3) == 0)
	{
		int32_t itemArrayOffset{};
		std::memcpy(&itemArrayOffset, reinterpret_cast<const void*>(itemSite + 0x31), sizeof(itemArrayOffset));
		itemArrayBase = ReassembleRelativeTarget(itemSite + 0x23, 3, 7) + itemArrayOffset;
	}
	// The give/freeze tools share these functions and arrays, so they work as one group.
	g_Available.inventory = Acquire_Weapon && Mark_Weapon_Discovered && Queue_Acquisition_Notification &&
		playerStateSlot && weaponArrayBase && ammoArrayBase && itemArrayBase;

	runGclScriptAddress = TRAINER_LOG_BOOL("Signature lookup runGclScriptSig", FindAob(runGclScriptSig));
	registerActorAddress = TRAINER_LOG_BOOL("Signature lookup registerActorSig", FindAob(registerActorSig));
	restoreActorVitalsAddress = TRAINER_LOG_BOOL("Signature lookup restoreActorVitalsSig", FindAob(restoreActorVitalsSig));
	// main() also requires its two supporting spawn hooks before the spawner counts as available.
	g_Available.npcSpawn = runGclScriptAddress && registerActorAddress && restoreActorVitalsAddress && playerStateSlot;

    const uintptr_t nativeMotion = FindAob("48 8B C4 55 53 41 56 48 8D 68 A1 48 81 EC A0 00 00 00 4C 8B 99 80 01 00 00 48 8B D9");
    const uintptr_t pauseClear = FindAob("48 83 EC 28 44 8B 0D ?? ?? ?? ?? 44 85 C9 74 ?? 44 8B C1");
    // Use the unmodified body, not the prologue owned by MGSFPSUnlock's demo hook.
    const uintptr_t demoGlobals = FindAob("48 8B 1D ?? ?? ?? ?? 48 8D A9 90 00 00 00 33 F6 4C 8D 3D");
    const uintptr_t registryAccessor = FindAob("8D 41 01 48 98 48 8D 0D ?? ?? ?? ?? 48 C1 E0 07 48 03 C1 C3");
    const uintptr_t collisionResolver = FindAob("40 56 57 41 57 48 83 EC 50 48 89 6C 24 78 49 8B F1 4C 89 B4 24 80 00 00 00 48 8B EA");
    const uintptr_t cinematicCheck = FindAob("8B 0D ?? ?? ?? ?? 33 C0 0B 0D ?? ?? ?? ?? 81 E1 00 00 80 38 81 F9 00 00 00 10 0F 94 C0 C3");
    g_Available.movement = nativeMotion && pauseClear && demoGlobals && registryAccessor && collisionResolver && cinematicCheck && TrainerFlight::Install(
        reinterpret_cast<void*>(nativeMotion),
        reinterpret_cast<const volatile uint32_t*>(ReassembleRelativeTarget(pauseClear + 4, 3, 7)),
        reinterpret_cast<void*>(cinematicCheck),
        reinterpret_cast<const volatile float*>(ReassembleRelativeTarget(demoGlobals + 16, 3, 7)),
        ReassembleRelativeTarget(registryAccessor + 5, 3, 7), collisionResolver);
    if (!g_Available.movement)
        TrainerLog::Write("Movement helper or native guard lookup failed.");

	DXGI_SWAP_CHAIN_DESC sd;
	ZeroMemory(&sd, sizeof(sd));
	sd.BufferCount = 2;
	sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	sd.OutputWindow = GetForegroundWindow();
	sd.SampleDesc.Count = 1;
	sd.Windowed = TRUE;
	sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
	TrainerLog::Window(sd.OutputWindow, "DX11 discovery window", false);

	IDXGISwapChain* swap_chain;
	ID3D11Device* device;

	const D3D_FEATURE_LEVEL feature_levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0, };
	if (TRAINER_LOG_STATUS("D3D11CreateDeviceAndSwapChain", D3D11CreateDeviceAndSwapChain(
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
		nullptr)) == S_OK)
	{
		void** p_vtable = *reinterpret_cast<void***>(swap_chain);
		swap_chain->Release();
		device->Release();
		//context->Release();
		p_present_target = (present)p_vtable[8];
		return TRAINER_LOG_STATUS("MH_EnableHook", MH_EnableHook(MH_ALL_HOOKS)) == MH_OK;
	}
	return false;
}

// ImGui event handling | message handling | allows interaction with the window's message loop
WNDPROC oWndProc;
extern LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
LRESULT __stdcall WndProc(const HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) 
{
	if (!TrainerMenuInput::Ready()) return oWndProc ? CallWindowProc(oWndProc, hWnd, uMsg, wParam, lParam) : DefWindowProc(hWnd, uMsg, wParam, lParam);

	/*if (uMsg == WM_KEYDOWN)
	{
		if (wParam == VK_INSERT) 
		{
			show = !show;
		}
	}*/

	ImGui_ImplWin32_WndProcHandler(hWnd, uMsg, wParam, lParam);
    LRESULT captureResult = 0;
    if (TrainerInputCapture::FilterWindowMessage(show, hWnd, uMsg, wParam, lParam, captureResult))
        return captureResult;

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


// One line naming every cheat this game build disabled, so a patch's damage is obvious.
void LogUnavailableFeatures()
{
	const std::pair<const char*, bool> features[] = {
		{ "Invulnerable", g_Available.invulnerable }, { "Infinite Health", g_Available.infiniteHealth },
		{ "Kill/Sleep All Enemies", g_Available.enemyState }, { "One-Hit Tranq", g_Available.oneHitTranq },
		{ "Stealth Camo", g_Available.stealthCamo }, { "Stealth (Overdrive)", g_Available.overdrive },
		{ "Stealth (Ghost)", g_Available.ghost }, { "No Alerts", g_Available.noAlerts },
		{ "No Reload", g_Available.noReload }, { "Infinite Ammo", g_Available.infiniteAmmo },
		{ "Infinite Suppressors", g_Available.suppressors }, { "Infinite Items", g_Available.infiniteItems },
		{ "Get Any Item", g_Available.inventory }, { "Gold Camo", g_Available.goldCamo },
		{ "Player Speed/Fly", g_Available.movement }, { "Player Coordinates", g_Available.playerCoords },
		{ "Custom FPS Limit", g_Available.fpsLimit || mgsFpsUnlockLoaded }, { "NPC Spawner", g_Available.npcSpawn },
	};
	std::string missing;
	for (const auto& [name, available] : features)
		if (!available)
			missing += (missing.empty() ? "" : ", ") + std::string(name);
	if (missing.empty())
		TrainerLog::Write("Feature check: every cheat is available.");
	else
		TrainerLog::Write("Feature check: unavailable in this game version: %s", missing.c_str());
}

// A cheat's checkbox, greyed out with a note when its signature didn't resolve.
static bool FeatureCheckbox(const char* label, bool* flag, bool available)
{
	ImGui::BeginDisabled(!available);
	const bool changed = ImGui::Checkbox(label, flag);
	ImGui::EndDisabled();
	if (!available)
	{
		ImGui::SameLine();
		ImGui::TextDisabled("(unavailable in this game version)");
	}
	return changed;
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

static FontManager fontManager(nameFont, nameFontSize);

// Prepares for rendering | initializes ImGui | intercept rendering calls, handle ImGui rendering
bool init = false;
HWND window = NULL;
ID3D11Device* p_device = NULL;
ID3D11DeviceContext* p_context = NULL;
ID3D11RenderTargetView* mainRenderTargetView = NULL;
static bool CheatKeyDown(int key)
{
    return !disableAllHotkeys && GetForegroundWindow() == window && (GetAsyncKeyState(key) & 0x8000) != 0;
}

static long __stdcall detour_present(IDXGISwapChain* p_swap_chain, UINT sync_interval, UINT flags) 
{
    TrainerLog::Callback();
	if (!init) 
	{
		if (SUCCEEDED(TRAINER_LOG_STATUS("p_swap_chain->GetDevice", p_swap_chain->GetDevice(__uuidof(ID3D11Device), (void**)&p_device))))
		{
			p_device->GetImmediateContext(&p_context);
			DXGI_SWAP_CHAIN_DESC sd;
			TRAINER_LOG_STATUS("p_swap_chain->GetDesc", p_swap_chain->GetDesc(&sd));
			window = sd.OutputWindow;
			TrainerLog::Window(window);
			ID3D11Texture2D* pBackBuffer;
			TRAINER_LOG_STATUS("p_swap_chain->GetBuffer", p_swap_chain->GetBuffer(0, __uuidof(ID3D11Texture2D), (LPVOID*)&pBackBuffer));
			TRAINER_LOG_STATUS("p_device->CreateRenderTargetView", p_device->CreateRenderTargetView(pBackBuffer, NULL, &mainRenderTargetView));
			pBackBuffer->Release();
			oWndProc = reinterpret_cast<WNDPROC>(GetWindowLongPtr(window, GWLP_WNDPROC));
			oWndProc = (WNDPROC)TRAINER_LOG_WIN32("SetWindowLongPtr", SetWindowLongPtr(window, GWLP_WNDPROC, (LONG_PTR)WndProc));
			ImGui::CreateContext();
			ImGuiIO& io = ImGui::GetIO();
			fontManager.LoadFont(io);
			//io.ConfigFlags = ImGuiConfigFlags_NoMouseCursorChange;
			io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
			io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
			const bool menuPlatformReady = TRAINER_LOG_BOOL("ImGui_ImplWin32_Init", ImGui_ImplWin32_Init(window));
			const bool menuRendererReady = TRAINER_LOG_BOOL("ImGui_ImplDX11_Init", ImGui_ImplDX11_Init(p_device, p_context));
			init = true;
            TrainerMenuInput::SetReady(menuPlatformReady && menuRendererReady);
			TrainerLog::Write("ImGui renderer initialization completed; window valid=%s.", IsWindow(window) ? "yes" : "no");
			TrainerLog::Flush();
		}
		else
			return TRAINER_LOG_STATUS("Original Present", p_present(p_swap_chain, sync_interval, flags));
	}
    if (!TrainerMenuInput::Ready()) return p_present(p_swap_chain, sync_interval, flags);

	// Hotkeys //
	if (TrainerMenuInput::Pressed() && GetForegroundWindow() == window)
	{
		show = !show;
		TrainerLog::Menu(show);
	}

	if (!(CheatKeyDown(VK_MENU)))
	{
		// Hotkey: Invulnerable
		if (g_Available.invulnerable && CheatKeyDown(VK_NUMPAD0)) {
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
		if (g_Available.infiniteHealth && CheatKeyDown(VK_NUMPAD1)) {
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
		/*if (CheatKeyDown(VK_NUMPAD2)) {
			if (!num2Last) {
				ohk_Flag = !ohk_Flag;
				PlayToggleSound(ohk_Flag);
				num2Last = true;
			}
		}
		else {
			num2Last = false;
		}*/

		// Hotkey: One-Hit Tranq
		if (g_Available.oneHitTranq && CheatKeyDown(VK_NUMPAD3)) {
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
		if (g_Available.stealthCamo && CheatKeyDown(VK_NUMPAD4)) {
			if (!num4Last) {
				stealthCamo_Flag = !stealthCamo_Flag;

				SetSilentFootsteps(stealthCamo_Flag);

				PlayToggleSound(stealthCamo_Flag);
				num4Last = true;
			}
		}
		else {
			num4Last = false;
		}

		// Hotkey: No Reload
		if (g_Available.noReload && CheatKeyDown(VK_NUMPAD5)) {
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
		if (g_Available.infiniteAmmo && CheatKeyDown(VK_NUMPAD6)) {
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
		if (g_Available.suppressors && CheatKeyDown(VK_NUMPAD7)) {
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
		if (g_Available.infiniteItems && CheatKeyDown(VK_NUMPAD8)) {
			if (!num8Last) {
				items_Flag = !items_Flag;

				SetInfiniteItems(items_Flag);

				PlayToggleSound(items_Flag);
				num8Last = true;
			}
		}
		else {
			num8Last = false;
		}

		// Hotkey: Fly/Super Run
		if (g_Available.movement && CheatKeyDown(VK_NUMPAD9)) {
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


    if (g_Available.movement && CheatKeyDown(VK_MENU) && CheatKeyDown(VK_NUMPAD0))
    {
        if (!altNum0Last) { playerFly_Flag = !playerFly_Flag; PlayToggleSound(playerFly_Flag); }
        altNum0Last = true;
    }
    else altNum0Last = false;

    const bool homeDown = (GetAsyncKeyState(VK_HOME) & 0x8000) != 0;
    const bool blockChord = GetForegroundWindow() == window && homeDown &&
        (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_MENU) & 0x8000);
    if (blockChord && !blockHotkeysLast) { disableAllHotkeys = !disableAllHotkeys; PlayToggleSound(disableAllHotkeys); }
    blockHotkeysLast = blockChord;
    if (homeDown && !deactivateHomeLast && CheatKeyDown(VK_MENU) && !(GetAsyncKeyState(VK_CONTROL) & 0x8000))
    {
        deactivate_All();
        PlayToggleSound(false);
    }
    deactivateHomeLast = homeDown;

	// player stats
	if (toggle0)
	{
		uintptr_t health_ptr = HealthStatAddress(0);
		if (health_ptr) *(uint16_t*)health_ptr = hpValue;
	}
	if (toggle1)
	{
		uintptr_t psyche_ptr = HealthStatAddress(4);
		if (psyche_ptr) *(uint16_t*)psyche_ptr = psycheValue;
	}
	if (toggle2)
	{
		uintptr_t stress_ptr = HealthStatAddress(8);
		if (stress_ptr) *(uint16_t*)stress_ptr = stressValue;
	}
	if (toggle3)
	{
		uintptr_t battery_ptr = HealthStatAddress(0xA);
		if (battery_ptr) *(uint16_t*)battery_ptr = batteryValue;
	}
	if (toggle9)
	{
		uintptr_t drebinPoints_ptr = PlayerStatAddress(0x1C0);
		if (drebinPoints_ptr) *(int*)drebinPoints_ptr = dpValue;
	}
	if (toggle11)
	{
		uintptr_t MGR_Health_ptr = HealthStatAddress(0x28);
		if (MGR_Health_ptr) *(int*)MGR_Health_ptr = MGR_hpValue;
	}

	// items
	if (toggle10)
	{
		uintptr_t stunG_ptr = (ammoArrayBase ? ammoArrayBase + 0x418 : 0);
		if (stunG_ptr) *(uint16_t*)stunG_ptr = stunGValue;
	}
	if (toggle4)
	{
		uintptr_t ration_ptr = (itemArrayBase ? itemArrayBase + 0x5C : 0);
		if (ration_ptr) *(uint16_t*)ration_ptr = rationValue;
	}
	if (toggle5)
	{
		uintptr_t noodles_ptr = (itemArrayBase ? itemArrayBase + 0xA4 : 0);
		if (noodles_ptr) *(uint16_t*)noodles_ptr = noodlesValue;
	}
	if (toggle6)
	{
		uintptr_t regain_ptr = (itemArrayBase ? itemArrayBase + 0xEC : 0);
		if (regain_ptr) *(uint16_t*)regain_ptr = regainValue;
	}
	if (toggle7)
	{
		uintptr_t pentazemin_ptr = (itemArrayBase ? itemArrayBase + 0x134 : 0);
		if (pentazemin_ptr) *(uint16_t*)pentazemin_ptr = pentazeminValue;
	}
	if (toggle8)
	{
		uintptr_t compress_ptr = (itemArrayBase ? itemArrayBase + 0x17C : 0);
		if (compress_ptr) *(uint16_t*)compress_ptr = compressValue;
	}

	TrainerFlight::Publish(TrainerMenuInput::Ready(), show, window, speed1_Flag, playerFly_Flag, playerSpeed);
	ImGuiIO& io = ImGui::GetIO();
	fontManager.UpdateFont(io);

	ImGui_ImplDX11_NewFrame();
	TrainerNavigation::Configure(show, window);
	ImGui_ImplWin32_NewFrame();
	TrainerNavigation::RefreshMousePosition(show, window);

	ImGui::NewFrame();
	if (TrainerNavigation::ShouldToggleMenu(window))
	{
	    show = !show;
	    TrainerLog::Menu(show);
	}
	TrainerInputCapture::Update(show, window);

	ImGui::GetIO().MouseDrawCursor = show;
	if (show)
	{
		ImGui::SetNextWindowSize(ImVec2(1000, 1000), ImGuiCond_FirstUseEver);

		const int appearanceStyleColorCount = fontManager.PushStyleColors();
		ImGuiStyle* style = &ImGui::GetStyle();
		style->WindowTitleAlign = ImVec2(0.5, 0.5);

		if (ImGui::Begin("Metal Gear Solid 4: Guns of the Patriots (ImGui Trainer)", NULL, ImGuiWindowFlags_NoCollapse))
		{
			fontManager.PushContentTextColor();

			float defaultHeight = ImGui::GetFrameHeight();
			float scale = fontManager.GetCurrentFontSize() / 35.0f;

			if (ImGui::BeginTabBar("MyTabBar"))
			{
				if (ImGui::BeginTabItem("Main"))
				{
					align_text(nullptr, TextAlignment::BeginTab);
					align_text("Numpad 0");
					if (FeatureCheckbox("Invulnerable", &invulnerable_Flag, g_Available.invulnerable))
					{
						PlayToggleSound(invulnerable_Flag);
					}


					align_text("Numpad 1");


					if (FeatureCheckbox("Infinite Health", &infiniteHP_Flag, g_Available.infiniteHealth))
					{
						PlayToggleSound(infiniteHP_Flag);
					}


					if (ImGui::TreeNode("Player")) {

						uintptr_t health_ptr = HealthStatAddress(0);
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
							ImGui::SetNextItemWidth(150.0f * scale);
							if (ImGui::InputScalar("Player Health", ImGuiDataType_U16, (WORD*)((uintptr_t)health_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}

						uintptr_t psyche_ptr = HealthStatAddress(4);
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
							ImGui::SetNextItemWidth(150.0f * scale);
							if (ImGui::InputScalar("Psyche", ImGuiDataType_U16, (WORD*)((uintptr_t)psyche_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}

						uintptr_t stress_ptr = HealthStatAddress(8);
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
							ImGui::SetNextItemWidth(150.0f * scale);
							if (ImGui::InputScalar("Stress", ImGuiDataType_U16, (WORD*)((uintptr_t)stress_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}

						uintptr_t battery_ptr = HealthStatAddress(0xA);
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
							ImGui::SetNextItemWidth(150.0f * scale);
							if (ImGui::InputScalar("Battery", ImGuiDataType_U16, (WORD*)((uintptr_t)battery_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}

						uintptr_t drebinPoints_ptr = PlayerStatAddress(0x1C0);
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
							ImGui::SetNextItemWidth(300.0f * scale);
							if (ImGui::InputScalar("Drebin Points (DP)", ImGuiDataType_S32, (int*)((uintptr_t)drebinPoints_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}

						uintptr_t MGR_Health_ptr = HealthStatAddress(0x28);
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
							ImGui::SetNextItemWidth(150.0f * scale);
							if (ImGui::InputScalar("Metal Gear Rex Health", ImGuiDataType_S32, (int*)((uintptr_t)MGR_Health_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}
						ImGui::SameLine();
						HelpMarker("Select the corresponding checkbox for any player stat to freeze its value");

						ImGui::TreePop();
					}

					if (ImGui::TreeNode("Enemy"))
					{

						align_text("Numpad 3");
						if (FeatureCheckbox("One-Hit Tranq", &oht_Flag, g_Available.oneHitTranq))
						{
							PlayToggleSound(oht_Flag);
						}
						ImGui::SameLine();
						HelpMarker("works on villain Beast forms like Laughing Octopus, Raging Raven, Crying Wolf, all their Beauty forms; Vamp, big Gekkos, and enemy NPCs");


						if (FeatureCheckbox("Kill All Enemies", &KillAllEnemies_Flag, g_Available.enemyState))
						{
							PlayToggleSound(KillAllEnemies_Flag);
						}
						ImGui::SameLine();
						HelpMarker("To kill all, enable both 'Kill All Enemies' and 'Sleep All Enemies' simultaneously. if you still don't see an effect, try reloading checkpoint or your saved game after enabling both");

						if (FeatureCheckbox("Sleep All Enemies", &SleepAllEnemies_Flag, g_Available.enemyState))
						{
							PlayToggleSound(SleepAllEnemies_Flag);
						}
						ImGui::SameLine();
						HelpMarker("For this, you don't need to enable both (this and the checkbox above) simultaneously. if you don't see an effect, try reloading checkpoint or your saved game after enabling both. this works fine on regular enemy NPCs, but I don't recommend using this with boss fights, for that, use One-Hit Tranq instead");

						ImGui::TreePop();
					}

					if (ImGui::TreeNode("General Stats"))
					{

						DrawGeneralStats(scale);

						ImGui::TreePop();
					}

					align_text("Numpad 4");

					if (FeatureCheckbox("Stealth Camo", &stealthCamo_Flag, g_Available.stealthCamo))
					{
						SetSilentFootsteps(stealthCamo_Flag);

						PlayToggleSound(stealthCamo_Flag);
					}
					ImGui::SameLine();
					HelpMarker("machines (like Gekkos, Dwarf Gekkos etc) or shooting your weapon near an enemy can still trigger an alert phase. regular enemy NPCs won't be able to spot you. This also gives silent footsteps");


					if (FeatureCheckbox("Stealth (Overdrive)", &Stealth_Overdrive_Flag, g_Available.overdrive))
					{
						PlayToggleSound(Stealth_Overdrive_Flag);
					}
					ImGui::SameLine();
					HelpMarker("Experimental. FYI, this breaks the game a little. a second Stealth cheat. if you want, use it with Stealth Camo for Ultimate Stealth. with this Stealth cheat, enemies and machines (like Gekkos, Dwarf Gekkos etc) will not be able to see you (most of the time) or hear your footsteps, but you also won't be able to interact with them fully, you won't be able to CQC or hold enemies up. NPCs will usually ignore everyone, like PMC won't fight with the Resistance/Rebel Forces, but sometimes they do depending on the situation. They also usually ignore the player, but some enemies might still shoot at you, even though no alert phase is triggered. This can also reset the timer if activated during any active threat phase");

					if (FeatureCheckbox("Stealth (Ghost)", &Stealth_Ghost_Flag, g_Available.ghost))
					{
						PlayToggleSound(Stealth_Ghost_Flag);
					}
					ImGui::SameLine();
					HelpMarker("third Stealth cheat. this is ok, but for a better Stealth cheat, just use Stealth Camo");

					if (FeatureCheckbox("No Alerts", &NoAlerts_Flag, g_Available.noAlerts))
					{
						PlayToggleSound(NoAlerts_Flag);
					}
					ImGui::SameLine();
					HelpMarker("Do not activate while already in an alert phase because it will freeze and restart the timer");

					ImGui::NewLine();
					align_text(nullptr, TextAlignment::EndTab);
					ImGui::EndTabItem();
				}

				if (ImGui::BeginTabItem("Weapon/Item"))
				{
					align_text(nullptr, TextAlignment::BeginTab);
					align_text("Numpad 5");
					if (FeatureCheckbox("No Reload", &NoReload_Flag, g_Available.noReload))
					{
						PlayToggleSound(NoReload_Flag);
					}
					ImGui::SameLine();
					HelpMarker("Enable then fire weapon in order to see the effect. You must have at least 1 bullet of the selected weapon");


					align_text("Numpad 6");


					if (FeatureCheckbox("Infinite Ammo", &infiniteAmmo_Flag, g_Available.infiniteAmmo))
					{
						PlayToggleSound(infiniteAmmo_Flag);
					}
					ImGui::SameLine();
					HelpMarker("Enable then fire weapon in order to see the effect. You must have at least 1 bullet of the selected weapon");


					align_text("Numpad 7");


					if (FeatureCheckbox("Infinite Suppressors", &InfiniteSuppressors_Flag, g_Available.suppressors))
					{
						PlayToggleSound(InfiniteSuppressors_Flag);
					}
					ImGui::SameLine();
					HelpMarker("This does not automatically give suppressors. You have to buy at least 1 suppressor from Drebin's shop for the weapon, attach it to the weapon and then fire weapon in order to see the effect");


					align_text("Numpad 8");


					if (FeatureCheckbox("Infinite Items", &items_Flag, g_Available.infiniteItems))
					{
						SetInfiniteItems(items_Flag);

						PlayToggleSound(items_Flag);
					}
					ImGui::SameLine();
					HelpMarker("Enable then use any item to see effect. You must have at least 1 of the selected item");


					if (ImGui::TreeNode("some Item addresses")) {

						uintptr_t stunG_ptr = (ammoArrayBase ? ammoArrayBase + 0x418 : 0);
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
							ImGui::SetNextItemWidth(150.0f * scale);
							if (ImGui::InputScalar("Stun G.", ImGuiDataType_U16, (WORD*)((uintptr_t)stunG_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}

						uintptr_t ration_ptr = (itemArrayBase ? itemArrayBase + 0x5C : 0);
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
							ImGui::SetNextItemWidth(150.0f * scale);
							if (ImGui::InputScalar("Ration", ImGuiDataType_U16, (WORD*)((uintptr_t)ration_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}

						uintptr_t noodles_ptr = (itemArrayBase ? itemArrayBase + 0xA4 : 0);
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
							ImGui::SetNextItemWidth(150.0f * scale);
							if (ImGui::InputScalar("Noodles", ImGuiDataType_U16, (WORD*)((uintptr_t)noodles_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}

						uintptr_t regain_ptr = (itemArrayBase ? itemArrayBase + 0xEC : 0);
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
							ImGui::SetNextItemWidth(150.0f * scale);
							if (ImGui::InputScalar("Regain", ImGuiDataType_U16, (WORD*)((uintptr_t)regain_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}

						uintptr_t pentazemin_ptr = (itemArrayBase ? itemArrayBase + 0x134 : 0);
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
							ImGui::SetNextItemWidth(150.0f * scale);
							if (ImGui::InputScalar("Pentazemin", ImGuiDataType_U16, (WORD*)((uintptr_t)pentazemin_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}

						uintptr_t compress_ptr = (itemArrayBase ? itemArrayBase + 0x17C : 0);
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
							ImGui::SetNextItemWidth(150.0f * scale);
							if (ImGui::InputScalar("Compress", ImGuiDataType_U16, (WORD*)((uintptr_t)compress_ptr), NULL, NULL, NULL, ImGuiInputTextFlags_EnterReturnsTrue))
							{
								PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
							}
						}
						ImGui::SameLine();
						HelpMarker("Select the corresponding checkbox for any item to freeze its value");

						ImGui::TreePop();
					}

					ImGui::NewLine();
					ImGui::PushID("MasterInventoryManager");
					if (!g_Available.inventory)
						ImGui::TextDisabled("Get Any Item is unavailable in this game version.");
					ImGui::BeginDisabled(!g_Available.inventory);
					ImGui::Text("Get Any Item");
					ImGui::Text("Select Category");
					ImGui::SetNextItemWidth(450.0f * scale);
					bool isWeaponSubcategory = Is_Weapon_Subcategory(masterCategoryIdx);
					const char* categoryPreview = isWeaponSubcategory ? "Weapons" : g_AllCategories[masterCategoryIdx].categoryName;
					if (TrainerLayout::BeginRememberedCombo("##MasterCategoryCombo", categoryPreview))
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

						}
						TrainerLayout::EndRememberedCombo();
					}

					isWeaponSubcategory = Is_Weapon_Subcategory(masterCategoryIdx);
					if (isWeaponSubcategory)
					{
						ImGui::Text("Select Weapon Category");
						ImGui::SetNextItemWidth(450.0f * scale);
						if (TrainerLayout::BeginRememberedCombo("##MasterWeaponCategoryCombo", g_AllCategories[masterCategoryIdx].categoryName))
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

							}
							TrainerLayout::EndRememberedCombo();
						}
					}

					const auto& activeCategory = g_AllCategories[masterCategoryIdx];

					ImGui::Text("Select Item/Weapon");
					ImGui::SetNextItemWidth(450.0f * scale);
					if (TrainerLayout::BeginRememberedCombo("##MasterItemCombo", activeCategory.entries[masterItemIdx].name))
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

							}
						}
						TrainerLayout::EndRememberedCombo();
					}

					bool isBulletCategory = Is_Bullet_Category(masterCategoryIdx);
					bool isAttachmentCategory = Is_Attachment_Category(masterCategoryIdx);
					const auto& selectedEntry = activeCategory.entries[masterItemIdx];
					if (selectedEntry.isWeapon)
					{
						ImGui::Text("Select Weapon State");
						ImGui::SetNextItemWidth(450.0f * scale);
						if (TrainerLayout::BeginRememberedCombo("##MasterWeaponStateCombo", w_StateOptions[masterWeaponStateIdx].name))
						{
							for (int i = 0; i < IM_ARRAYSIZE(w_StateOptions); ++i)
							{
								bool is_selected = (masterWeaponStateIdx == i);
								if (ImGui::Selectable(w_StateOptions[i].name, is_selected))
								{
									masterWeaponStateIdx = i;
								}

							}
							TrainerLayout::EndRememberedCombo();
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

					const bool goldCamoUnavailable = selectedEntry.id == GoldCamoMenuID && !goldCamoFlag;
					if (goldCamoUnavailable)
						ImGui::TextDisabled("Gold Camo unlock is unavailable in this game version.");
					ImGui::BeginDisabled(goldCamoUnavailable);
					const bool applySelection = ImGui::Button("Apply Individual Selection");
					ImGui::EndDisabled();
					if (applySelection)
					{
						if (selectedEntry.id == GoldCamoMenuID)
						{
							Unlock_GoldCamo();
						}
						else if (isAttachmentCategory && !selectedEntry.isWeapon)
						{
							const bool alreadyOwned = Is_Weapon_In_Inventory(selectedEntry.id);
							const int ammoId = Get_Suppressor_Bullet_ID(selectedEntry.id);
							Give_Weapon(selectedEntry.id, 2, true);
							Give_Bullet(ammoId, bulletQuantity);
							if (!alreadyOwned)
								QueuePickupNotice(2, selectedEntry.id, 1);
						}
						else if (selectedEntry.isWeapon)
						{
							uint16_t targetState = static_cast<uint16_t>(w_StateOptions[masterWeaponStateIdx].stateValue);
							const bool alreadyOwned = Is_Weapon_In_Inventory(selectedEntry.id);
							Give_Weapon(selectedEntry.id, targetState, true);
							if (!alreadyOwned && targetState != WeaponState::Unacquire_Weapon && targetState != 0xFFFF)
								QueuePickupNotice(2, selectedEntry.id, 1);
						}
						else if (isBulletCategory)
						{
							Give_Bullet(selectedEntry.id, bulletQuantity);
							if (bulletQuantity > 0)
								QueuePickupNotice(1, selectedEntry.id, bulletQuantity);
						}
						else
						{
							uint16_t amountToGive = Is_Consumable_Item(selectedEntry.id) ? static_cast<uint16_t>(itemQuantity) : 1;
							const bool alreadyOwned = Is_Item_In_Inventory(selectedEntry.id);
							Give_Item(selectedEntry.id, amountToGive, true);
							if (amountToGive > 0 && (!Is_One_Time_Item_Category(masterCategoryIdx) || !alreadyOwned))
								QueuePickupNotice(0, selectedEntry.id, amountToGive);
						}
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
						HelpMarker("Gives every entry in this category");
					}
					ImGui::EndDisabled();
					ImGui::PopID();

					align_text(nullptr, TextAlignment::EndTab);
					ImGui::EndTabItem();
				}

				if (ImGui::BeginTabItem("Movement"))
				{
					align_text(nullptr, TextAlignment::BeginTab);
                    align_text("Numpad 9");
                    if (FeatureCheckbox("Player Speed", &speed1_Flag, g_Available.movement)) PlayToggleSound(speed1_Flag);
                    ImGui::SameLine();
                    HelpMarker("Horizontal movement. Snake faces the movement direction. Enable Player Fly separately to float and move vertically. Move the left stick gently for slower movement, or push it farther for faster movement.\n\nKeyboard:\nhold Caps Lock and control direction with mouse\nZ - Speed up\nC - Slow down\n\nController:\nhold Circle (B) and control direction with left stick");
                    align_text("Alt+Numpad 0");
                    if (FeatureCheckbox("Player Fly", &playerFly_Flag, g_Available.movement)) PlayToggleSound(playerFly_Flag);
                    ImGui::SameLine();
                    HelpMarker("Float and move vertically. Enable Player Speed separately for horizontal movement.\n\nKeyboard:\nX - Upwards\nY - Downwards\nZ - Speed up\nC - Slow down\n\nController:\nD-pad up - Upwards\nD-pad down - Downwards");
                    if (speed1_Flag || playerFly_Flag)
                    {
                        align_text(nullptr, TextAlignment::BeginChildren);
                        ImGui::TextUnformatted("Player Speed Modifier");
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(400.0f * scale);
                        ImGui::SliderFloat("##SpeedSlider", &playerSpeed, 20.0f, 400.0f, "%.1f");
                        align_text(nullptr, TextAlignment::EndChildren);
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
							ImGui::SetNextItemWidth(200.0f * scale);
							TrainerLayout::CoordinateOnEnter("Player X", posx_ptr);

							ImGui::Text("0x%llX", (unsigned long long)(uintptr_t)posy_ptr);
							ImGui::SameLine();
							ImGui::SetNextItemWidth(200.0f * scale);
							TrainerLayout::CoordinateOnEnter("Player Y", posy_ptr);

							ImGui::Text("0x%llX", (unsigned long long)(uintptr_t)posz_ptr);
							ImGui::SameLine();
							ImGui::SetNextItemWidth(200.0f * scale);
							TrainerLayout::CoordinateOnEnter("Player Z", posz_ptr);
						}
						ImGui::TreePop();
					}
					ImGui::SameLine();
					HelpMarker("Move Snake briefly during gameplay to populate these coordinates. Press Enter to apply an edited value.");

					align_text(nullptr, TextAlignment::EndTab);
					ImGui::EndTabItem();
				}

				/*if (ImGui::BeginTabItem("Actors"))
				{
					align_text(nullptr, TextAlignment::BeginTabNoHotkeys);
					ImGui::Text("NPC Spawner");
					ImGui::Separator();

					static constexpr const char* stages[] =
					{
						"Act 1 - Middle East",
						"Act 2 - South America",
						"Act 3 - Eastern Europe",
						"Act 5 - Outer Haven",
						"Event / Other",
					};
					ImGui::Text("Select Stage");
					ImGui::SetNextItemWidth(450.0f * scale);
					if (TrainerLayout::BeginRememberedCombo("##NpcStageCombo", stages[g_SelectedNpcCategory]))
					{
						for (int i = 0; i < IM_ARRAYSIZE(stages); ++i)
						{
							const bool selected = (g_SelectedNpcCategory == i);
							if (ImGui::Selectable(stages[i], selected))
							{
								g_SelectedNpcCategory = i;
								g_SelectedNpc = 0;
							}
							if (selected)

						}
						TrainerLayout::EndRememberedCombo();
					}

					std::vector<const NpcDefinition*> visibleNpcs;
					for (const auto& npc : g_NpcDefinitions)
					{
						if (std::strcmp(npc.stage, stages[g_SelectedNpcCategory]) == 0)
							visibleNpcs.push_back(&npc);
					}

					if (g_SelectedNpc >= static_cast<int>(visibleNpcs.size()))
						g_SelectedNpc = 0;
					ImGui::Text("Select NPC");
					ImGui::SetNextItemWidth(450.0f * scale);
					if (!visibleNpcs.empty() && TrainerLayout::BeginRememberedCombo("##NpcCombo", visibleNpcs[g_SelectedNpc]->name))
					{
						for (int i = 0; i < static_cast<int>(visibleNpcs.size()); ++i)
						{
							const bool selected = (g_SelectedNpc == i);
							if (ImGui::Selectable(visibleNpcs[i]->name, selected))
								g_SelectedNpc = i;
							if (selected)

						}
						TrainerLayout::EndRememberedCombo();
					}

					ImGui::SetNextItemWidth(300.0f * scale);
					ImGui::SliderFloat("Spawn Distance", &g_NpcSpawnDistance, 300.0f, 5000.0f, "%.0f");

					if (!visibleNpcs.empty())
					{
						const NpcDefinition& selectedNpc = *visibleNpcs[g_SelectedNpc];
						if (selectedNpc.hasSpawnProfile && ImGui::Button("Spawn NPC"))
						{
							g_QueuedNpcProgram.store(static_cast<uint32_t>(selectedNpc.programId), std::memory_order_relaxed);
							g_NpcSpawnStatus.store(NpcSpawnStatus::Queued, std::memory_order_release);
							g_NpcSpawnRequested.store(true, std::memory_order_release);
						}
						else if (!selectedNpc.hasSpawnProfile)
						{
							ImGui::BeginDisabled();
							ImGui::Button("Spawn NPC");
							ImGui::EndDisabled();
						}
						ImGui::SameLine();
						HelpMarker("Spawned NPCs initially lack a stage-assigned AI job, so their sight, hearing, and world interaction remain inactive. Bump into or attack an NPC to aggro it and activate its combat behavior.");
					}

					switch (g_NpcSpawnStatus.load(std::memory_order_acquire))
					{
					case NpcSpawnStatus::Queued: ImGui::Text("Status: queued..."); break;
					case NpcSpawnStatus::Success: ImGui::TextColored(ImVec4(0.3f, 1.0f, 0.3f, 1.0f), "Status: actor spawned"); break;
					case NpcSpawnStatus::PlayerUnavailable: ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "Status: player coordinates unavailable"); break;
					case NpcSpawnStatus::ActorCaptureFailed: ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "Status: spawn returned no actor"); break;
					case NpcSpawnStatus::ActorInitializationFailed: ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "Status: actor initialization failed safely"); break;
					case NpcSpawnStatus::UnsupportedSpawnProfile: ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "Status: no safe stage spawn profile"); break;
					default: break;
					}

					align_text(nullptr, TextAlignment::EndTab);
					ImGui::EndTabItem();
				}*/

				if (ImGui::BeginTabItem("Misc"))
				{
					align_text(nullptr, TextAlignment::BeginTab);
                    align_text("Alt+Home");
                    if (ImGui::Button("Deactivate All Cheats"))
                    {
                        deactivate_All();
                        PlayToggleSound(false);
                    }
                    align_text("Ctrl+Alt+Home");
                    if (ImGui::Checkbox("Disable all hotkeys", &disableAllHotkeys))
                        PlayToggleSound(disableAllHotkeys);
                    ImGui::NewLine();
                    fontManager.FontCombo(dll_handle);
                    fontManager.ColorControls(dll_handle);
                    ImGui::NewLine();
					ImGui::BeginDisabled(mgsFpsUnlockLoaded || !g_Available.fpsLimit);
					if (ImGui::Checkbox("Custom FPS Limit", &customFpsEnabled))
					{
						fpsTargetOverride.store(customFpsEnabled ? committedFpsLimit : -1, std::memory_order_relaxed);
						lastFpsPacedCounter = 0;
						fontManager.SetFpsLimit(customFpsEnabled, committedFpsLimit);
						PlayToggleSound(customFpsEnabled);
					}
					ImGui::SameLine();
					HelpMarker("Enter a whole-number FPS limit, then press Enter to apply it. A value of 0 unlocks the frame rate.");
					if (customFpsEnabled || mgsFpsUnlockLoaded)
					{
						align_text(nullptr, TextAlignment::BeginChildren);
						ImGui::SetNextItemWidth(180.0f * scale);
						if (ImGui::InputInt("FPS Limit", &fpsLimitInput, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue))
						{
							committedFpsLimit = fpsLimitInput <= 0 ? 0 : std::clamp(fpsLimitInput, 10, 1000);
							fpsLimitInput = committedFpsLimit;
							fpsTargetOverride.store(committedFpsLimit, std::memory_order_relaxed);
							lastFpsPacedCounter = 0;
							fontManager.SetFpsLimit(customFpsEnabled, committedFpsLimit);
							PlaySoundA(MAKEINTRESOURCEA(102), dll_handle, SND_RESOURCE | SND_ASYNC);
						}

						align_text(nullptr, TextAlignment::EndChildren);
					}
					ImGui::EndDisabled();
					if (mgsFpsUnlockLoaded)
						ImGui::TextWrapped("FPS controlled by MGSFPSUnlock. Set your frame rate in MGSFPSUnlock.ini. If you want to use my menu's FPS limiter, you'll need to remove MGSFPSUnlock.asi from game directory because they conflict with each other");
					if (customFpsEnabled || mgsFpsUnlockLoaded)
					{
						align_text(nullptr, TextAlignment::BeginChildren);
						if (measuredGameFps > 0.0f)
							ImGui::Text("Current Game FPS: %.1f", measuredGameFps);
						else
							ImGui::Text("Current Game FPS: measuring...");
						align_text(nullptr, TextAlignment::EndChildren);
					}

					ImGui::NewLine();

					align_text(nullptr, TextAlignment::EndTab);
					ImGui::EndTabItem();
				}

				if (ImGui::BeginTabItem("Notes"))
				{
					align_text(nullptr, TextAlignment::BeginTabNoHotkeys);
					ImGui::TextWrapped("Select the corresponding checkbox for any player stat (psyche, stress, etc) or item (ration, noodles, etc) to freeze its value");
					align_text(nullptr, TextAlignment::EndTab);
					ImGui::EndTabItem();
				}

				ImGui::EndTabBar();
			}
			ImGui::PopStyleColor();
		}
		ImGui::End();
		ImGui::PopStyleColor(appearanceStyleColorCount);
	}
	TrainerFlight::Publish(TrainerMenuInput::Ready(), show, window, speed1_Flag, playerFly_Flag, playerSpeed);
	ImGui::EndFrame();
	ImGui::Render();

	p_context->OMSetRenderTargets(1, &mainRenderTargetView, NULL);
	ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
	TrainerLog::Submitted(show,
		static_cast<int>(ImGui::GetDrawData()->DisplaySize.x), static_cast<int>(ImGui::GetDrawData()->DisplaySize.y),
		ImGui::GetDrawData()->TotalVtxCount, ImGui::GetDrawData()->TotalIdxCount);

	UpdateCustomFpsLimit();
	const auto result = TRAINER_LOG_STATUS("Original Present", p_present(p_swap_chain, (!mgsFpsUnlockLoaded && customFpsEnabled) ? 0 : sync_interval, flags));
	if (Detach_ImGui)
		Shutdown();
	return result;
}

DWORD __stdcall EjectThread(LPVOID lpParameter)
{
	Sleep(750);
    TrainerLog::Write("Waiting for rendering callbacks to return.");
    TrainerRenderGate::WaitForCalls();
    if (TRAINER_LOG_STATUS("MH_Uninitialize", MH_Uninitialize()) != MH_OK) return 0;
    TrainerLog::Write("Hooks released; unloading trainer DLL.");
    TrainerLog::Close();
    FreeLibraryAndExitThread(dll_handle, 0);
	return 0;
}

void Shutdown()
{
    static std::atomic<bool> shutdownStarted{false};
    if (shutdownStarted.exchange(true)) return;
    TrainerMenuInput::SetReady(false);
    TrainerFlight::Stop();
    show = false;
    TrainerLog::Write("Shutdown requested; restoring trainer hooks and rendering state.");
    TrainerLog::Flush();
	fontManager.SaveConfiguration();
	deactivate_All();
	// Cleanup
	if (TRAINER_LOG_STATUS("MH_DisableHook", MH_DisableHook(MH_ALL_HOOKS)) != MH_OK)
	{
		return;
	}
	TrainerFlight::WaitForCalls();
	TrainerInputCapture::Shutdown();
	TrainerRenderGate::RetireAll();

	// MinHook restores every AOB hook; deactivate_All restores the two direct patches.

	TrainerMenuInput::SetReady(false);
	ImGui_ImplDX11_Shutdown();
	ImGui_ImplWin32_Shutdown();
	ImGui::DestroyContext();

	if (mainRenderTargetView) { mainRenderTargetView->Release(); mainRenderTargetView = NULL; }
	if (p_context) { p_context->Release(); p_context = NULL; }
	if (p_device) { p_device->Release(); p_device = NULL; }
	TRAINER_LOG_WIN32("SetWindowLongPtr", SetWindowLongPtr(window, GWLP_WNDPROC, (LONG_PTR)(oWndProc)));

	HANDLE exitThread = CreateThread(0, 0, EjectThread, 0, 0, 0);
	if (exitThread) CloseHandle(exitThread);
}

//"main" loop
int WINAPI main()
{
    TrainerLog::WorkerSession logSession(dll_handle, "DX11");
	Sleep(3000);
	mgsFpsUnlockLoaded = GetModuleHandleW(L"MGSFPSUnlock.asi") != nullptr;
	TrainerLog::Write("MGSFPSUnlock compatibility mode: %s", mgsFpsUnlockLoaded ? "enabled; skipping trainer FPS hooks and limiter" : "disabled; trainer FPS feature available");
	// Preserve the saved preference; compatibility only disables this session.
	customFpsEnabled = !mgsFpsUnlockLoaded && fontManager.IsFpsLimitEnabled();
	fpsLimitInput = committedFpsLimit = fontManager.GetFpsLimit();
	fpsTargetOverride.store(customFpsEnabled ? committedFpsLimit : -1, std::memory_order_relaxed);

	MH_STATUS status = TRAINER_LOG_STATUS("MH_Initialize", MH_Initialize());
	if (status != MH_OK)
		return 1;
	auto fail = []() {
		deactivate_All();
		TRAINER_LOG_STATUS("MH_DisableHook", MH_DisableHook(MH_ALL_HOOKS));
		TrainerInputCapture::Shutdown();
		TRAINER_LOG_STATUS("MH_Uninitialize", MH_Uninitialize());
		return 1;
	};

	if (!TRAINER_LOG_BOOL("get_present_pointer", get_present_pointer()))
		return fail();

	void* gameAllocatorTarget = reinterpret_cast<void*>(TRAINER_LOG_BOOL("Supporting signature lookup", FindAob("48 89 5C 24 18 48 89 6C 24 20 56 57 41 57 48 83 EC 60 45 33 FF 49 8B F0")));
	void* stageRecordLookupTarget = reinterpret_cast<void*>(TRAINER_LOG_BOOL("Supporting signature lookup", FindAob("48 83 EC 28 E8 ?? ?? ?? ?? 48 85 C0 75 05 48 83 C4 28 C3 48 83 C0 14")));
	// Only the NPC spawner uses these two hooks: install both or neither.
	const bool spawnHooksReady = gameAllocatorTarget && stageRecordLookupTarget &&
		TRAINER_LOG_STATUS("MH_CreateHook HookGameAllocator", MH_CreateHook(gameAllocatorTarget, &HookGameAllocator, reinterpret_cast<void**>(&g_OriginalGameAllocator))) == MH_OK &&
		TRAINER_LOG_STATUS("MH_CreateHook HookStageRecordLookup", MH_CreateHook(stageRecordLookupTarget, &HookStageRecordLookup,
			reinterpret_cast<void**>(&g_OriginalStageRecordLookup))) == MH_OK &&
		TRAINER_LOG_STATUS("MH_EnableHook", MH_EnableHook(gameAllocatorTarget)) == MH_OK &&
		TRAINER_LOG_STATUS("MH_EnableHook", MH_EnableHook(stageRecordLookupTarget)) == MH_OK;
	if (!spawnHooksReady)
	{
		if (gameAllocatorTarget) MH_RemoveHook(gameAllocatorTarget);
		if (stageRecordLookupTarget) MH_RemoveHook(stageRecordLookupTarget);
		g_Available.npcSpawn = false;
	}

	// Keep the saved preference, but don't pace frames without the limiter hooks.
	if (!g_Available.fpsLimit)
	{
		customFpsEnabled = false;
		fpsTargetOverride.store(-1, std::memory_order_relaxed);
	}
	LogUnavailableFeatures();

	if (TRAINER_LOG_STATUS("MH_CreateHook detour_present", MH_CreateHook(reinterpret_cast<void**>(p_present_target), TrainerRenderGate::Create(reinterpret_cast<void*>(p_present_target), reinterpret_cast<void*>(&detour_present), 3), reinterpret_cast<void**>(&p_present))) != MH_OK) {
		return fail();
	}

	TrainerInputCapture::EnsureInstalled(true);

	if (TRAINER_LOG_STATUS("MH_EnableHook", MH_EnableHook(p_present_target)) != MH_OK) {
		return fail();
	}

	TrainerLog::Ready();

    while (true)
	{
        TrainerLog::Heartbeat();
		if (GetAsyncKeyState(VK_MENU) & 0x8000 && GetAsyncKeyState(VK_END) & 0x8000)
		{
			Detach_ImGui = true;
			break;
		}
        Sleep(10);
	}
}


BOOL __stdcall DllMain(HINSTANCE hModule, DWORD dwReason, LPVOID lpReserved)
{
	if (dwReason == DLL_PROCESS_ATTACH)
	{
		dll_handle = hModule;
		HANDLE setupThread = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)main, NULL, 0, NULL);
		if (setupThread) CloseHandle(setupThread);
	}
	else if (dwReason == DLL_PROCESS_DETACH)
	{

	}
	return TRUE;
}
