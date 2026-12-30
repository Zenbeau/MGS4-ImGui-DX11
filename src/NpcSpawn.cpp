#define WIN32_LEAN_AND_MEAN
#include "NpcSpawn.h"
#include "TrainerFlight.h"
#include "TrainerLayout.h"
#include "TrainerLog.h"
#include "globals.h"
#include "../ext/MinHook/MinHook.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <type_traits>
#include <intrin.h>
#include <span>

uintptr_t FindAob(const char* pattern);
uintptr_t ReassembleRelativeTarget(uintptr_t instruction, size_t displacementOffset, size_t instructionLength);

namespace NpcSpawn
{
static uintptr_t playerStateSlot{}, runGclScriptAddress{}, registerActorAddress{}, restoreActorVitalsAddress{};
static bool pmcReady{}, octopusReady{};
using RunGclScript = int(__fastcall*)(uint8_t*, void*, uint32_t);

// NPC Spawner - GCL actor program hashes.
// An actor can only be spawned safely when its archive is loaded by the current stage.
enum class NpcProgramId : uint32_t
{
	DeleteSpawned = 0,
	TeleportToPlayer = 0xFFFFFFFF,
	RecoverDuel = 0xFFFFFFFE,
	MiddleEastMilitia = 0x1AD855,
	MiddleEastOperator = 0xCE46A1,
	MiddleEastPMC = 0x3E2D3E,
	SouthAmericaRebel = 0xABDA77,
	LaughingOctopusBeast = 0x2522E9,
	LaughingOctopusBeauty = 0x6EC99C,
	SouthAmericaPMC = 0xA64BBE,
	EasternEuropePMC = 0x83833E,
	RagingRavenBeast = 0x22E3D4,
	RagingRavenBeauty = 0xE8F653,
	CryingWolfBeast = 0x15D48F,
	CryingWolfBeauty = 0x2C14F8,
	Vamp = 0x0CC1D6,
	ScreamingMantisBeast = 0x909CEA,
	ScreamingMantisBeauty = 0x281DAE,
	LiquidOcelot = 0xBD54F2,
	HavenTrooper = 0xD0B817,
	EventHavenTrooper = 0x2E5617,
	EventPoweredSuitSoldier = 0xC4B5EB,
	D9 = 0x44D7AF,
};

struct NpcDefinition
{
	const char* act;
	const char* name;
	NpcProgramId programId;
	bool hasSpawnProfile;
};

static constexpr NpcDefinition g_NpcDefinitions[] =
{
	{ "Act 1 - Middle East", "Militia", NpcProgramId::MiddleEastMilitia, false },
	{ "Act 1 - Middle East", "Operator", NpcProgramId::MiddleEastOperator, false },
	{ "Act 1 - Middle East", "PMC (Middle East)", NpcProgramId::MiddleEastPMC, false },
	{ "Act 2 - South America", "Laughing Octopus (Beast)", NpcProgramId::LaughingOctopusBeast, true },
	{ "Act 2 - South America", "Laughing Octopus (Beauty)", NpcProgramId::LaughingOctopusBeauty, true },
	{ "Act 2 - South America", "Rebel", NpcProgramId::SouthAmericaRebel, true },
	{ "Act 2 - South America", "PMC (South America)", NpcProgramId::SouthAmericaPMC, true },
	{ "Act 3 - Eastern Europe", "PMC (Eastern Europe)", NpcProgramId::EasternEuropePMC, false },
	{ "Act 3 - Eastern Europe", "Raging Raven (Beast)", NpcProgramId::RagingRavenBeast, true },
	{ "Act 3 - Eastern Europe", "Raging Raven (Beauty)", NpcProgramId::RagingRavenBeauty, true },
	{ "Act 4 - Shadow Moses", "Crying Wolf (Beast)", NpcProgramId::CryingWolfBeast, true },
	{ "Act 4 - Shadow Moses", "Crying Wolf (Beauty)", NpcProgramId::CryingWolfBeauty, true },
	{ "Act 4 - Shadow Moses", "Vamp", NpcProgramId::Vamp, true },
	{ "Act 5 - Outer Haven", "Screaming Mantis (Beast)", NpcProgramId::ScreamingMantisBeast, true },
	{ "Act 5 - Outer Haven", "Screaming Mantis (Beauty)", NpcProgramId::ScreamingMantisBeauty, true },
	{ "Act 5 - Outer Haven", "Liquid Ocelot", NpcProgramId::LiquidOcelot, true },
	{ "Acts 1, 2, 4 and 5", "FROG Soldier", NpcProgramId::HavenTrooper, true },
	{ "Event / Other", "Event Haven Trooper", NpcProgramId::EventHavenTrooper, false },
	{ "Event / Other", "Powered Suit Soldier", NpcProgramId::EventPoweredSuitSoldier, false },
	{ "Event / Other", "Dwarf Gekko (D9)", NpcProgramId::D9, false },
};

enum class NpcSpawnStatus : uint32_t
{
	Idle,
	Queued,
	Running,
	WrongEncounter,
	InvalidRegistration,
	RegistryFull,
	IdentityInUse,
	Expired,
	Success,
	PlayerUnavailable,
	ActorCaptureFailed,
	ActorInitializationFailed,
	UnsupportedSpawnProfile,
	NothingToDelete,
	Deleted,
	DeletePending,
	SpawnLimitReached,
	EffectsUnlinked,
	NoClearGround,
	Teleported,
	NothingToTeleport,
	RenderCapacityLow,
	LiquidRecoveryRequested,
	NoDuelRecovery,
	SnakeRecoveryRequested,
	BothRecoveryRequested,
};

enum class Attitude : uint8_t { Hostile, Friendly, Passive };

static constexpr bool IsSoldier(NpcProgramId program)
{
	return program == NpcProgramId::HavenTrooper || program == NpcProgramId::SouthAmericaPMC ||
		program == NpcProgramId::SouthAmericaRebel;
}

struct Request
{
	NpcProgramId program;
	float distance;
	ULONGLONG deadline;
	Attitude attitude{};
};
static Request pending{};
static std::atomic<NpcSpawnStatus> status{NpcSpawnStatus::Idle};
static uint32_t nextId = static_cast<uint32_t>(GetTickCount64());

// Five 256-byte argument buffers, five 24-byte pending actions, and a
// separate follow-up action. The shared callback tables are immutable.
struct RavenActions
{
	uint8_t layers[5 * (0x100 + 0x18)]{};
	uint8_t followUp[0x18]{};
};

// Accessed only on the player update thread. Never infer ownership from
// an actor's class, stage, position or generated ID range.
namespace Boss { struct Point { float x, y, z; }; }
struct FrogPost
{
	uintptr_t cursor{};
	uint32_t path{};
	Boss::Point home{}, turn{};
	bool applied{};
};

struct SpawnRecord
{
	uint64_t handle;
	uintptr_t body, vtable;
	uint32_t identity;
	NpcProgramId program;
	bool retire{};
	struct {
		float x{}, y{}, z{};
		unsigned samples{};
	} stall{};
	RavenActions raven{};
	int liquidLife{}, liquidBaseline{};
	FrogPost post{};
	unsigned lethalSamples{};
	Attitude attitude{};
	bool alive{true};
};
static constexpr size_t MaxManagerSlots = 1024;
static constexpr size_t RegistrySize = 1024;
// All profiles share one budget. Engine table sizes above are scan bounds.
static constexpr unsigned SpawnLimit = 25;
static std::array<SpawnRecord, SpawnLimit> spawned{};
static size_t tracked{};
// One coherent snapshot for ImGui. Slot usage includes bodies waiting for
// cleanup, while the three living counts exclude them.
struct SpawnCounts
{
	uint8_t slots{}, hostile{}, friendly{}, passive{};
};
static_assert(SpawnLimit <= UINT8_MAX && std::atomic<SpawnCounts>::is_always_lock_free);
static std::atomic<SpawnCounts> spawnCounts{};

static void PublishSpawnCounts()
{
	SpawnCounts counts{static_cast<uint8_t>(tracked)};
	for (size_t i = 0; i < tracked; ++i)
	{
		const auto& r = spawned[i];
		if (r.retire || !r.alive) continue;
		switch (r.attitude)
		{
		case Attitude::Hostile: ++counts.hostile; break;
		case Attitude::Friendly: ++counts.friendly; break;
		case Attitude::Passive: ++counts.passive; break;
		}
	}
	spawnCounts.store(counts, std::memory_order_relaxed);
}

static unsigned TrackedCount() { return spawnCounts.load(std::memory_order_relaxed).slots; }

struct NativeCounts
{
	uint16_t hostile{}, friendly{}, neutral{}, valid{};
	int Total() const { return hostile + friendly + neutral; }
};
static_assert(std::atomic<NativeCounts>::is_always_lock_free);
static std::atomic<NativeCounts> nativeCounts{};
static void PublishNativeCounts();
static std::atomic<unsigned> removedCount{};
static std::atomic<unsigned> teleportedCount{}, teleportTotal{};
using TeleportMotion = void(__fastcall*)(uintptr_t, const float*);
static TeleportMotion teleportMotion{};
static thread_local bool actorThread{};
static bool retirementPending{};
using RequestDestroy = void(__fastcall*)(uint64_t);
static RequestDestroy requestDestroy{};

static constexpr bool IsBeauty(NpcProgramId program)
{
	return program == NpcProgramId::LaughingOctopusBeauty || program == NpcProgramId::RagingRavenBeauty ||
		program == NpcProgramId::CryingWolfBeauty || program == NpcProgramId::ScreamingMantisBeauty;
}

static constexpr bool IsBoss(NpcProgramId program)
{
	return program == NpcProgramId::LiquidOcelot ||
		program == NpcProgramId::ScreamingMantisBeast || program == NpcProgramId::CryingWolfBeast || program == NpcProgramId::Vamp ||
		program == NpcProgramId::RagingRavenBeast ||
		program == NpcProgramId::LaughingOctopusBeast || IsBeauty(program);
}

static constexpr unsigned TrainerLimit(NpcProgramId program)
{
	// The fight's original boss occupies one slot but is never trainer-owned.
	return IsBoss(program) ? SpawnLimit - 1 : SpawnLimit;
}

static void Remember(NpcProgramId program, uint32_t identity, uintptr_t body)
{
	actorThread = true;
	spawned[tracked++] = { *reinterpret_cast<const uint64_t*>(body + 0x10), body,
		*reinterpret_cast<const uintptr_t*>(body), identity, program };
}

static bool IsReadableRange(uintptr_t address, size_t size)
{
	if (!address || !size || size > UINTPTR_MAX - address) return false;
	const auto end = address + size;
	while (address < end)
	{
		MEMORY_BASIC_INFORMATION info{};
		if (!VirtualQuery(reinterpret_cast<void*>(address), &info, sizeof(info)) || info.State != MEM_COMMIT ||
			(info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
			!(info.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
				PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
		const auto next = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
		if (next <= address) return false;
		address = next;
	}
	return true;
}

static bool IsReadableCommittedAddress(uintptr_t address) { return IsReadableRange(address, 1); }

namespace Compatibility
{
	// Set once during installation. UI and gameplay consume the same immutable result.
	static const char* const NotInstalled = "NPC spawner unavailable. Check the movement hook and trainer log.";
	static const char* coreIssue = NotInstalled;
	static const char* issues[IM_ARRAYSIZE(g_NpcDefinitions)]{};
	static const char* changedBuild{};
	static uintptr_t codeBegin{}, codeEnd{}, imageEnd{};
	static const char* missing{};

	static const char* Issue(NpcProgramId id)
	{
		if (coreIssue) return coreIssue;
		for (size_t i = 0; i < IM_ARRAYSIZE(g_NpcDefinitions); ++i)
			if (g_NpcDefinitions[i].programId == id) return issues[i];
		return "Unregistered NPC profile.";
	}

	// Detect data-only/relinked builds as well as changed PE metadata. Hash the
	// file, since the loaded image contains relocations and active trainer hooks.
	static uint64_t FileFingerprint()
	{
		wchar_t path[1024]{};
		const auto length = GetModuleFileNameW(nullptr, path, _countof(path));
		if (!length || length >= _countof(path)) return 0;
		const auto file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
		if (file == INVALID_HANDLE_VALUE) return 0;
		uint64_t hash = 14695981039346656037ull;
		uint8_t buffer[32768];
		DWORD n{};
		for (;;)
		{
			if (!ReadFile(file, buffer, sizeof(buffer), &n, nullptr)) { hash = 0; break; }
			if (!n) break;
			for (DWORD i = 0; i < n; ++i) hash = (hash ^ buffer[i]) * 1099511628211ull;
		}
		CloseHandle(file);
		return hash;
	}

	static bool InspectGame()
	{
		if (!IsReadableRange(moduleBase, sizeof(IMAGE_DOS_HEADER))) return false;
		const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(moduleBase);
		if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return false;
		const auto pe = reinterpret_cast<const IMAGE_NT_HEADERS64*>(moduleBase + dos->e_lfanew);
		if (!IsReadableRange(reinterpret_cast<uintptr_t>(pe), sizeof(*pe)) ||
			pe->Signature != IMAGE_NT_SIGNATURE || pe->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return false;
		imageEnd = moduleBase + pe->OptionalHeader.SizeOfImage;
		const auto sections = IMAGE_FIRST_SECTION(pe);
		if (!IsReadableRange(reinterpret_cast<uintptr_t>(sections), sizeof(*sections) * pe->FileHeader.NumberOfSections)) return false;
		for (WORD i = 0; i < pe->FileHeader.NumberOfSections; ++i)
		{
			if (std::memcmp(sections[i].Name, ".text", 6)) continue;
			codeBegin = moduleBase + sections[i].VirtualAddress;
			codeEnd = codeBegin + sections[i].Misc.VirtualSize;
			if (codeBegin >= codeEnd || codeEnd > imageEnd || !IsReadableRange(codeBegin, codeEnd-codeBegin)) return false;
			const auto hash = FileFingerprint();
			if (!hash) changedBuild = "Game file could not be verified.";
			else if (hash != 0x987B76B61EE01953ull || pe->FileHeader.TimeDateStamp != 0x6AE07392 ||
				pe->OptionalHeader.SizeOfImage != 0x23AA6000) changedBuild = "Game executable differs from the tested build.";
			TrainerLog::Write("NPC executable fingerprint=%016llX timestamp=%08X size=%u %s", hash,
				pe->FileHeader.TimeDateStamp, pe->OptionalHeader.SizeOfImage, changedBuild ? changedBuild : "verified");
			return true;
		}
		return false;
	}

	static bool Code(uintptr_t address) { return address >= codeBegin && address < codeEnd; }
	static bool Data(uintptr_t address, size_t size = sizeof(uintptr_t))
	{
		return address >= moduleBase && !Code(address) && address < imageEnd &&
			size <= imageEnd - address && IsReadableRange(address, size);
	}

	static bool Check(const char* label, bool valid)
	{
		TrainerLog::Write("NPC check [%s] %s", label, valid ? "OK" : "FAILED");
		if (!valid && !missing) missing = label;
		return valid;
	}

	static uintptr_t Signature(const char* label, const char* pattern)
	{
		const auto hit = FindAob(pattern); // Only a single .text match is accepted.
		return Check(label, Code(hit)) ? hit : 0;
	}

	// Optimized x64 functions may split into multiple unwind records. Walk
	// UNW_FLAG_CHAININFO to compare the parent routines, not adjacent ranges.
	static uintptr_t FunctionRoot(uintptr_t site)
	{
		if (!Code(site)) return 0;
		DWORD64 base{};
		auto fn = RtlLookupFunctionEntry(site, &base, nullptr);
		for (unsigned depth = 0; fn && base == moduleBase && depth < 16; ++depth)
		{
			const auto root = base + fn->BeginAddress;
			const auto info = base + fn->UnwindData;
			if (!Code(root) || !Data(info, 4)) return 0;
			const auto header = reinterpret_cast<const uint8_t*>(info);
			if (!((header[0] >> 3) & UNW_FLAG_CHAININFO)) return root;
			const auto parent = info + 4 + 2 * ((header[2] + 1u) & ~1u);
			if (!Data(parent, sizeof(RUNTIME_FUNCTION))) return 0;
			fn = reinterpret_cast<PRUNTIME_FUNCTION>(parent);
		}
		return 0;
	}

	static bool Together(uintptr_t a, uintptr_t b)
	{
		const auto root = FunctionRoot(a);
		return root && root == FunctionRoot(b);
	}

	// Some routines have near-identical siblings. Only accept one match
	// inside the previously identified x64 function. -1 marks a wildcard.
	static uintptr_t LocalSignature(const char* label, uintptr_t anchor, std::initializer_list<int> pattern)
	{
		DWORD64 base{};
		const auto fn = Code(anchor) ? RtlLookupFunctionEntry(anchor, &base, nullptr) : nullptr;
		uintptr_t found{};
		if (fn && base == moduleBase && Code(base + fn->BeginAddress) && Code(base + fn->EndAddress - 1) &&
			fn->EndAddress > fn->BeginAddress && pattern.size())
		{
			auto end = base + fn->EndAddress;
			// Include contiguous chained unwind ranges (e.g. Liquid's update
			// epilogue) only while they belong to the same parent routine.
			for (unsigned i = 0; i < 16 && Together(anchor, end); ++i)
			{
				DWORD64 nextBase{};
				const auto next = RtlLookupFunctionEntry(end, &nextBase, nullptr);
				if (!next || nextBase != base || base + next->BeginAddress != end ||
					base + next->EndAddress <= end || base + next->EndAddress > codeEnd) break;
				end = base + next->EndAddress;
			}
			if (pattern.size() > end - (base + fn->BeginAddress)) { Check(label, false); return 0; }
			const auto last = end - pattern.size();
			for (auto p = base + fn->BeginAddress; p <= last; ++p)
			{
				const auto bytes = reinterpret_cast<const uint8_t*>(p);
				if (!std::equal(pattern.begin(), pattern.end(), bytes,
					[](int want, uint8_t byte) { return want == -1 || want == byte; })) continue;
				if (found) { found = 0; break; }
				found = p;
			}
		}
		return Check(label, found != 0) ? found : 0;
	}

	// Accept only aligned, bounded field displacements in a matched instruction.
	static bool Field(uintptr_t instruction, size_t at, uint32_t& field, uint32_t low, uint32_t high, unsigned alignment = 8)
	{
		if (!Code(instruction) || codeEnd - instruction < at + 4) return false;
		uint32_t value{};
		std::memcpy(&value, reinterpret_cast<const void*>(instruction + at), sizeof(value));
		if (value < low || value > high || value % alignment) return false;
		field = value;
		return true;
	}
}
// Validate a complete dependency group before creating its first hook.
// A failed group rolls back only the hooks it owns, never a working sibling.
class HookGroup
{
	struct Entry { void* target; void* detour; void** original; };
	std::array<Entry, 10> entries{};
	size_t count{};
public:
	bool Add(void* target, void* detour, void** original)
	{
		if (!Compatibility::Code(reinterpret_cast<uintptr_t>(target)) || count == entries.size()) return false;
		entries[count++] = {target, detour, original};
		return true;
	}
	bool Commit(const char* name)
	{
		size_t created = 0, enabled = 0;
		MH_STATUS result = MH_OK;
		for (; created < count; ++created)
		{
			const auto& h = entries[created];
			result = MH_CreateHook(h.target, h.detour, h.original);
			if (result != MH_OK) break;
		}
		if (created == count)
		{
			for (; enabled < count; ++enabled)
			{
				result = MH_EnableHook(entries[enabled].target);
				if (result != MH_OK) break;
			}
		}
		if (enabled == count) return true;
		TrainerLog::Write("NPC hooks [%s] create=%zu enabled=%zu status=%d", name, created, enabled, int(result));
		while (created)
		{
			const auto& h = entries[--created];
			const auto removed = MH_RemoveHook(h.target);
			if (removed != MH_OK) TrainerLog::Write("NPC rollback [%s] status=%d", name, int(removed));
		}
		return false;
	}
};

using Compatibility::Signature;
using Compatibility::Field;
using Compatibility::Data;
using Compatibility::Code;
using Compatibility::Together;

namespace Layout
{
	static uint32_t octopusStats{}, beautyStats{}, vampStats{}, ravenStats{}, wolfStats{}, mantisStats{};
	static uint32_t beautyMode{}, beautyHud{}, beautyTimer{};
	static uint32_t mantisRig{}, mantisArms{}, mantisDolls{}, mantisEvents{};
	static uint32_t equipmentContext{}, patrolFlags{}, soldierStats{};
	static uint32_t squad{}, navigation{}, ravenFlags{};
	static uint32_t liquidStats{}, liquidBar{}, liquidPlayer{}, liquidActive{}, liquidEffects{}, liquidContact{};
}

struct ProcedureTable
{
	const uint32_t* offsets;
	uint32_t count;
	const uint8_t* code;
	const uint8_t* end;
};
static const ProcedureTable* procedures{};

static uint32_t Hash(const uint8_t* data, size_t size)
{
	uint32_t hash = 2166136261u;
	for (size_t i = 0; i < size; ++i)
		hash = (hash ^ data[i]) * 16777619u;
	return hash;
}

// Resolve scripts independently in the preview and game threads. Never cache
// pointers across a load. Procedure IDs are 1-based, with 24-bit offsets
// and no entry for the end of the last procedure.
struct StageScript
{
	ProcedureTable table{};
	size_t size{};
	bool Read()
	{
		if (!procedures || !IsReadableRange(reinterpret_cast<uintptr_t>(procedures), sizeof(table))) return false;
		table = *procedures;
		const auto base = reinterpret_cast<uintptr_t>(table.code);
		const auto end = reinterpret_cast<uintptr_t>(table.end);
		if (!table.offsets || !base || end <= base || end - base > 0x1000000 ||
			!table.count || table.count > 0x7FFF ||
			!IsReadableRange(reinterpret_cast<uintptr_t>(table.offsets), table.count * sizeof(uint32_t)) ||
			!IsReadableRange(base, end - base)) return false;
		size = end - base;
		for (unsigned i = 0; i < table.count; ++i)
			if (Offset(i) > Offset(i + 1)) return false;
		return true;
	}

	size_t Offset(unsigned i) const { return i == table.count ? size : table.offsets[i] & 0xFFFFFFu; }
	std::span<const uint8_t> Procedure(unsigned proc) const
	{
		if (!proc || proc > table.count) return {};
		const auto start = Offset(proc - 1), end = Offset(proc);
		if (end <= start || end > size) return {};
		return {table.code + start, end - start};
	}

	// Look for a typed GCL ID inside a single procedure, then verify the
	// complete block before copying any operands. Refuse duplicate matches,
	// including duplicates of the original at its old location.
	template<class Validate>
	const uint8_t* Find(uint32_t id, size_t key, size_t length, Validate valid) const
	{
		if (length < 4 || key > length - 4) return nullptr;
		const uint8_t tag[] = { 6, uint8_t(id), uint8_t(id >> 8), uint8_t(id >> 16) };
		const uint8_t* found = nullptr;
		unsigned candidates = 0;
		for (unsigned proc = 1; proc <= table.count; ++proc)
		{
			const auto bytes = Procedure(proc);
			if (bytes.size() < length) continue;
			// The type tag is common. Search on the first ID byte.
			const auto start = bytes.data() + key + 1;
			const auto limit = start + (bytes.size() - length) + 1;
			for (auto next = start; next < limit;)
			{
				const auto hit = static_cast<const uint8_t*>(std::memchr(next, tag[1], limit - next));
				if (!hit) break;
				next = hit + 1;
				const auto p = hit - 1;
				if (std::memcmp(p, tag, sizeof(tag))) continue;
				if (++candidates > 256) return nullptr;
				if (!valid(p - key)) continue;
				if (found) return nullptr;
				found = p - key;
			}
		}
		return found;
	}

	const uint8_t* Block(uint32_t id, size_t length, uint32_t hash, size_t key = 6) const
	{
		return Find(id, key, length, [=](const uint8_t* p) { return Hash(p, length) == hash; });
	}

	// Wolf has a unique run of seven empty procedures. An arbitrary empty
	// procedure is not a sufficient match for the replacement callbacks.
	uint16_t WolfNoop() const
	{
		unsigned run = 0;
		uint16_t first = 0;
		for (unsigned i = 1; i <= table.count; ++i)
		{
			const auto p = Procedure(i);
			run = p.size() == 2 && p[0] == 0x81 && !p[1] ? run + 1 : 0;
			if (run < 7) continue;
			if (first) return 0;
			first = static_cast<uint16_t>(i - 6);
		}
		return first;
	}
};

struct BossCommands
{
	const uint8_t* create{};
	const uint8_t* actions{};
	uint16_t noop{};
};

static const char* ResolveBossCommands(NpcProgramId profile, BossCommands& result)
{
	// IDs are stable across procedure renumbering. Sizes and hashes protect
	// the per-profile operand offsets used by the private command builders.
	struct Command { NpcProgramId program; unsigned length; uint32_t hash; unsigned key = 6; };
	static constexpr Command commands[] = {
		{NpcProgramId::LaughingOctopusBeast, 0xC30, 0x75196E42},
		{NpcProgramId::LaughingOctopusBeauty, 0x6B, 0xC142E954},
		{NpcProgramId::RagingRavenBeast, 0xD5, 0x8627075A},
		{NpcProgramId::RagingRavenBeauty, 0x5E, 0x364A9CC4},
		{NpcProgramId::CryingWolfBeast, 0x72B, 0x84DDFC52, 7},
		{NpcProgramId::CryingWolfBeauty, 0x69, 0x8B761FB9},
		{NpcProgramId::Vamp, 0x43, 0x4B4A968B},
		{NpcProgramId::ScreamingMantisBeast, 62, 0x42426C3F},
		{NpcProgramId::ScreamingMantisBeauty, 0x57, 0xF61E75F0},
		{NpcProgramId::LiquidOcelot, 0x5A, 0x7328D4DB},
	};
	StageScript script;
	if (!script.Read()) return "Stage procedure table unavailable or invalid.";
	for (const auto& cmd : commands)
	{
		if (cmd.program != profile) continue;
		result.create = script.Block(static_cast<uint32_t>(profile), cmd.length, cmd.hash, cmd.key);
		if (!result.create) return "Boss spawn command missing, changed or ambiguous.";
		if (profile == NpcProgramId::LaughingOctopusBeast)
		{
			result.actions = script.Block(0x3338D0, 0xA3, 0x29458E0C, 8);
			if (!result.actions) return "Octopus action script missing, changed or ambiguous.";
		}
		if (profile == NpcProgramId::LiquidOcelot)
		{
			// The duel can invoke its completion callback without a null check.
			for (unsigned i = 1; i <= script.table.count; ++i)
			{
				const auto p = script.Procedure(i);
				if (p.size() == 2 && p[0] == 0x81 && !p[1]) { result.noop = static_cast<uint16_t>(i); break; }
			}
			if (!result.noop) return "Liquid's empty callback is unavailable.";
		}
		if (profile == NpcProgramId::CryingWolfBeast)
		{
			result.noop = script.WolfNoop();
			if (!result.noop) return "Wolf callback procedures missing or ambiguous.";
		}
		return nullptr;
	}
	return "No verified stage command for this NPC.";
}

namespace Boss { struct Point; }
static bool MoveActor(uintptr_t body, const Boss::Point& spot);
static bool HasVitals(uintptr_t body, uintptr_t combatOffset, uintptr_t psycheOffset);
static bool CurrentStage(char (&name)[9]);

namespace Boss
{
	constexpr uint32_t Program = static_cast<uint32_t>(NpcProgramId::LaughingOctopusBeast);
	constexpr uint32_t StageIdentity = 0x04A663;
	constexpr uint32_t BeautyProgram = static_cast<uint32_t>(NpcProgramId::LaughingOctopusBeauty);
	constexpr uint32_t RavenBeautyProgram = static_cast<uint32_t>(NpcProgramId::RagingRavenBeauty);
	constexpr uint32_t WolfBeautyProgram = static_cast<uint32_t>(NpcProgramId::CryingWolfBeauty);
	constexpr uint32_t WolfBeautyIdentity = 0x3923CE;
	constexpr uint32_t MantisBeautyProgram = static_cast<uint32_t>(NpcProgramId::ScreamingMantisBeauty);
	// Octopus and Raven share the same ID. Always match the program too.
	constexpr uint32_t BeautyIdentity = 0xE10FCE;
	constexpr uint32_t VampProgram = static_cast<uint32_t>(NpcProgramId::Vamp);
	constexpr uint32_t VampIdentity = 0x0CC1D6;
	constexpr uint32_t LiquidProgram = static_cast<uint32_t>(NpcProgramId::LiquidOcelot);
	constexpr uint32_t LiquidIdentity = 0x210E8F;
	static uintptr_t liquidVtable{}, liquidCallback{};
	static uintptr_t* liquidOwner{};
	static float* liquidTimer{};

	constexpr uint32_t WolfProgram = static_cast<uint32_t>(NpcProgramId::CryingWolfBeast);
	constexpr uint32_t WolfIdentity = 0x0B3E68;
	constexpr uint32_t MantisProgram = static_cast<uint32_t>(NpcProgramId::ScreamingMantisBeast);
	constexpr uint32_t MantisIdentity = 0x018CBDF9;
	static bool mantisReady{};
	static uintptr_t mantisVtable{};
	static uintptr_t* mantisOwner{};
	static bool wolfReady{};
	static uintptr_t wolfVtable{};
	static thread_local uint32_t privateBarIdentity{};
	static thread_local uint64_t privateBarMarker{};
	constexpr uint32_t RavenProgram = static_cast<uint32_t>(NpcProgramId::RagingRavenBeast);
	constexpr uint32_t RavenIdentity = 0x9B51E7;
	static bool ravenReady{};
	static uintptr_t ravenVtable{};
	static bool vampReady{};
	static uintptr_t vampVtable{};
	static bool beautyReady{};
	static uintptr_t beautyVtable{};
	static uintptr_t ravenBeautyVtable{};
	static uintptr_t wolfBeautyVtable{};
	static uintptr_t mantisBeautyVtable{};
	using CreateHud = bool(__fastcall*)(uintptr_t, const char*);
	static CreateHud originalCreateHud{};
	static thread_local uint32_t creatingBeauty{};
	static thread_local uintptr_t creatingBeautyVtable{};
	struct RegistryEntry
	{
		uint32_t program, identity;
		uintptr_t next, handle;
	};
	static_assert(sizeof(RegistryEntry) == 0x18);
	static const RegistryEntry* registry{};
	static std::atomic<unsigned> countAfterSpawn{};
	static uintptr_t* stageActor{};
	static uint32_t* currentIdentity{};
	static uint32_t* gclResult{};
	static uintptr_t vtable{};
	using Destroy = void(__fastcall*)(uintptr_t);
	static Destroy originalDestroy{};
	using AttachChild = void(__fastcall*)(uintptr_t, uint64_t);
	static AttachChild attachChild{};
	using CreatePool = uint64_t(__fastcall*)(uint64_t);
	static CreatePool originalCreatePool{};
	static const uintptr_t* stagePool{};
	static thread_local uint64_t reusePool{};
	using CombatMessage = int64_t(__fastcall*)(uintptr_t, uint32_t, uint64_t);
	static CombatMessage originalCombatMessage{};
	static thread_local uint64_t combatOwner{};

	// The beast initializer sends 0x200015 to Snake. His combat component
	// stores that handle at +0x90 and queries it on subsequent hits, even
	// after the beast is gone. Keep it bound to the stage's original beast.
	static int64_t __fastcall HandleCombatMessage(uintptr_t combat, uint32_t message, uint64_t payload)
	{
		if (message == 0x200015 && combatOwner)
			payload = combatOwner;
		return originalCombatMessage(combat, message, payload);
	}

	// The initializer creates one global pool plus 32 independent workers.
	// All Octopus actions consult that same slot. Keep its original owner.
	static uint64_t __fastcall CreateStagePool(uint64_t owner)
	{
		return reusePool ? reusePool : originalCreatePool(owner);
	}

	static uint64_t StagePoolHandle(uintptr_t owner)
	{
		const auto pool = *stagePool;
		if (!pool || !IsReadableCommittedAddress(pool + 0x30) || !IsReadableCommittedAddress(pool + 0xB7) ||
			*reinterpret_cast<const uint64_t*>(pool + 0xB0) != *reinterpret_cast<const uint64_t*>(owner + 0x30))
			return 0;
		const auto handle = *reinterpret_cast<const uint64_t*>(pool + 0x30);
		return (handle & 0x000FFFFFFFFFFFFFull) == pool ? handle : 0;
	}

	// Octopus_InitializeModelEffects leaves four model users outside the
	// child list. Their updates and destructors both require the live model.
	// Give the engine ownership so its FIFO cleanup runs children first.
	static bool AttachModelEffects(uintptr_t node, uintptr_t body)
	{
		const uintptr_t models[] = { *reinterpret_cast<const uintptr_t*>(body + 0x540),
			*reinterpret_cast<const uintptr_t*>(body + 0x4D10) };
		const auto handles = reinterpret_cast<const uint64_t*>(body + 0x26648);
		if (!models[0] || !models[1]) return false;
		for (unsigned i = 0; i < 4; ++i)
		{
			const auto effect = handles[i] & 0x000FFFFFFFFFFFFFull;
			if (!effect || !IsReadableCommittedAddress(effect + 0x30) ||
				!IsReadableCommittedAddress(effect + 0x9F) ||
				*reinterpret_cast<const uint64_t*>(effect + 0x30) != handles[i] ||
				(*reinterpret_cast<const uint32_t*>(effect + 0x14) & 4) ||
				*reinterpret_cast<const uintptr_t*>(effect + (i < 2 ? 0x90 : 0x98)) != models[i % 2])
				return false;
		}
		for (unsigned i = 0; i < 4; ++i) attachChild(node, handles[i]);
		return true;
	}

	static uintptr_t ResolveNode(const RegistryEntry& entry)
	{
		const auto node = entry.handle & 0x000FFFFFFFFFFFFFull;
		return node && IsReadableCommittedAddress(node + 0x30) &&
			*reinterpret_cast<const uintptr_t*>(node + 0x30) == entry.handle ? node : 0;
	}

	// GCL_RegisterNamedActor uses a 10-bit index into this shared registry.
	static uintptr_t FindActor(uint32_t identity, uint32_t program = Program)
	{
		for (size_t i = 0; i < RegistrySize; ++i)
			if (registry[i].program == program && registry[i].identity == identity)
				return ResolveNode(registry[i]);
		return 0;
	}

	// Native cleanup clears the stage slot unconditionally, even for a duplicate.
	// Only restore a different, still registered stage owner.
	static void __fastcall DestroyActor(uintptr_t actor)
	{
		const auto owner = *stageActor;
		originalDestroy(actor);
		if (owner && actor != owner && !*stageActor && FindActor(StageIdentity) == owner)
			*stageActor = owner;
	}

	static bool InstallGclState()
	{
		// The shared identity is written by GCL_CreateNamedActor, independent of any boss.
		const auto identity = Signature("GCL.identity", "89 05 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B F0 E8 ?? ?? ?? ?? 8B C8 E8 ?? ?? ?? ?? FF D7 48 83 F8 02 72 ?? 44 8B C5");
		const auto result = Signature("GCL.result", "48 63 8C 24 D0 00 00 00 48 03 CB 89 05 ?? ?? ?? ?? 48 85 C9 0F 85");
		if (!identity || !result) return false;
		currentIdentity = reinterpret_cast<uint32_t*>(ReassembleRelativeTarget(identity, 2, 6));
		gclResult = reinterpret_cast<uint32_t*>(ReassembleRelativeTarget(result + 11, 2, 6));
		return currentIdentity != gclResult && Data(reinterpret_cast<uintptr_t>(currentIdentity), 4) &&
			Data(reinterpret_cast<uintptr_t>(gclResult), 4);
	}

	static bool InstallRegistry()
	{
		const auto entries = Signature("Boss.registry", "44 89 40 1C 4C 8D 35 ?? ?? ?? ?? 48 89 48 60 33 C0");
		attachChild = reinterpret_cast<AttachChild>(Signature("Boss.attachChild", "48 83 EC 28 4C 8B D1 48 85 D2 0F 84 ?? ?? ?? ?? 4C 8B CA 48 B8 FF FF FF FF FF FF 0F 00 4C 23 C8 74 21 49 39 51 30 74 1B"));
		if (!entries || !attachChild) return false;
		registry = reinterpret_cast<const RegistryEntry*>(ReassembleRelativeTarget(entries + 4, 3, 7));
		return Data(reinterpret_cast<uintptr_t>(registry), RegistrySize * sizeof(RegistryEntry));
	}

	static bool InstallOctopus(HookGroup& hooks)
	{
		const auto store = Signature("Octopus.owner", "48 8B 6C 24 30 48 89 1D ?? ?? ?? ?? 48 8B 5C 24 48 48 83 C4 20 5F C3");
		const auto ctor = Signature("Octopus.constructor", "48 83 EC 20 48 8B D9 E8 ?? ?? ?? ?? 90 48 8D 05 ?? ?? ?? ?? 48 89 03 33 FF 48 89 BB B0 42 00 00 48 89 BB B8 42 00 00");
		const auto cleanup = Signature("Octopus.destroy", "40 53 48 83 EC 20 48 8B D9 48 8B 89 90 00 00 00 48 85 C9 74 31 E8 ?? ?? ?? ?? 48 8B 8B 90 00 00 00");
		const auto pool = Signature("Octopus.pool", "48 89 5C 24 18 48 89 6C 24 20 56 48 83 EC 20 48 8B E9 48 BB 00 00 00 7F 00 00 00 09 48 8B D3 B9 A0 26 01 00");
		const auto combat = Signature("Octopus.combat", "48 83 EC 28 8D 82 EB FF DF FF 83 F8 06 77 ?? 4C 8D 15 ?? ?? ?? ?? 45 8B 8C 82 ?? ?? ?? ?? 4D 03 CA 41 FF E1 4C 89 81 90 00 00 00");
		const auto slot = Signature("Octopus.poolOwner", "48 8D 9E 90 00 00 00 BF 20 00 00 00 48 89 35 ?? ?? ?? ?? 48 8B D5 48 8B CB E8");
		if (!combat || !Together(pool, slot) || !store || !ctor || !cleanup) return false;
		stagePool = reinterpret_cast<const uintptr_t*>(ReassembleRelativeTarget(slot + 12, 3, 7));
		stageActor = reinterpret_cast<uintptr_t*>(ReassembleRelativeTarget(store + 5, 3, 7));
		vtable = ReassembleRelativeTarget(ctor + 13, 3, 7);
		if (!Data(reinterpret_cast<uintptr_t>(stagePool)) || !Data(reinterpret_cast<uintptr_t>(stageActor)) ||
			!Data(vtable)) return false;
		auto target = reinterpret_cast<void*>(cleanup);
		auto poolTarget = reinterpret_cast<void*>(pool);
		auto combatTarget = reinterpret_cast<void*>(combat);
		return hooks.Add(combatTarget, &HandleCombatMessage, reinterpret_cast<void**>(&originalCombatMessage)) &&
			hooks.Add(poolTarget, &CreateStagePool, reinterpret_cast<void**>(&originalCreatePool)) &&
			hooks.Add(target, &DestroyActor, reinterpret_cast<void**>(&originalDestroy));
	}

	// The Beauty factory creates a global countdown and a boss health bar.
	// Leave both with the original. A null bar falls back to the stage HUD
	// in A70F00/A70F50, so use a mismatched generation on the live node.
	static bool __fastcall CreateBeautyHud(uintptr_t body, const char* label)
	{
		if (!creatingBeauty || *reinterpret_cast<const uintptr_t*>(body) != creatingBeautyVtable ||
			*reinterpret_cast<const uint32_t*>(body + 0x18) != creatingBeauty)
			return originalCreateHud(body, label);
		const auto handle = *reinterpret_cast<const uint64_t*>(body + 0x10);
		*reinterpret_cast<uint64_t*>(body + Layout::beautyHud) = handle ^ (1ULL << 63);
		*reinterpret_cast<uint64_t*>(body + Layout::beautyTimer) = 0;
		return true;
	}

	static bool InstallBeauty(HookGroup& hooks)
	{
		const auto mantisCtor = Signature("MantisBeauty.constructor", "48 8D 05 ?? ?? ?? ?? 48 89 06 4D 8B CE 48 89 9E 10 4A 00 00 BA 0A 30 77 00 48 89 9E 18 4A 00 00 41 B8 43 30 41 00");
		if (mantisCtor) mantisBeautyVtable = ReassembleRelativeTarget(mantisCtor, 3, 7);
		const auto wolfCtor = Signature("WolfBeauty.constructor", "48 8D 05 ?? ?? ?? ?? 48 89 06 4D 8B CE 48 89 9E 10 4A 00 00 BA 13 31 67 00 48 89 9E 18 4A 00 00 41 B8 43 30 41 00");
		if (wolfCtor) wolfBeautyVtable = ReassembleRelativeTarget(wolfCtor, 3, 7);
		const auto ravenCtor = Signature("RavenBeauty.constructor", "48 8D 05 ?? ?? ?? ?? 49 89 06 45 33 FF 4D 89 BE 38 4A 00 00 4D 89 BE 40 4A 00 00");
		if (ravenCtor) ravenBeautyVtable = ReassembleRelativeTarget(ravenCtor, 3, 7);
		const auto ctor = Signature("OctopusBeauty.constructor", "48 8D 05 ?? ?? ?? ?? 49 89 06 45 33 FF 4D 89 BE 20 4A 00 00 4D 89 BE 28 4A 00 00");
		auto hud = reinterpret_cast<void*>(Signature("Beauty.hud", "40 53 48 83 EC 20 48 8B 81 ?? ?? 00 00 48 8B D9 4C 8B C2 8B 90 20 03 00 00 8B 88 18 03 00 00 E8 ?? ?? ?? ?? 83 BB ?? ?? 00 00 FF 48 89 83 ?? ?? 00 00 74 ?? 48 C7 83 ?? ?? 00 00 00 00 00 00"));
		if (ctor) beautyVtable = ReassembleRelativeTarget(ctor, 3, 7);
		const auto start = reinterpret_cast<uintptr_t>(hud);
		if (!Field(start, 9, Layout::beautyStats, 0x4600, 0x4800) ||
			!Field(start, 38, Layout::beautyMode, 0x4700, 0x4900, 4) ||
			!Field(start, 46, Layout::beautyHud, 0x4800, 0x49F8) ||
			!Field(start, 55, Layout::beautyTimer, 0x4800, 0x49F8) ||
			Layout::beautyTimer != Layout::beautyHud + 8 || Layout::beautyMode <= Layout::beautyStats ||
			Layout::beautyHud <= Layout::beautyMode) return false;
		return hooks.Add(hud, &CreateBeautyHud, reinterpret_cast<void**>(&originalCreateHud));
	}

	static uint32_t OriginalId(uint32_t program)
	{
		if (program == LiquidProgram) return LiquidIdentity;
		if (program == MantisProgram) return MantisIdentity;
		if (program == MantisBeautyProgram) return MantisBeautyProgram; // Stage uses the program ID as the actor ID.
		if (program == WolfProgram) return WolfIdentity;
		if (program == WolfBeautyProgram) return WolfBeautyIdentity;
		if (program == RavenProgram) return RavenIdentity;
		return program == VampProgram ? VampIdentity : IsBeauty(static_cast<NpcProgramId>(program)) ? BeautyIdentity : StageIdentity;
	}

	static uintptr_t ActorVtable(uint32_t program)
	{
		if (program == LiquidProgram) return liquidVtable;
		if (program == MantisProgram) return mantisVtable;
		if (program == MantisBeautyProgram) return mantisBeautyVtable;
		if (program == WolfProgram) return wolfVtable;
		if (program == WolfBeautyProgram) return wolfBeautyVtable;
		if (program == RavenBeautyProgram) return ravenBeautyVtable;
		if (program == RavenProgram) return ravenVtable;
		return program == VampProgram ? vampVtable : program == BeautyProgram ? beautyVtable : program == Program ? vtable : 0;
	}

	static uintptr_t Body(uintptr_t node, uint32_t identity, uint32_t program)
	{
		const auto offset = program == WolfProgram ? 0x98 : 0x90;
		if (!node || !IsReadableCommittedAddress(node + offset + 7) ||
			*reinterpret_cast<const uint32_t*>(node + 0x1C) != identity)
			return 0;
		const auto body = *reinterpret_cast<const uintptr_t*>(node + offset);
		return body && IsReadableCommittedAddress(body + 0x1B) &&
			*reinterpret_cast<const uintptr_t*>(body) == ActorVtable(program) &&
			*reinterpret_cast<const uint32_t*>(body + 0x18) == identity ? body : 0;
	}

	// Vamp's native command binds four fight procedures. Only the stage
	// actor should run them or own the single health bar and aura.
	static thread_local uint32_t creatingVamp{};
	using CreateBar = uint64_t(__fastcall*)(int, int, const char*);
	static CreateBar originalCreateBar{};
	static Destroy originalDestroyVamp{};
	static uint64_t* vampAura{};
	static uint8_t* vampShared{};

	struct RavenCreation
	{
		uint32_t identity{};
		uint64_t handle{};
		bool skippedManager{};
	};
	static thread_local RavenCreation ravenCreation{};

	static uint64_t __fastcall CreateBossBar(int life, int psyche, const char* label)
	{
		if (privateBarIdentity && *currentIdentity == privateBarIdentity) return privateBarMarker;
		if (creatingVamp && *currentIdentity == creatingVamp) return 0;
		// Raven requires a nonzero bar to finish initialization. All HUD calls
		// validate the generation and ignore this marker instead of using bar 0
		// (which addresses the original). The node lives through body cleanup.
		if (ravenCreation.handle && *currentIdentity == ravenCreation.identity)
			return ravenCreation.handle ^ (1ULL << 63);
		return originalCreateBar(life, psyche, label);
	}

	static void __fastcall DestroyVamp(uintptr_t node)
	{
		const auto body = *reinterpret_cast<const uintptr_t*>(node + 0x90);
		// GV may already have unregistered the actor when cleanup runs.
		// Recognize our private HUD marker even after the record was pruned.
		if (!body || *reinterpret_cast<const uintptr_t*>(body) != vampVtable ||
			*reinterpret_cast<const uint32_t*>(body + 0x18) == VampIdentity ||
			(*reinterpret_cast<const uint64_t*>(body + 0x4670) !=
			 (*reinterpret_cast<const uint64_t*>(body + 0x10) ^ (1ULL << 63)) && !creatingVamp))
		{
			originalDestroyVamp(node);
			return;
		}
		// The release routine destroys the global aura unconditionally.
		const auto saved = *vampAura;
		*vampAura = 0;
		originalDestroyVamp(node);
		*vampAura = saved;
	}

	// RenderBuffer_AllocateSlot scans slots 1..1023. On exhaustion the game
	// writes through an invalid index before the caller can check for failure.
	struct RenderSlot
	{
		uint16_t tag;
		uint8_t padding[22];
	};
	static_assert(sizeof(RenderSlot) == 0x18);
	constexpr unsigned RenderSlotCount = 1023;
	constexpr unsigned RenderReserve = 128; // Headroom for combat and other effects this frame.
	constexpr unsigned RavenReserve = RenderReserve + 64;
	static const volatile RenderSlot* firstSlot{};
	static const volatile uint8_t* slotsInitialized{};
	static uintptr_t gravelReturn{};
	static const uint64_t* ravenManagerSlot{};
	using CreateFragment = uint64_t(__fastcall*)(const void*, float);
	static CreateFragment originalCreateFragment{};
	static std::atomic<unsigned> skippedGravel{};
	static std::atomic<unsigned> skippedRavenEmitters{}, skippedRavenGroups{};

	static unsigned FreeRenderSlots(unsigned stopAt = RenderSlotCount)
	{
		unsigned available = 0;
		for (unsigned i = 0; i < RenderSlotCount; ++i)
			if (firstSlot[i].tag == 0xFFFF && ++available >= stopAt) break;
		return available;
	}

	static bool UnderRenderPressure(unsigned& available, unsigned reserve = RenderReserve)
	{
		const bool ready = *slotsInitialized != 0;
		available = ready ? FreeRenderSlots(reserve + 1) : 0;
		return ready && available <= reserve;
	}

	static bool SkipRavenFragments(std::atomic<unsigned>& skipped, const char* kind)
	{
		const auto copies = TrackedCount();
		if (!copies || !ravenManagerSlot || !*ravenManagerSlot) return false;
		char stage[9]{};
		unsigned available{};
		if (!CurrentStage(stage) || std::memcmp(stage, "s03a70l", 8) ||
			!UnderRenderPressure(available, RavenReserve)) return false;
		const auto n = skipped.fetch_add(1, std::memory_order_relaxed) + 1;
		if ((n & (n - 1)) == 0)
			TrainerLog::Write("Raven fragment %s skipped=%u freeBuffers=%u tracked=%u", kind, n, available, copies);
		return true;
	}

	static uint64_t __fastcall CreateFragmentEmitter(const void* descriptor, float scale)
	{
		// Raven's impact gravel (+1044BD4) reaches this factory through
		// +497220, independently of the +D61F60 children. Check each emitter
		// before the factory increments its live count or allocates a model.
		if (SkipRavenFragments(skippedRavenEmitters, "emitters")) return 0;
		// Keep Vamp's guard restricted to its original gravel call site.
		if (reinterpret_cast<uintptr_t>(_ReturnAddress()) == gravelReturn)
		{
			char stage[9]{};
			unsigned available{};
			if (CurrentStage(stage) && !std::memcmp(stage, "s04a60l", 8) && UnderRenderPressure(available))
			{
				const unsigned count = skippedGravel.fetch_add(1, std::memory_order_relaxed) + 1;
				if ((count & (count - 1)) == 0)
					TrainerLog::Write("Vamp gravel skipped=%u freeBuffers=%u tracked=%u", count, available,
						TrackedCount());
				return 0;
			}
		}
		return originalCreateFragment(descriptor, scale);
	}

	// D61F60 emits up to four optional fragment actors. Each can request
	// several render slots. Skip the group before its first allocation when
	// combat needs the remaining space. Leave the parent update intact.
	using FragmentGroup = void(__fastcall*)(uintptr_t);
	static FragmentGroup originalFragmentGroup{};
	static void __fastcall CreateFragmentGroup(uintptr_t parent)
	{
		if (SkipRavenFragments(skippedRavenGroups, "groups")) return;
		originalFragmentGroup(parent);
	}

	static bool ResolveRenderSlots()
	{
		const auto slots = Signature("Render.slots", "80 3D ?? ?? ?? ?? 00 48 8D 05 ?? ?? ?? ?? 8B F1 48 8B FA B9 FF FF 00 00 75 ?? 4C 8B C0 41 B9 FF 03 00 00");
		if (!slots) return false;
		const auto first = ReassembleRelativeTarget(slots + 7, 3, 7);
		const auto initialized = ReassembleRelativeTarget(slots, 2, 7);
		if (!Data(first, 0x5FDD) || initialized != first + 0x5FDC ||
			!IsReadableCommittedAddress(initialized)) return false;
		firstSlot = reinterpret_cast<const volatile RenderSlot*>(first);
		slotsInitialized = reinterpret_cast<const volatile uint8_t*>(initialized);
		return true;
	}

	static bool InstallFragmentGuard(HookGroup& hooks)
	{
		const auto call = Signature("Render.fragment", "E8 ?? ?? ?? ?? 0F 28 05 ?? ?? ?? ?? 48 8D 95 20 01 00 00 48 8B C8 0F 29 85 20 01 00 00 E8 ?? ?? ?? ?? 48 83 C3 04 48 83 FB 08");
		if (!call) return false;
		const auto thunk = ReassembleRelativeTarget(call, 1, 5);
		if (!Code(thunk) ||
			*reinterpret_cast<const uint8_t*>(thunk) != 0xE9) return false;
		auto target = reinterpret_cast<void*>(ReassembleRelativeTarget(thunk, 1, 5));
		gravelReturn = call + 5;
		return hooks.Add(target, &CreateFragmentEmitter, reinterpret_cast<void**>(&originalCreateFragment));
	}

	static bool InstallBossBar(HookGroup& hooks)
	{
		const auto barCall = Signature("Boss.bar", "4C 8D 05 ?? ?? ?? ?? 8B 90 20 03 00 00 8B 88 18 03 00 00 E8 ?? ?? ?? ?? 48 89 87 70 46 00 00 48 85 C0 74 08 48 8B C8");
		if (!barCall) return false;
		auto bar = reinterpret_cast<void*>(ReassembleRelativeTarget(barCall + 19, 1, 5));
		return hooks.Add(bar, &CreateBossBar, reinterpret_cast<void**>(&originalCreateBar));
	}

	static bool InstallVamp(HookGroup& hooks)
	{
		const auto ctor = Signature("Vamp.constructor", "48 8D 05 ?? ?? ?? ?? 48 89 06 33 ED 89 AE DC 42 00 00 48 8D 8E 18 48 00 00");
		const auto shared = Signature("Vamp.shared", "89 2D ?? ?? ?? ?? 48 89 9E 58 46 00 00 89 BE 60 46 00 00 48 89 AE 10 4B 00 00");
		const auto aura = Signature("Vamp.aura", "48 83 EC 28 48 8B 05 ?? ?? ?? ?? 48 85 C0 74 ?? 48 89 5C 24 20 48 B9 FF FF FF FF FF FF 0F 00 48 8B D8 48 23 D9 48 39 43 30 75 ?? 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 39 83 D8 20 00 00 75 ?? 48 8B CB");
		const auto destroyRef = Signature("Vamp.destroy", "4C 8D 0D ?? ?? ?? ?? 48 89 74 24 38 4C 8D 05 ?? ?? ?? ?? 48 8B D7 4C 89 74 24 40 48 8B C8 E8 ?? ?? ?? ?? 48 8B F8 48 85 C0 0F 84 ?? ?? ?? ?? 48 8B 6B 30 45 33 C0 44 8B 35 ?? ?? ?? ?? BA B0 4C 00 00");
		if (!destroyRef || ReassembleRelativeTarget(destroyRef + 54, 3, 7) != reinterpret_cast<uintptr_t>(currentIdentity)) return false;
		const auto destroy = ReassembleRelativeTarget(destroyRef, 3, 7);
		if (!Code(destroy) || std::memcmp(reinterpret_cast<const void*>(destroy),
			"\x40\x53\x48\x83\xEC\x20\x48\x8B\xD9\x48\x8B\x89\x90\x00\x00\x00", 16)) return false;
		auto cleanup = reinterpret_cast<void*>(destroy);
		if (!ctor || !shared || !aura || !cleanup) return false;
		vampVtable = ReassembleRelativeTarget(ctor, 3, 7);
		vampShared = reinterpret_cast<uint8_t*>(ReassembleRelativeTarget(shared, 2, 6));
		vampAura = reinterpret_cast<uint64_t*>(ReassembleRelativeTarget(aura + 4, 3, 7));
		if (!Data(vampVtable) || !Data(reinterpret_cast<uintptr_t>(vampShared)) ||
			!Data(reinterpret_cast<uintptr_t>(vampAura))) return false;
		return hooks.Add(cleanup, &DestroyVamp, reinterpret_cast<void**>(&originalDestroyVamp));
	}

	static uintptr_t ActiveVampBody()
	{
		const auto node = FindActor(VampIdentity, VampProgram);
		const auto body = Body(node, VampIdentity, VampProgram);
		const auto aura = *vampAura & 0x000FFFFFFFFFFFFFull;
		return body && aura && IsReadableCommittedAddress(aura + 0x37) &&
			*reinterpret_cast<const uint64_t*>(aura + 0x30) == *vampAura &&
			*reinterpret_cast<const int*>(body + 0x4B60) == 1 &&
			*reinterpret_cast<const uint64_t*>(body + 0x10) == *reinterpret_cast<const uint64_t*>(node + 0x30) ? body : 0;
	}

	static bool VampActive()
	{
		const auto body = ActiveVampBody();
		return body && HasVitals(body, Layout::vampStats, 0x324);
	}

	static bool AttachVampEffects(uintptr_t node, uintptr_t body)
	{
		// The effect updates through the model slot even after the body is
		// freed. The accessory owns its own attachment link and releases it
		// in its destructor. Both must be unlinked before Vamp's model.
		const auto model = *reinterpret_cast<const uintptr_t*>(body + 0x540);
		if (!model) return false;
		for (const auto offset : { 0x4810, 0x4808 })
		{
			const auto handle = *reinterpret_cast<const uint64_t*>(body + offset);
			if (!handle) continue;
			const auto effect = handle & 0x000FFFFFFFFFFFFFull;
			if (!effect || effect == node || !IsReadableCommittedAddress(effect + 0xA7) ||
				*reinterpret_cast<const uint64_t*>(effect + 0x30) != handle) return false;
			if (offset == 0x4810)
			{
				if (*reinterpret_cast<const uintptr_t*>(effect + 0xA0) != body + 0x540) return false;
			}
			else
			{
				const auto data = *reinterpret_cast<const uintptr_t*>(effect + 0x90);
				if (!data || !IsReadableCommittedAddress(data + 0x1F) ||
					*reinterpret_cast<const uintptr_t*>(data + 0x18) != model) return false;
			}
			if (!(*reinterpret_cast<const uint32_t*>(effect + 0x14) & 4))
				attachChild(node, handle);
		}
		return true;
	}

	// s04a60l uses Y-up motion centers. Vamp's standing capsule has a
	// 450 radius and 850 half-height (motion +154 and +152 respectively).
	using TrainerFlight::SweepResult;
	static constexpr float VampRadius = 450.f, VampHalfHeight = 850.f;

	static SweepResult Trace(uintptr_t motion, Point from, Point to, float radius,
		TrainerFlight::Contact* contact = nullptr)
	{
		alignas(16) const float a[4]{ from.x, from.y, from.z, 1.f };
		alignas(16) const float b[4]{ to.x, to.y, to.z, 1.f };
		return TrainerFlight::SweepSphere(motion, a, b, radius, contact);
	}

	static bool ClearSpot(uintptr_t motion, float x, float z, float radius, float halfHeight, Point& spot)
	{
		const auto p = reinterpret_cast<const float*>(motion + 0x10);
		if (!(std::abs(x) < 1.e7f && std::abs(z) < 1.e7f && std::abs(p[1]) < 1.e7f)) return false;
		TrainerFlight::Contact floor{};
		if (Trace(motion, {x,p[1]+750.f,z}, {x,p[1]-1250.f,z}, radius, &floor) != SweepResult::Blocked ||
			!(floor.normalY >= .85f)) return false;
		// The contact point is the lower sphere's center.
		const float offset = halfHeight - radius;
		const float y = floor.height + offset + 12.f;
		if (!(std::abs(y - p[1]) <= 600.f)) return false;
		const Point center{x,y,z}, head{x,y+offset,z};
		const float start = (std::max)(p[1], y - 100.f);
		if (Trace(motion, {p[0],start,p[2]}, center, radius) != SweepResult::Clear ||
			(offset > 0.f && (Trace(motion, {p[0],start+offset,p[2]}, head, radius) != SweepResult::Clear ||
				Trace(motion, {x,y-offset,z}, head, radius) != SweepResult::Clear))) return false;
		spot = center;
		return true;
	}

	static bool FindFighterSpot(uintptr_t motion, float dx, float dz, Point& spot, uintptr_t moving = 0, uint32_t program = VampProgram)
	{
		const auto p = reinterpret_cast<const float*>(motion + 0x10);
		const float length = std::hypot(dx, dz);
		if (!std::isfinite(length) || length < .001f ||
			!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]) ||
			std::abs(p[0]) > 1.e7f || std::abs(p[1]) > (program == LiquidProgram ? 1.e7f : 30000.f) || std::abs(p[2]) > 1.e7f) return false;
		dx /= length;
		dz /= length;
		// A terrain sweep alone accepts the same point for every copy in
		// a burst. Include the original and earlier recoveries this tick.
		std::array<Point, SpawnLimit> occupied{};
		size_t used = 0;
		for (size_t i = 0; i < RegistrySize && used < occupied.size(); ++i)
		{
			const auto& entry = registry[i];
			if (entry.program != program || !entry.identity) continue;
			const auto body = Body(ResolveNode(entry), entry.identity, program);
			if (!body || body == moving) continue;
			const auto pos = reinterpret_cast<const float*>(body + 0x2D0);
			occupied[used++] = {pos[0],pos[1],pos[2]};
		}
		const auto available = [&](float x, float z) {
			for (size_t j = 0; j < used; ++j)
			{
				const float ax = x - occupied[j].x, az = z - occupied[j].z;
				if (std::abs(p[1] - occupied[j].y) < 1800.f && ax*ax + az*az < 1100.f*1100.f) return false;
			}
			return program == LiquidProgram ? ClearSpot(motion, x, z, 500.f, 900.f, spot) :
				ClearSpot(motion, x, z, VampRadius, VampHalfHeight, spot);
		};
		// Prefer the requested heading, then try either side and finally behind.
		constexpr float diagonal = .70710678f;
		constexpr float fan[][2] = {{1,0},{diagonal,diagonal},{diagonal,-diagonal},
			{0,1},{0,-1},{-diagonal,diagonal},{-diagonal,-diagonal},{-1,0}};
		const float reach = std::clamp(length, 1100.f, 5000.f);
		for (float range : { reach, 1500.f })
		{
			for (const auto& [forward, side] : fan)
			{
				const float x = p[0] + range * (forward * dx - side * dz);
				const float z = p[2] + range * (forward * dz + side * dx);
				if (available(x, z)) return true;
			}
			if (reach < 2000.f) break;
		}
		// Search an outer ring when nearby positions are occupied.
		for (unsigned i = 0; i < 20 && used; ++i)
		{
			const float angle = (i + .5f) * 6.2831853f / 20.f;
			if (available(p[0] + 4200.f * std::cos(angle), p[2] + 4200.f * std::sin(angle))) return true;
		}
		return false;
	}

	using RavenInit = int(__fastcall*)(uintptr_t);
	using RavenTick = int(__fastcall*)(uintptr_t, float);
	static RavenTick originalRavenTick{};
	static uint8_t* ravenLayers{};
	static uint8_t* ravenFollowUp{};

	// A queued action can be consumed on a later frame. ED3830 clears all
	// five layers at spawn, and EEAC70 expects layer 3 to still hold its
	// target pointer. Keep the original's requests live outside copy calls.
	struct RavenActionScope
	{
		RavenActions saved;
		RavenActions& copy;

		static void Read(RavenActions& actions)
		{
			std::memcpy(actions.layers, ravenLayers, sizeof(actions.layers));
			std::memcpy(actions.followUp, ravenFollowUp, sizeof(actions.followUp));
		}
		static void Write(const RavenActions& actions)
		{
			std::memcpy(ravenLayers, actions.layers, sizeof(actions.layers));
			std::memcpy(ravenFollowUp, actions.followUp, sizeof(actions.followUp));
		}
		explicit RavenActionScope(RavenActions& state) : copy(state)
		{
			Read(saved);
			Write(copy);
		}
		~RavenActionScope()
		{
			Read(copy);
			Write(saved);
		}
	};

	static int __fastcall UpdateRaven(uintptr_t body, float delta)
	{
		if (actorThread && tracked)
		{
			for (size_t i = 0; i < tracked; ++i)
			{
				auto& record = spawned[i];
				if (record.program != NpcProgramId::RagingRavenBeast || record.body != body ||
					record.handle != *reinterpret_cast<const uint64_t*>(body + 0x10) ||
					record.identity != *reinterpret_cast<const uint32_t*>(body + 0x18)) continue;
				RavenActionScope actions(record.raven);
				return originalRavenTick(body, delta);
			}
		}
		return originalRavenTick(body, delta);
	}

	using RavenUnitFactory = uint64_t(__fastcall*)(uint32_t, int, const void*);
	using RavenBind = void(__fastcall*)(uintptr_t, uintptr_t);
	using RavenMessage = uint64_t(__fastcall*)(uintptr_t, uint32_t, void*);
	static RavenUnitFactory createRavenUnit{};
	static RavenBind bindRavenUnit{};
	static RavenMessage ravenMessage{};
	using RavenManager = uint64_t(__fastcall*)(uint32_t, uint64_t, uint32_t, const void*);
	static RavenInit originalRavenInit{};
	static RavenManager originalRavenManager{};

	static uintptr_t ActiveRavenBody(uintptr_t* encounter = nullptr)
	{
		if (!ravenReady) return 0;
		const auto node = FindActor(RavenIdentity, RavenProgram);
		const auto body = Body(node, RavenIdentity, RavenProgram);
		if (!body || !IsReadableCommittedAddress(body + 0x48CB) || !HasVitals(body, Layout::ravenStats, 0x31C)) return 0;
		const auto handle = *reinterpret_cast<const uint64_t*>(node + 0x30);
		const auto manager = *ravenManagerSlot;
		const auto owner = manager & 0x000FFFFFFFFFFFFFull;
		if (!owner || !IsReadableCommittedAddress(owner + 0x97) ||
			*reinterpret_cast<const uint64_t*>(owner + 0x30) != manager) return 0;
		const auto data = *reinterpret_cast<const uintptr_t*>(owner + 0x90);
		if (!data || !IsReadableCommittedAddress(data + 0x388B)) return 0;
		if (encounter) *encounter = data;
		return
			*reinterpret_cast<const uint64_t*>(data + 8) == manager &&
			*reinterpret_cast<const uint64_t*>(data + 0x30) == handle &&
			*reinterpret_cast<const uint64_t*>(body + 0x10) == handle &&
			*reinterpret_cast<const uint64_t*>(body + 0x43F0) &&
			!(*reinterpret_cast<const uint32_t*>(body + Layout::ravenFlags) & 0x30000) ? body : 0;
	}

	// E9D7F0 finishes the body before asking for the encounter manager.
	// A null manager exits before the four stage actors can be reparented.
	// Accept only that deliberate early exit for the exact copy in flight.
	static uint64_t __fastcall CreateRavenManager(uint32_t key, uint64_t owner, uint32_t count, const void* options)
	{
		if (ravenCreation.handle && owner == ravenCreation.handle && key == 0xF3C313)
		{
			ravenCreation.skippedManager = true;
			return 0;
		}
		return originalRavenManager(key, owner, count, options);
	}

	static int __fastcall InitializeRaven(uintptr_t node)
	{
		if (!ravenCreation.identity || *currentIdentity != ravenCreation.identity || ravenCreation.handle)
			return originalRavenInit(node);
		ravenCreation.handle = *reinterpret_cast<const uint64_t*>(node + 0x30);
		const auto result = originalRavenInit(node);
		const auto body = *reinterpret_cast<const uintptr_t*>(node + 0x90);
		const bool complete = result == -1 && ravenCreation.skippedManager && body &&
			*reinterpret_cast<const uintptr_t*>(body) == ravenVtable &&
			*reinterpret_cast<const uint64_t*>(body + 0x10) == ravenCreation.handle &&
			*reinterpret_cast<const uint64_t*>(body + 0x43F0) == (ravenCreation.handle ^ (1ULL << 63));
		ravenCreation.handle = 0;
		return complete ? 0 : result;
	}

	static bool InstallRaven(HookGroup& hooks)
	{
		auto group = reinterpret_cast<void*>(Signature("Raven.fragments", "48 8B C4 48 89 58 20 55 57 41 57 48 8D A8 48 FF FF FF 48 81 EC A0 01 00 00 44 0F 29 40 B8 45 33 FF 44 0F 29 50 98 48 8B D9"));
		if (!group) return false;
		auto tick = reinterpret_cast<void*>(Signature("Raven.tick", "40 57 48 83 EC 30 48 8B F9 0F 29 74 24 20 B9 02 00 00 00 48 89 5C 24 40 0F 28 F1 E8 ?? ?? ?? ?? 0F 28 CE 48 8B CF E8 ?? ?? ?? ?? 0F 28 CE 48 8B CF"));
		const auto reset = Signature("Raven.layerReset", "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 48 8D 3D ?? ?? ?? ?? BE 05 00 00 00 48 8D 1D ?? ?? ?? ?? BA 00 01 00 00 48 8B CB");
		const auto follow = Signature("Raven.followUp", "8B 05 ?? ?? ?? ?? 48 85 C9 74 17 0F 10 05 ?? ?? ?? ?? 0F 11 01 F2 0F 10 0D ?? ?? ?? ?? F2 0F 11 49 10");
		if (!tick || !reset || !follow) return false;
		const auto layers = ReassembleRelativeTarget(reset + 27, 3, 7);
		const auto next = ReassembleRelativeTarget(follow, 2, 6);
		if (!Data(layers, 0x5E8) || !next || ReassembleRelativeTarget(reset + 15, 3, 7) != layers + 0x500 ||
			next != layers + 0x5D0 || !IsReadableCommittedAddress(next + 0x17)) return false;
		ravenLayers = reinterpret_cast<uint8_t*>(layers);
		ravenFollowUp = reinterpret_cast<uint8_t*>(next);
		const auto unitCall = Signature("Raven.createUnit", "8B 4F 20 4C 8D 87 70 38 00 00 8B 97 88 38 00 00 81 C1 6F 4A 1B 00 4C 89 B4 24 A8 00 00 00 E8 ?? ?? ?? ?? 48 8B D8 48 85 C0");
		bindRavenUnit = reinterpret_cast<RavenBind>(Signature("Raven.bindUnit", "40 53 48 83 EC 20 48 8B DA E8 ?? ?? ?? ?? 41 B9 01 00 00 00 4C 8D 05 ?? ?? ?? ?? 48 8D 15 ?? ?? ?? ?? 48 8B CB 48 83 C4 20 5B E9"));
		ravenMessage = reinterpret_cast<RavenMessage>(Signature("Raven.message", "48 89 5C 24 08 57 48 83 EC 20 48 8B 99 90 00 00 00 49 8B F8 81 FA 1B 00 08 00 0F 87 ?? ?? ?? ?? 0F 84 ?? ?? ?? ?? 81 C2 FF FF F7 FF"));
		if (!unitCall || !bindRavenUnit || !ravenMessage || !attachChild) return false;
		createRavenUnit = reinterpret_cast<RavenUnitFactory>(ReassembleRelativeTarget(unitCall + 30, 1, 5));
		if (!Code(reinterpret_cast<uintptr_t>(createRavenUnit))) return false;
		const auto ctor = Signature("Raven.constructor", "48 89 5C 24 10 48 89 4C 24 08 57 48 83 EC 30 48 8B D9 E8 ?? ?? ?? ?? 90 48 8D 05 ?? ?? ?? ?? 48 89 03 33 FF 48 89 BB F0 43 00 00 48 89 BB E8 44 00 00");
		const auto manager = Signature("Raven.manager", "48 8B 15 ?? ?? ?? ?? 48 85 D2 74 27 48 B8 FF FF FF FF FF FF 0F 00 48 8B CA 48 23 C8 33 C0 48 39 51 30 48 0F 44");
		const auto call = Signature("Raven.managerFactory", "4C 8D 4D DF 44 8B C3 49 8B D7 B9 13 C3 F3 00 E8 ?? ?? ?? ?? 48 85 C0 0F 84 ?? ?? ?? ?? 48 8B D0");
		auto init = reinterpret_cast<void*>(Signature("Raven.initialize", "48 8B C4 55 53 56 57 41 54 41 55 41 56 41 57 48 8D 68 A1 48 81 EC D8 00 00 00 0F 29 70 A8 0F 29 78 98 48 8B F9"));
		if (!ctor || !manager || !call || !init) return false;
		ravenVtable = ReassembleRelativeTarget(ctor + 24, 3, 7);
		ravenManagerSlot = reinterpret_cast<const uint64_t*>(ReassembleRelativeTarget(manager, 3, 7));
		auto create = reinterpret_cast<void*>(ReassembleRelativeTarget(call + 15, 1, 5));
		if (!Data(ravenVtable) || !Data(reinterpret_cast<uintptr_t>(ravenManagerSlot))) return false;
		return hooks.Add(create, &CreateRavenManager, reinterpret_cast<void**>(&originalRavenManager)) &&
			hooks.Add(init, &InitializeRaven, reinterpret_cast<void**>(&originalRavenInit)) &&
			hooks.Add(tick, &UpdateRaven, reinterpret_cast<void**>(&originalRavenTick)) &&
			hooks.Add(group, &CreateFragmentGroup, reinterpret_cast<void**>(&originalFragmentGroup));
	}

	// Raven flies with an 800-radius, 1600-half-height capsule. Search above
	// Snake, testing the full vertical span and excluding occupied airspace.
	static bool RavenSpot(uintptr_t motion, float heading, float range, unsigned& candidate, Point& spot)
	{
		const auto player = reinterpret_cast<const float*>(motion + 0x10);
		while (candidate < 36)
		{
			const unsigned slot = candidate++;
			const unsigned ring = slot < 8 ? 0 : slot < 20 ? 1 : 2;
			const float angle = heading + 6.2831853f * (slot - (ring == 0 ? 0 : ring == 1 ? 8 : 20)) / (8 + 4 * ring);
			const float reach = range + 2500.f * ring;
			const float x = player[0] + reach * std::cos(angle), z = player[2] + reach * std::sin(angle);
			const float y = player[1] + 3500.f + ring * 800.f;
			if (!(std::abs(y) < 32767.f && std::abs(x) < 1.e7f && std::abs(z) < 1.e7f)) return false;
			if (Trace(motion, {x,y-800.f,z}, {x,y+800.f,z}, 850.f) != SweepResult::Clear) continue;
			spot = {x,y,z};
			return true;
		}
		return false;
	}

	// ED94B0 attaches the tracking actor at +C58 but leaves the model effect
	// at +C50 independent. Its update at 965354 reads the flight model even
	// after a copy is defeated. Link it before binding enables the effect.
	static bool AttachRavenEffect(uintptr_t child, uintptr_t unit)
	{
		const auto handle = *reinterpret_cast<const uint64_t*>(unit + 0xC50);
		if (!handle) return true; // The effect is optional in the native factory.
		const auto effect = handle & 0x000FFFFFFFFFFFFFull;
		if (!effect || effect == child || !IsReadableCommittedAddress(effect + 0x97) ||
			*reinterpret_cast<const uint64_t*>(effect + 0x30) != handle ||
			(*reinterpret_cast<const uint32_t*>(effect + 0x14) & 4)) return false;

		const auto data = *reinterpret_cast<const uintptr_t*>(effect + 0x90);
		const auto model = *reinterpret_cast<const uintptr_t*>(unit + 0x20);
		if (!model || !data || !IsReadableCommittedAddress(data + 0x67) ||
			*reinterpret_cast<const uintptr_t*>(data + 0x60) != model) return false;
		attachChild(child, handle);
		return *reinterpret_cast<const uintptr_t*>(child + 0x38) == effect &&
			*reinterpret_cast<const uintptr_t*>(effect + 0x40) == child;
	}

	// Procedure 344 spawns the flight unit in a separate command. That command
	// always targets the stage boss. Give this unit to the copy as a child so
	// cleanup follows its parent and the encounter's drone roster stays intact.
	static bool StartRaven(uintptr_t node, uintptr_t body, uint32_t identity, uintptr_t encounter)
	{
		const auto& gear = *reinterpret_cast<const uintptr_t*>(body + 0x42C8);
		if (gear) return false;
		const auto handle = createRavenUnit(identity ^ 0x800000,
			*reinterpret_cast<const int*>(encounter + 0x3888), reinterpret_cast<const void*>(encounter + 0x3870));
		const auto child = handle & 0x000FFFFFFFFFFFFFull;
		if (!child || !IsReadableCommittedAddress(child + 0x97) ||
			*reinterpret_cast<const uint64_t*>(child + 0x30) != handle) return false;
		attachChild(node, handle);
		const auto unit = *reinterpret_cast<const uintptr_t*>(child + 0x90);
		if (!unit || !IsReadableCommittedAddress(unit + 0xC57) ||
			*reinterpret_cast<const uint64_t*>(unit + 0x10) != handle ||
			!AttachRavenEffect(child, unit) ||
			*reinterpret_cast<const uintptr_t*>(unit + 0x5D8) ||
			*reinterpret_cast<const int*>(unit + 0x584) != 1) return false;
		bindRavenUnit(body, unit);
		// Flight transitions dereference the unit unconditionally at +EC6A16.
		if (gear != unit || *reinterpret_cast<const uintptr_t*>(unit + 0x5D8) != body) return false;
		ravenMessage(node, 0x370001, nullptr); // Reveal both models and start the native AI.
		return true;
	}

	static NpcSpawnStatus SpawnRaven(uint32_t identity, float x, float z, uintptr_t motion, unsigned registered)
	{
		uintptr_t encounter{};
		const auto owner = ActiveRavenBody(&encounter);
		if (!owner) return NpcSpawnStatus::WrongEncounter;
		const auto before = *slotsInitialized ? FreeRenderSlots() : 0u;
		if (before <= RavenReserve)
		{
			TrainerLog::Write("Raven spawn blocked freeBuffers=%u registered=%u", before, registered);
			return NpcSpawnStatus::RenderCapacityLow;
		}
		BossCommands commands{};
		if (ResolveBossCommands(NpcProgramId::RagingRavenBeast, commands)) return NpcSpawnStatus::UnsupportedSpawnProfile;
		const auto source = commands.create;
		const auto player = reinterpret_cast<const float*>(motion + 0x10);
		const float dx = x - player[0], dz = z - player[2];
		unsigned candidate = 0;
		Point point{};
		for (;;)
		{
			if (!RavenSpot(motion, std::atan2(dz, dx), std::clamp(std::hypot(dx, dz), 3600.f, 5000.f), candidate, point))
				return NpcSpawnStatus::NoClearGround;
			const auto close = [&](uintptr_t body) {
				const auto pos = reinterpret_cast<const float*>(body + 0x2D0);
				return std::abs(pos[1] - point.y) < 3400.f && std::hypot(pos[0] - point.x, pos[2] - point.z) < 2300.f;
			};
			if (!close(owner) && std::none_of(spawned.begin(), spawned.begin() + tracked, [&](const SpawnRecord& r) {
				return r.program == NpcProgramId::RagingRavenBeast && Body(FindActor(r.identity, RavenProgram), r.identity, RavenProgram) == r.body && close(r.body);
			})) break;
		}
		// Preserve the stage's difficulty parameters. Exclude procedure IDs
		// 346..353 and the unrelated stage commands following this actor.
		std::array<uint8_t, 0xA0> create{};
		std::memcpy(create.data(), source, 0x9E);
		create[1] = 0x9D;
		std::memcpy(create.data() + 0x0B, &identity, 3);
		const int32_t px = std::lround(point.x), pz = std::lround(point.z);
		const int16_t py = static_cast<int16_t>(std::lround(point.y));
		std::memcpy(create.data() + 0x56, &px, sizeof(px));
		std::memcpy(create.data() + 0x5B, &py, sizeof(py));
		std::memcpy(create.data() + 0x5E, &pz, sizeof(pz));
		// Remember fills this fixed slot before the scope saves the initial
		// requests. Never seed a new copy from a previous occupant.
		auto& initial = spawned[tracked].raven;
		initial = {};
		std::memset(initial.followUp, 0xFF, sizeof(int32_t));
		RavenActionScope actions(initial);
		const auto savedId = *currentIdentity, savedResult = *gclResult;
		ravenCreation = {identity};
		reinterpret_cast<RunGclScript>(runGclScriptAddress)(create.data(), nullptr, 0);
		ravenCreation = {};
		*currentIdentity = savedId;
		*gclResult = savedResult;
		const auto node = FindActor(identity, RavenProgram);
		const auto body = Body(node, identity, RavenProgram);
		if (!body || *reinterpret_cast<const uint64_t*>(body + 0x10) != *reinterpret_cast<const uint64_t*>(node + 0x30))
			return NpcSpawnStatus::ActorCaptureFailed;
		Remember(NpcProgramId::RagingRavenBeast, identity, body);
		const auto stats = *reinterpret_cast<const uintptr_t*>(body + Layout::ravenStats);
		if (!stats || !IsReadableCommittedAddress(stats + 0x323) || *reinterpret_cast<const int*>(stats + 0x314) <= 0 ||
			*reinterpret_cast<const int*>(stats + 0x31C) <= 0 || ActiveRavenBody() != owner ||
			!StartRaven(node, body, identity, encounter))
		{
			spawned[tracked - 1].retire = retirementPending = true;
			return NpcSpawnStatus::ActorInitializationFailed;
		}
		countAfterSpawn.store(registered + 1, std::memory_order_relaxed);
		TrainerLog::Write("Raven registered=%u id=%06X position=%d %d %d freeBuffers=%u -> %u",
			registered + 1, identity, px, py, pz, before, FreeRenderSlots());
		return NpcSpawnStatus::Success;
	}

	static NpcSpawnStatus SpawnVamp(uint32_t identity, float x, float y, float z, unsigned registered)
	{
		if (!VampActive()) return NpcSpawnStatus::WrongEncounter;
		BossCommands commands{};
		if (ResolveBossCommands(NpcProgramId::Vamp, commands)) return NpcSpawnStatus::UnsupportedSpawnProfile;
		const auto source = commands.create;
		// Keep the program and direction. Expand the short
		// position into literal 32-bit X/Z and 16-bit Y. Drop -r and -d.
		std::array<uint8_t, 0x35> create{};
		std::memcpy(create.data(), source, 0x0E);
		create[1] = 0x32;
		std::memcpy(create.data() + 0x0B, &identity, 3);
		create[0x0E] = 0x5D;
		create[0x0F] = 0x11;
		std::memcpy(create.data() + 0x10, source + 0x0F, 4);
		const int32_t px = std::lround(x), pz = std::lround(z);
		const int16_t py = static_cast<int16_t>(std::lround(y));
		create[0x14] = create[0x1C] = 0x09;
		create[0x19] = 0x01;
		std::memcpy(create.data() + 0x15, &px, sizeof(px));
		std::memcpy(create.data() + 0x1A, &py, sizeof(py));
		std::memcpy(create.data() + 0x1D, &pz, sizeof(pz));
		std::memcpy(create.data() + 0x21, source + 0x1B, 10);
		// The stage normally activates the hidden actor in a later command.
		constexpr uint8_t active[] = { 0x57, 'w', 0x94, 0x11, 0x3D, 0x01, 1, 0 };
		std::memcpy(create.data() + 0x2B, active, sizeof(active));

		// The constructor clears shared combat state on every invocation.
		std::array<uint8_t, 0xA4> saved{};
		std::memcpy(saved.data(), vampShared, saved.size());
		const auto savedId = *currentIdentity, savedResult = *gclResult;
		creatingVamp = identity;
		reinterpret_cast<RunGclScript>(runGclScriptAddress)(create.data(), nullptr, 0);
		creatingVamp = 0;
		*currentIdentity = savedId;
		*gclResult = savedResult;
		std::memcpy(vampShared, saved.data(), saved.size());
		const auto node = FindActor(identity, VampProgram);
		const auto body = Body(node, identity, VampProgram);
		if (!body || *reinterpret_cast<const uint64_t*>(body + 0x10) !=
			*reinterpret_cast<const uint64_t*>(node + 0x30)) return NpcSpawnStatus::ActorCaptureFailed;
		auto& bar = *reinterpret_cast<uint64_t*>(body + 0x4670);
		if (!bar) bar = *reinterpret_cast<const uint64_t*>(body + 0x10) ^ (1ULL << 63);
		if (!AttachVampEffects(node, body)) return NpcSpawnStatus::EffectsUnlinked;
		if (*reinterpret_cast<const int*>(body + 0x4B60) != 1 ||
			!*reinterpret_cast<const uintptr_t*>(body + Layout::vampStats) ||
			*reinterpret_cast<const int*>(body + 0x4B5C) || *reinterpret_cast<const int*>(body + 0x4B64) ||
			*reinterpret_cast<const int*>(body + 0x4B68) || *reinterpret_cast<const int*>(body + 0x4B6C))
		{
			TrainerLog::Write("Vamp setup incomplete id=%06X active=%d", identity,
				*reinterpret_cast<const int*>(body + 0x4B60));
			requestDestroy(*reinterpret_cast<const uint64_t*>(body + 0x10));
			return NpcSpawnStatus::ActorInitializationFailed;
		}
		Remember(NpcProgramId::Vamp, identity, body);
		countAfterSpawn.store(registered + 1, std::memory_order_relaxed);
		TrainerLog::Write("Vamp registered after spawn=%u", registered + 1);
		return NpcSpawnStatus::Success;
	}

	static uintptr_t ActiveBeauty(uint32_t program)
	{
		if (!beautyReady || Compatibility::Issue(static_cast<NpcProgramId>(program))) return 0;
		const auto beast = program == MantisBeautyProgram ? MantisProgram :
			program == WolfBeautyProgram ? WolfProgram : program == BeautyProgram ? Program : RavenProgram;
		if (FindActor(OriginalId(beast), beast)) return 0;
		const auto id = OriginalId(program);
		const auto node = FindActor(id, program);
		const auto body = Body(node, id, program);
		if (!body || !IsReadableRange(body, Layout::beautyTimer + 8) ||
			*reinterpret_cast<const uint64_t*>(body + 0x10) != *reinterpret_cast<const uint64_t*>(node + 0x30) ||
			*reinterpret_cast<const int*>(body + Layout::beautyMode) != 1 ||
			!*reinterpret_cast<const uint64_t*>(body + Layout::beautyHud)) return 0;
		const auto stats = *reinterpret_cast<const uintptr_t*>(body + Layout::beautyStats);
		return stats && IsReadableCommittedAddress(stats + 0x323) &&
			*reinterpret_cast<const int*>(stats + 0x314) > 0 &&
			*reinterpret_cast<const int*>(stats + 0x31C) > 0 ? body : 0;
	}

	static bool AttachBeautyEffects(uintptr_t node, uintptr_t body, NpcProgramId profile)
	{
		// All Beauties have two bone effects. Only Octopus has the overlay.
		// Wolf and Mantis share a model effect. Their accessories are native children.
		const auto model = *reinterpret_cast<const uintptr_t*>(body + 0x540);
		if (!model) return false;
		constexpr size_t offsets[] = { 0x4928, 0x4930, 0x4A50, 0x4958 };
		bool valid = true;
		for (const auto offset : offsets)
		{
			if (offset == 0x4A50 && profile != NpcProgramId::LaughingOctopusBeauty) continue;
			if (offset == 0x4958 && profile != NpcProgramId::CryingWolfBeauty &&
				profile != NpcProgramId::ScreamingMantisBeauty) continue;
			const auto handle = *reinterpret_cast<const uint64_t*>(body + offset);
			if (!handle) continue;
			const auto effect = handle & 0x000FFFFFFFFFFFFFull;
			// ModelEffect_UpdateFromOwner reads the address of the model slot.
			const auto source = offset == 0x4958 ? 0xA0 : offset == 0x4A50 ? 0x90 : 0xD0;
			const auto owner = offset == 0x4958 ? body + 0x540 : model;
			if (!effect || effect == node || !IsReadableCommittedAddress(effect) ||
				!IsReadableCommittedAddress(effect + source + 7) ||
				*reinterpret_cast<const uint64_t*>(effect + 0x30) != handle ||
				*reinterpret_cast<const uintptr_t*>(effect + source) != owner)
			{
				valid = false;
				continue;
			}
			if (!(*reinterpret_cast<const uint32_t*>(effect + 0x14) & 4))
			{
				attachChild(node, handle);
				if (*reinterpret_cast<const uintptr_t*>(effect + 0x40) != node) valid = false;
			}
		}
		return valid;
	}

	static NpcSpawnStatus SpawnBeauty(NpcProgramId profile, uint32_t identity, float x, float y, float z, unsigned registered)
	{
		const bool raven = profile == NpcProgramId::RagingRavenBeauty;
		const bool wolf = profile == NpcProgramId::CryingWolfBeauty;
		const bool mantis = profile == NpcProgramId::ScreamingMantisBeauty;
		const auto program = static_cast<uint32_t>(profile);
		// Use only the combat command. Wolf's proc 526 also has a hidden
		// transition actor and stores the time option before the callbacks.
		BossCommands commands{};
		if (ResolveBossCommands(profile, commands)) return NpcSpawnStatus::UnsupportedSpawnProfile;
		const auto source = commands.create;
		std::array<uint8_t, 0x48 + 1> create{};
		std::memcpy(create.data(), source, 0x0E);
		create[1] = 0x46;
		std::memcpy(create.data() + 0x0B, &identity, 3);
		// The transition's -w variable resets after the original appears.
		// A zero calls the hide routine and sets model flags 7 at +C7B02B.
		constexpr uint8_t active[] = { 0x57, 'w', 0x94, 0x11, 0x3D, 0x01, 1, 0 };
		std::memcpy(create.data() + 0x0E, active, sizeof(active));
		// Preserve vitality and the position option header, omitting story callbacks.
		if (mantis)
		{
			// Proc 560 has a short -p header. Expand it to the long form
			// for literal coordinates without losing the position option ID.
			std::memcpy(create.data() + 0x16, source + 0x0E, 0x0D);
			create[0x23] = 0x5D;
			std::memcpy(create.data() + 0x25, source + 0x1C, 4);
		}
		else if (wolf)
		{
			std::memcpy(create.data() + 0x16, source + 0x0E, 0x0D);
			std::memcpy(create.data() + 0x23, source + 0x32, 0x06);
		}
		else std::memcpy(create.data() + 0x16, source + (raven ? 0x14 : 0x17), 0x13);
		// The native position references three stage variables. Encode
		// literal X/Z (int32) and Y (int16) in the same format as Beast.
		create[0x24] = 0x11;
		const int32_t px = std::lround(x), pz = std::lround(z);
		const int16_t py = static_cast<int16_t>(std::lround(y));
		create[0x29] = create[0x31] = 0x09;
		create[0x2E] = 0x01;
		std::memcpy(create.data() + 0x2A, &px, sizeof(px));
		std::memcpy(create.data() + 0x2F, &py, sizeof(py));
		std::memcpy(create.data() + 0x32, &pz, sizeof(pz));
		if (wolf)
		{
			std::memcpy(create.data() + 0x36, source + 0x45, 0x0A);
			std::memcpy(create.data() + 0x40, source + 0x1B, 0x07);
		}
		else std::memcpy(create.data() + 0x36, source + (mantis ? 0x27 : raven ? 0x34 : 0x36), 0x11);

		const auto savedId = *currentIdentity, savedResult = *gclResult;
		creatingBeautyVtable = ActorVtable(program);
		creatingBeauty = identity;
		reinterpret_cast<RunGclScript>(runGclScriptAddress)(create.data(), nullptr, 0);
		creatingBeauty = 0;
		creatingBeautyVtable = 0;
		*currentIdentity = savedId;
		*gclResult = savedResult;
		const auto node = FindActor(identity, program);
		const auto body = Body(node, identity, program);
		if (!body || *reinterpret_cast<const uint64_t*>(body + 0x10) !=
			*reinterpret_cast<const uint64_t*>(node + 0x30)) return NpcSpawnStatus::ActorCaptureFailed;
		Remember(profile, identity, body);
		if (!AttachBeautyEffects(node, body, profile))
		{
			spawned[tracked - 1].retire = retirementPending = true;
			return NpcSpawnStatus::EffectsUnlinked;
		}
		if (*reinterpret_cast<const int*>(body + Layout::beautyMode) != 1 ||
			!*reinterpret_cast<const uintptr_t*>(body + 0x540) ||
			!*reinterpret_cast<const uintptr_t*>(body + Layout::beautyStats) ||
			*reinterpret_cast<const uint64_t*>(body + Layout::beautyHud) !=
				(*reinterpret_cast<const uint64_t*>(body + 0x10) ^ (1ULL << 63)) ||
			*reinterpret_cast<const uint64_t*>(body + Layout::beautyTimer))
		{
			spawned[tracked - 1].retire = retirementPending = true;
			return NpcSpawnStatus::ActorInitializationFailed;
		}
		countAfterSpawn.store(registered + 1, std::memory_order_relaxed);
		TrainerLog::Write("Beauty program=%06X registered=%u id=%06X", program, registered + 1, identity);
		return NpcSpawnStatus::Success;
	}

	// Both constructors require a nonzero HUD handle. Start with a mismatched
	// generation, then move the marker to the copy's own node after registration.
	static uint64_t RunWithPrivateBar(uint8_t* script, uintptr_t owner, uint32_t identity)
	{
		const auto savedId = *currentIdentity, savedResult = *gclResult;
		privateBarMarker = *reinterpret_cast<const uint64_t*>(owner + 0x10) ^ (1ULL << 63);
		privateBarIdentity = identity;
		reinterpret_cast<RunGclScript>(runGclScriptAddress)(script, nullptr, 0);
		privateBarIdentity = 0;
		*currentIdentity = savedId;
		*gclResult = savedResult;
		return privateBarMarker;
	}


	// The duel binds a single HUD, player model callback and timer. A copy
	// keeps its own model callback and never owns the player's callback.
	static CreateBar originalLiquidBar{};
	static uint64_t __fastcall CreateLiquidBar(int life, int psyche, const char* label)
	{
		if (privateBarIdentity && *currentIdentity == privateBarIdentity) return privateBarMarker;
		return originalLiquidBar(life, psyche, label);
	}

	static Destroy originalLiquidDestroy{}, originalLiquidUpdate{};

	struct ModelCallback { uintptr_t function, context; };
	static ModelCallback* PlayerBinding(uintptr_t body)
	{
		const auto player = *reinterpret_cast<const uintptr_t*>(body + Layout::liquidPlayer);
		if (!player || !IsReadableRange(player, 16)) return nullptr;
		const auto model = *reinterpret_cast<const uintptr_t*>(player + 8);
		if (!model || !IsReadableRange(model + 0xC8, 8)) return nullptr;
		const auto pair = *reinterpret_cast<ModelCallback* const*>(model + 0xC8);
		return IsReadableRange(reinterpret_cast<uintptr_t>(pair), sizeof(*pair)) ? pair : nullptr;
	}

	static uintptr_t ActiveLiquid()
	{
		if (Compatibility::Issue(NpcProgramId::LiquidOcelot)) return 0;
		const auto node = FindActor(LiquidIdentity, LiquidProgram);
		const auto body = Body(node, LiquidIdentity, LiquidProgram);
		if (!body || *liquidOwner != body || !IsReadableRange(body, Layout::liquidActive + 4) ||
			*reinterpret_cast<const uint64_t*>(body + 0x10) != *reinterpret_cast<const uint64_t*>(node + 0x30) ||
			*reinterpret_cast<const int*>(body + Layout::liquidActive) != 1 ||
			!HasVitals(body, Layout::liquidStats, 0x31C)) return 0;
		return body;
	}

	// Snake's duel controller caches the original contact in seven places.
	// The stage, HUD and actor registry must keep the original Liquid.
	using FindComponent = uintptr_t(__fastcall*)(uintptr_t, uint32_t);
	static FindComponent findComponent{};
	static void (__fastcall* originalDuelPlayer)(uintptr_t){};
	static uintptr_t duelVtable{};
	static std::atomic<bool> targetNearestLiquid{false};
	static const char* targetingIssue{};
	static constexpr uint32_t DuelComponent = 0xB7FED9;

	struct DuelLayer { uint32_t id, offset; };
	static constexpr DuelLayer duelLayers[]{
		{0x83F016,0x78}, {0xD4C03B,0x78}, {0xA140BA,0x90},
		{0x5EE935,0x78}, {0x91D4CA,0x78}, {0xDD785A,0x88}
	};

	// Only substitute a direction for the duel's facing calculations. The seven
	// native contacts also route combat messages and must never be retargeted.
	struct DuelAim
	{
		alignas(16) float original[4]{}, selected[4]{};
	};
	static thread_local const DuelAim* duelAim{};
	static uintptr_t firstFacingReturn{}, lastFacingReturn{};
	using DirectionAngles = void (__fastcall*)(float*, float*, const float*);
	static DirectionAngles originalDirectionAngles{};

	static bool AimDirection(uintptr_t pos, uintptr_t contact, float (&out)[4])
	{
		const auto p = reinterpret_cast<const float*>(pos);
		const auto q = reinterpret_cast<const float*>(*reinterpret_cast<const uintptr_t*>(contact + 8) + 0x10);
		const float x = q[0]-p[0], y = q[1]-p[1], z = q[2]-p[2];
		const float length = std::sqrt(x*x + y*y + z*z);
		if (!std::isfinite(length) || !(x*x + z*z > 0.01f)) return false;
		out[0] = x / length;
		out[1] = y / length;
		out[2] = z / length;
		return true;
	}

	static const float* FacingDirection(uintptr_t caller, const float* direction)
	{
		if (!duelAim || caller < firstFacingReturn || caller > lastFacingReturn) return direction;
		// Allow for the game's approximate reciprocal square root.
		for (int i = 0; i < 3; ++i)
			if (!(std::fabs(direction[i] - duelAim->original[i]) < 0.001f)) return direction;
		return duelAim->selected;
	}

	static void __fastcall DuelDirectionAngles(float* pitch, float* yaw, const float* direction)
	{
		originalDirectionAngles(pitch, yaw, FacingDirection(reinterpret_cast<uintptr_t>(_ReturnAddress()), direction));
	}

	static bool CanAimAtLiquid(uintptr_t player, uintptr_t expected)
	{
		const auto duel = findComponent(player, DuelComponent);
		if (!duel || *reinterpret_cast<const uintptr_t*>(duel) != duelVtable ||
			*reinterpret_cast<const uintptr_t*>(duel + 0x38) != player ||
			*reinterpret_cast<const uintptr_t*>(duel + 0x78) != expected) return false;
		for (unsigned j = 0; j < IM_ARRAYSIZE(duelLayers); ++j)
		{
			const auto layer = reinterpret_cast<const uintptr_t*>(duel + 0x98)[j];
			if (!layer || !IsReadableRange(layer, duelLayers[j].offset + sizeof(uintptr_t)) ||
				*reinterpret_cast<const uint32_t*>(layer + 0x40) != duelLayers[j].id ||
				*reinterpret_cast<const uintptr_t*>(layer + 0x38) != player ||
				*reinterpret_cast<const uintptr_t*>(layer + duelLayers[j].offset) != expected) return false;
			// Keep the native facing while Snake is reacting to a hit or grappling.
			if ((j == 2 || j == 3) && *reinterpret_cast<const uint32_t*>(layer + 0x50) != 1) return false;
		}
		return true;
	}

	static uintptr_t LiquidContact(uintptr_t body, uint32_t id, uint64_t handle)
	{
		if (!body || !handle || !IsReadableRange(body, Layout::liquidActive + 4) ||
			*reinterpret_cast<const uintptr_t*>(body) != liquidVtable ||
			*reinterpret_cast<const uint64_t*>(body + 0x10) != handle ||
			*reinterpret_cast<const uint32_t*>(body + 0x18) != id ||
			*reinterpret_cast<const int*>(body + Layout::liquidActive) != 1) return 0;
		const auto node = handle & 0x000FFFFFFFFFFFFFull;
		const auto contact = *reinterpret_cast<const uintptr_t*>(body + Layout::liquidContact);
		if (!IsReadableRange(node, 0x98) || *reinterpret_cast<const uint64_t*>(node + 0x30) != handle ||
			*reinterpret_cast<const uintptr_t*>(node + 0x90) != body ||
			(*reinterpret_cast<const uint32_t*>(node + 0x14) & 4) ||
			!IsReadableRange(contact, 0x40) || *reinterpret_cast<const uint32_t*>(contact) != 0x1000402 ||
			*reinterpret_cast<const uint32_t*>(contact + 4) != id ||
			*reinterpret_cast<const uintptr_t*>(contact + 8) != body + 0x2C0 ||
			*reinterpret_cast<const uint64_t*>(contact + 0x18) != handle ||
			*reinterpret_cast<const uintptr_t*>(contact + 0x38) != body) return 0;
		return contact;
	}

	static bool SelectNearestLiquid(uintptr_t player, DuelAim& aim)
	{
		char stage[9]{};
		if (!CurrentStage(stage) || std::strcmp(stage, "s05a50l")) return false;
		const auto owner = ActiveLiquid();
		if (!owner) return false;
		const auto original = LiquidContact(owner, LiquidIdentity, *reinterpret_cast<const uint64_t*>(owner + 0x10));
		if (!original || !CanAimAtLiquid(player, original)) return false;
		uintptr_t selected{};
		const auto control = *reinterpret_cast<const uintptr_t*>(player + 0x30);
		const auto pos = *reinterpret_cast<const uintptr_t*>(owner + Layout::liquidPlayer + 8);
		if (!control || pos != control + 0x70 || !IsReadableRange(pos, 12)) return false;
		const auto distanceSq = [pos](uintptr_t body) {
			const auto p = reinterpret_cast<const float*>(pos);
			const auto q = reinterpret_cast<const float*>(body + 0x2D0);
			const float x = p[0]-q[0], y = p[1]-q[1], z = p[2]-q[2];
			return x*x + y*y + z*z;
		};
		float best = distanceSq(owner);
		if (!std::isfinite(best)) return false;
		for (size_t i = 0; i < tracked; ++i)
		{
			const auto& copy = spawned[i];
			if (copy.program != NpcProgramId::LiquidOcelot || copy.retire || copy.liquidLife <= 0 ||
				copy.body == owner || copy.identity == LiquidIdentity) continue;
			const auto contact = LiquidContact(copy.body, copy.identity, copy.handle);
			if (!contact || *reinterpret_cast<const uintptr_t*>(copy.body + Layout::liquidPlayer + 8) != pos) continue;
			const auto d = distanceSq(copy.body);
			if (d < best && HasVitals(copy.body, Layout::liquidStats, 0x31C))
			{
				best = d;
				selected = contact;
			}
		}
		return selected && AimDirection(pos, original, aim.original) && AimDirection(pos, selected, aim.selected);
	}

	static void __fastcall UpdateDuelPlayer(uintptr_t player)
	{
		const auto previous = duelAim;
		DuelAim aim{};
		duelAim = nullptr;
		if (targetNearestLiquid.load(std::memory_order_relaxed) && actorThread && tracked &&
			SelectNearestLiquid(player, aim))
			duelAim = &aim;
		__try { originalDuelPlayer(player); }
		__finally { duelAim = previous; }
	}

	static bool ResolveDuelController()
	{
		const auto lookup = Signature("Liquid.findComponent", "45 85 C0 74 08 41 8B D0 E8 ?? ?? ?? ?? 4C 8B C0 48 8B D7 48 8B CB 48 8B 5C 24 30 48 83 C4 20 5F E9");
		const auto contact = Signature("Liquid.contact", "4C 89 7D 38 49 89 AF ?? ?? 00 00 48 8B 6C 24 58 48 83 C4 30 41 5F 41 5E 5F C3");
		const auto controller = Signature("Liquid.duelController", "48 8D 0D ?? ?? ?? ?? 48 89 0B 48 8D 0D ?? ?? ?? ?? 89 53 70 8D 57 01 4C 89 43 78 44 8D 47 20 48 89 7B 60 48 89 7B 68");
		if (!lookup || !controller || !Field(contact, 7, Layout::liquidContact, 0xA00, 0xC80)) return false;
		const auto component = ReassembleRelativeTarget(lookup + 8, 1, 5);
		if (!Code(component)) return false;
		duelVtable = ReassembleRelativeTarget(controller, 3, 7);
		if (!Data(duelVtable)) return false;
		findComponent = reinterpret_cast<FindComponent>(component);
		return true;
	}

	static bool InstallLiquidTargeting(HookGroup& hooks)
	{
		const auto tickSite = Signature("Liquid.playerUpdate", "E8 ?? ?? ?? ?? 48 8B CB 84 C0 75 0A 48 83 C4 20 5B E9 ?? ?? ?? ?? 48 83 C4 20 5B E9 ?? ?? ?? ?? 48 83 C4 20 5B C3");
		const auto angles = Signature("Liquid.aimAngles", "48 81 EC 88 00 00 00 F3 41 0F 6F 08 0F 29 74 24 70 0F 57 F6 66 0F 70 C1 55 0F 29 7C 24 60");
		const auto stance = Signature("Liquid.faceOpponent", "E8 ?? ?? ?? ?? 48 8B 8B 88 00 00 00 E8 ?? ?? ?? ?? 0F B7 87 68 0F 00 00 98 05 FF 7F 00 00");
		if (!stance) return false;
		const auto face = ReassembleRelativeTarget(stance + 12, 1, 5);
		const auto first = Compatibility::LocalSignature("Liquid.faceYaw", face,
			{0xE8,-1,-1,-1,-1,0xF3,0x0F,0x10,0x44,0x24,0x50,0xF3,0x0F,0x59,0x05,-1,-1,-1,-1,0x0F,0x28,0x74,0x24,0x30,0xF3,0x0F,0x2C,0xC0,0x66,0x89,0x83,0x6A,0x0F,0,0});
		const auto last = Signature("Liquid.comboFacing", "E8 ?? ?? ?? ?? F3 0F 10 45 6F 45 8B CE F3 0F 59 05 ?? ?? ?? ?? 45 33 C0 33 D2 F3 0F 2C C0 66 89 83 6A 0F 00 00");
		if (!tickSite || !Code(angles) || !first || last <= first || last - first > 0x20000 ||
			ReassembleRelativeTarget(first, 1, 5) != angles || ReassembleRelativeTarget(last, 1, 5) != angles) return false;
		firstFacingReturn = first + 5;
		lastFacingReturn = last + 5;
		const auto tick = ReassembleRelativeTarget(tickSite + 17, 1, 5);
		if (!Code(tick) || !hooks.Add(reinterpret_cast<void*>(angles), &DuelDirectionAngles,
			reinterpret_cast<void**>(&originalDirectionAngles))) return false;
		return hooks.Add(reinterpret_cast<void*>(tick), &UpdateDuelPlayer, reinterpret_cast<void**>(&originalDuelPlayer));
	}

	// One manual request can cover three consecutive waits. The native
	// ending handler consumes each motion result, queues the next animation
	// and advances its own step. Never write the step or call the script.
	struct EndingRequest
	{
		uintptr_t owner, handle;
		uint32_t next, ticks;
	};
	static EndingRequest endingRequest{};

	static void __fastcall DestroyLiquid(uintptr_t node)
	{
		const auto owner = *liquidOwner;
		const bool other = owner && owner != *reinterpret_cast<const uintptr_t*>(node + 0x90);
		if (endingRequest.owner && endingRequest.owner == *reinterpret_cast<const uintptr_t*>(node + 0x90))
			endingRequest = {};
		originalLiquidDestroy(node);
		// The native destructor clears this slot even when deleting another node.
		if (other && !*liquidOwner && Body(FindActor(LiquidIdentity, LiquidProgram), LiquidIdentity, LiquidProgram) == owner)
			*liquidOwner = owner;
	}

	// Ordinary punches, scripted strikes and psyche damage take different
	// paths. Count the net loss on either side of the update, then restore
	// the native baseline so the copy cannot trip the duel's phase gates.
	static void CountLiquidDamage(SpawnRecord& r)
	{
		const auto stats = *reinterpret_cast<const uintptr_t*>(r.body + Layout::liquidStats);
		if (!stats || r.retire) return;
		auto& life = *reinterpret_cast<int*>(stats + 0x314);
		if (life >= r.liquidBaseline) return;
		const auto damage = r.liquidBaseline - (std::max)(0, life);
		r.liquidLife -= damage;
		life = r.liquidBaseline;
		if (r.liquidLife <= 0) r.retire = retirementPending = true;
		TrainerLog::Write("Liquid copy %06X hit=%d remaining=%d", r.identity, damage, r.liquidLife);
	}

	struct LiquidStance
	{
		uintptr_t enter{}, finish{}, idle{};
	};
	static LiquidStance liquidStance{};

	static bool InstallLiquidRecovery()
	{
		const auto enter = Signature("Liquid.stance", "40 53 48 83 EC 20 48 8B 02 4C 8D 0D ?? ?? ?? ?? F3 0F 10 05 ?? ?? ?? ?? 48 8B D9 BA 03 00 00 00 C7 40 48 FF FF FF FF 0F 2F 81 ?? ?? 00 00 76 ?? 44 8D 42 07 E8");
		const auto finish = Signature("Liquid.grabEnd", "48 83 EC 28 F6 81 E0 01 00 00 02 75 ?? 83 79 68 FF 74 ?? F6 41 70 01 74 ?? 48 8B 02 83 4A 20 01 BA 02 00 00 00 C7 40 48 03 00 00 00 E8 ?? ?? ?? ?? 48 8B 88 88 00 00 00 C7 41 48 0B 00 00 00");
		if (!enter || !finish || !Code(ReassembleRelativeTarget(enter + 52, 1, 5)) ||
			!Data(ReassembleRelativeTarget(enter + 9, 3, 7))) return false;
		liquidStance = {enter, finish};
		return true;
	}

	static bool InstallLiquidIdleRecovery()
	{
		const auto idle = Signature("Liquid.idleStance", "40 53 48 83 EC 20 48 8B 02 48 8B D9 C7 40 48 FF FF FF FF C7 81 DC 46 00 00 00 00 00 00 8B 89 E4 46 00 00 85 C9 74 ?? 83 E9 01 74 ?? 83 F9 01 75 ?? BA 03 00 00 00 44 8B C2 EB ?? 8B 8B E8 46 00 00");
		if (!idle || !Code(idle + 0x78) || *reinterpret_cast<const uint8_t*>(idle + 0x78) != 0xE8 ||
			ReassembleRelativeTarget(idle + 0x78, 1, 5) != ReassembleRelativeTarget(liquidStance.enter + 52, 1, 5))
			return false;
		liquidStance.idle = idle;
		return true;
	}

	static uintptr_t liquidHitWait{}, liquidHitDone{};

	static bool InstallLiquidHitRecovery()
	{
		const auto wait = Signature("Liquid.hitWait", "48 89 5C 24 08 57 48 83 EC 20 48 8B DA 48 8B F9 E8 ?? ?? ?? ?? 84 C0 74 ?? BA 02 00 00 00 48 8B CF E8 ?? ?? ?? ?? 83 E8 24 74 ?? 83 E8 02 74 ?? 83 F8 01 74 ??");
		const auto done = Signature("Liquid.hitDone", "48 89 5C 24 08 57 48 83 EC 20 48 81 7A 10 B8 0B 00 00 48 8B FA 48 8B D9 7C ?? 83 3D ?? ?? ?? ?? 00 74 ?? 83 B9 ?? ?? 00 00 02 C7 05");
		if (!wait || !done ||
			!Compatibility::LocalSignature("Liquid.combatResult", wait,
				{0x48,0x8B,0x03,0xC7,0x40,0x48,0,0,0,0,0x83,0x4B,0x20,1}) ||
			!Compatibility::LocalSignature("Liquid.hitResult", done,
				{0x48,0x8B,0x07,0x83,0x4F,0x20,1,0xC7,0x40,0x48,0,0,0,0})) return false;
		liquidHitWait = wait;
		liquidHitDone = done;
		return true;
	}

	// A copy enters round one even if the real duel is already in a later
	// round. Its synchronous 330091 would reset Snake's phase and HUD.
	using DuelMessage = uintptr_t(__fastcall*)(uintptr_t, uint32_t, uintptr_t);
	static DuelMessage originalDuelMessage{};
	static thread_local uint32_t updatingCopy{};
	static uintptr_t __fastcall HandleDuelMessage(uintptr_t duel, uint32_t message, uintptr_t payload)
	{
		if (updatingCopy && message >= 0x330091 && message <= 0x330098)
		{
			TrainerLog::Write("Liquid copy %06X suppressed duel message %06X", updatingCopy, message);
			return 0;
		}
		return originalDuelMessage(duel, message, payload);
	}

	static uintptr_t LiquidPhaseLayer(uintptr_t owner)
	{
		if (!owner || *reinterpret_cast<const uint32_t*>(owner + 0x34) != 5) return 0;
		const auto layers = *reinterpret_cast<const uintptr_t*>(owner + 0x38);
		if (!IsReadableRange(layers, 5 * 0x130)) return 0;
		const auto phase = layers + 0x130;
		return *reinterpret_cast<const uint32_t*>(phase + 0x128) == 0 &&
			*reinterpret_cast<const uintptr_t*>(phase + 0x88) == phase + 0xD8 ? phase : 0;
	}

	static bool LiquidFreeCombat(uintptr_t owner)
	{
		const auto layer = LiquidPhaseLayer(owner);
		if (!layer) return false;
		const auto action = *reinterpret_cast<const uint32_t*>(layer + 0xA4);
		return action >= 1 && action <= 3 &&
			*reinterpret_cast<const uint32_t*>(owner + 0x46D8) == action - 1 &&
			*reinterpret_cast<const uint32_t*>(layer + 0xCC) == action &&
			!(*reinterpret_cast<const uint32_t*>(layer + 0x12C) & 3);
	}

	static bool InstallLiquidPhases(HookGroup& hooks)
	{
		const auto handler = Signature("Liquid.phaseMessage", "48 89 74 24 18 57 48 83 EC 30 8D 82 97 FF CC FF 48 8B F1 48 8B 49 38 8B FA 3D C8 00 00 00");
		const auto intro = Signature("Liquid.slowPhase", "48 89 5C 24 08 57 48 83 EC 20 48 8B FA C7 81 D8 46 00 00 03 00 00 00 48 8B D9 BA 94 00 33 00 48 8B 89 18 47 00 00 45 33 C0 E8");
		if (!handler || !intro || Layout::liquidPlayer != 0x4728) return false;
		return hooks.Add(reinterpret_cast<void*>(handler), &HandleDuelMessage, reinterpret_cast<void**>(&originalDuelMessage));
	}

	using QueueAction = void(__fastcall*)(uintptr_t, int, unsigned, uintptr_t);
	static QueueAction queueLiquidAction{};
	static uintptr_t endingWait{}, endingMotions{}, slowCombat{}, slowStances{};

	static bool InstallLiquidEnding()
	{
		const auto ending = Signature("Liquid.endingMotion", "BA 03 00 00 00 4C 8D 0D ?? ?? ?? ?? 48 8B CB 44 8D 42 05 E8 ?? ?? ?? ?? BA 04 00 00 00 48 8B CB 39 57 18");
		const auto stance = Signature("Liquid.slowStance", "44 8D 47 34 89 78 48 4C 8D 0D ?? ?? ?? ?? BA 02 00 00 00 48 8B CB E8 ?? ?? ?? ?? 48 8B 5C 24 30 48 83 C4 20 5F C3");
		const auto queue = Signature("Liquid.queueAction", "48 89 5C 24 08 57 48 83 EC 20 44 8B 51 34 33 C0 48 8B 59 38 41 8B F8 45 85 D2 7E ?? 0F 1F 40 00 39 93 28 01 00 00");
		if (!ending || !stance || !queue || ReassembleRelativeTarget(ending + 19, 1, 5) != queue ||
			ReassembleRelativeTarget(stance + 22, 1, 5) != queue) return false;
		endingWait = Compatibility::FunctionRoot(ending);
		slowCombat = Compatibility::FunctionRoot(stance);
		endingMotions = ReassembleRelativeTarget(ending + 5, 3, 7);
		slowStances = ReassembleRelativeTarget(stance + 7, 3, 7);
		if (!endingWait || !slowCombat || !Data(endingMotions) || !Data(slowStances) ||
			!Compatibility::LocalSignature("Liquid.endingWait", ending,
				{0xBA,3,0,0,0,0xE8,-1,-1,-1,-1,0x83,0xB8,0x20,1,0,0,0,0x0F,0x85,-1,-1,-1,-1,
				0x48,0x8B,0x8B,0x18,0x47,0,0,0x45,0x33,0xC0,0xBA,0xBA,0,0x33,0})) return false;
		queueLiquidAction = reinterpret_cast<QueueAction>(queue);
		return true;
	}

	static uintptr_t snakeDown{};

	static bool InstallSnakeRecovery()
	{
		// Verify both the normal input path and the transition that consumes it.
		const auto signal = Signature("Liquid.snakeDown", "8B 93 A8 00 00 00 85 D2 0F 84 ?? ?? ?? ?? 83 BB A4 00 00 00 00 75 ?? 48 8B 83 B8 00 00 00 0F B6 88 ?? ?? 00 00 89 8B A4 00 00 00 83 FA 02 0F 8C ?? ?? ?? ?? C7 83 A4 00 00 00 01 00 00 00");
		const auto wait = Compatibility::FunctionRoot(signal);
		const auto transition = Compatibility::LocalSignature("Liquid.snakeGetUp", signal,
			{0x83,0xBB,0xA4,0,0,0,0,0x74,-1,0x48,0x8D,0x05,-1,-1,-1,-1,0x33,0xFF});
		if (!wait || !transition || !Code(ReassembleRelativeTarget(transition + 9, 3, 7))) return false;
		snakeDown = wait;
		return true;
	}

	static uintptr_t SnakeController(uintptr_t owner, uintptr_t motion)
	{
		if (!motion || !findComponent || Layout::liquidPlayer < 0x10) return 0;
		const auto ptr = [](uintptr_t a) { return *reinterpret_cast<const uintptr_t*>(a); };
		const auto word = [](uintptr_t a) { return *reinterpret_cast<const uint32_t*>(a); };
		const auto binding = owner + Layout::liquidPlayer;
		if (ptr(binding + 8) != motion + 0x10) return 0;
		const auto handle = ptr(binding - 0x10);
		const auto node = handle & 0x000FFFFFFFFFFFFFull;
		if (!IsReadableRange(node, 0x98) || ptr(node + 0x30) != handle || (word(node + 0x14) & 4)) return 0;
		const auto player = ptr(node + 0x90);
		if (!IsReadableRange(player, 0x110) || ptr(player + 8) != node || ptr(player + 0x30) + 0x60 != motion) return 0;
		const auto duel = findComponent(player, DuelComponent);
		if (!IsReadableRange(duel, 0x118) || ptr(duel) != duelVtable || ptr(duel + 0x38) != player) return 0;
		return duel;
	}

	static void CompleteEndingMotion(uintptr_t owner)
	{
		auto& request = endingRequest;
		const auto word = [](uintptr_t a) { return *reinterpret_cast<const uint32_t*>(a); };
		const auto ptr = [](uintptr_t a) { return *reinterpret_cast<const uintptr_t*>(a); };
		const auto phase = LiquidPhaseLayer(owner);
		if (!phase || owner != request.owner || ptr(owner + 0x10) != request.handle ||
			word(owner + 0x18) != LiquidIdentity || word(owner + Layout::liquidActive) != 1 ||
			word(owner + 0x46D8) != 3 || word(owner + 0x46EC) || tracked || !request.ticks ||
			word(phase + 0xA4) != 9 || word(phase + 0xCC) != 9 || (word(phase + 0x12C) & 3) ||
			ptr(phase + 0x80) != endingWait || word(phase + 0xA0) > 6)
		{
			request = {};
			return;
		}
		--request.ticks;
		const auto anim = phase + 3 * 0x130;
		const auto step = word(phase + 0xA0);
		if (step < request.next || word(anim + 0x128) != 3 || word(anim + 0xA4) != 8 ||
			word(anim + 0xCC) != 8 || (word(anim + 0x12C) & 3) || word(anim + 0x98) < 1500 ||
			word(anim + 0x120) != UINT32_MAX || word(owner + 0x68) != 8 || !(word(owner + 0x70) & 1))
			return;
		*reinterpret_cast<uint32_t*>(anim + 0x120) = 0;
		TrainerLog::Write("Duel recovery: acknowledged completed motion 8 at step %u", step);
		request.next = step + 1;
		if (step == 6) request = {};
	}

	// The normal final exchange queues stance 34, which starts motion 8.
	// A grab in the wrong round can reach ending step 4 with neither layer
	// active. Reissue only the missing motion, never the phase intro (heals
	// both fighters) or the stage's completion procedure.
	static bool RecoverSlowDuel(uintptr_t owner, uintptr_t motion)
	{
		if (!queueLiquidAction || !originalDuelMessage || tracked) return false;
		const auto word = [](uintptr_t a) { return *reinterpret_cast<const uint32_t*>(a); };
		const auto ptr = [](uintptr_t a) { return *reinterpret_cast<const uintptr_t*>(a); };
		const auto phase = LiquidPhaseLayer(owner);
		if (!phase || word(owner + 0x46D8) != 3 || word(owner + 0x46EC) ||
			!(word(owner + 0x70) & 1) || (word(owner + 0x1E0) & 2)) return false;
		const auto combat = phase + 0x130, stance = combat + 0x130, anim = stance + 0x130;
		const auto stable = [&](uintptr_t layer, unsigned index, unsigned action) {
			return word(layer + 0x128) == index && word(layer + 0xA4) == action &&
				word(layer + 0xCC) == action && !(word(layer + 0x12C) & 3) &&
				ptr(layer + 0x88) == layer + 0xD8;
		};
		const auto duel = SnakeController(owner, motion);
		if (!duel || ptr(duel + 0x78) != ptr(owner + Layout::liquidContact) ||
			word(duel + 0x10C) > 3 || word(owner + 0x4700) != 2) return false;
		const bool ending = stable(phase, 0, 9) && ptr(phase + 0x80) == endingWait &&
			word(phase + 0xA0) >= 4 && word(phase + 0xA0) <= 6 && word(phase + 0x98) >= 9000 && word(owner + 0x68) == 8 &&
			stable(combat, 1, 1) && stable(stance, 2, UINT32_MAX) &&
			((stable(anim, 3, UINT32_MAX) && word(phase + 0xA0) == 4) ||
			 (stable(anim, 3, 8) && word(anim + 0x98) >= 9000)) &&
			word(anim + 0x120) == UINT32_MAX && *reinterpret_cast<const uint8_t*>(duel + 0x90) == 1;
		// The exhausted combat loop does not handle a normal round's 2A
		// reaction. Resume its own 2E stance without marking the fight won.
		const bool hit = stable(phase, 0, 4) && stable(combat, 1, 7) &&
			ptr(combat + 0x80) == slowCombat && word(combat + 0x120) == UINT32_MAX &&
			liquidHitDone && stable(stance, 2, 0x2A) && ptr(stance + 0x80) == liquidHitDone &&
			(word(stance + 0xA8) & 1) && word(stance + 0x120) == 0 &&
			stable(anim, 3, 0x73) && word(anim + 0x120) == 0 && (word(anim + 0xA8) & 1) &&
			word(owner + 0x68) == 0x75 && !*reinterpret_cast<const uint8_t*>(duel + 0x90);
		if (!ending && !hit) return false;
		const auto previous = word(duel + 0x10C);
		if (previous != 3) originalDuelMessage(duel, 0x330094, 0);
		if (word(duel + 0x10C) != 3) return false;
		if (ending)
		{
			if (endingRequest.owner == owner && endingRequest.handle == ptr(owner + 0x10) && endingRequest.ticks)
				return false;
			if (word(anim + 0xA4) == UINT32_MAX) queueLiquidAction(owner, 3, 8, endingMotions);
			endingRequest = {owner, ptr(owner + 0x10), word(phase + 0xA0), 900};
		}
		else queueLiquidAction(owner, 2, 0x2E, slowStances);
		TrainerLog::Write("Duel recovery: Snake phase %u -> 3, requested %s", previous,
			ending ? "ending motion 8" : "exhausted stance 2E");
		return true;
	}

	// Called only from a manual recovery request on the player update thread.
	// Let the duel controller exit the downed animation, start the get-up
	// animation and notify the opponent just as it would after normal input.
	static bool RequestSnakeGetUp(uintptr_t owner, uintptr_t motion)
	{
		if (!snakeDown) return false;
		const auto duel = SnakeController(owner, motion);
		if (!duel) return false;
		const auto ptr = [](uintptr_t a) { return *reinterpret_cast<const uintptr_t*>(a); };
		const auto word = [](uintptr_t a) { return *reinterpret_cast<const uint32_t*>(a); };
		const auto player = ptr(duel + 0x38);
		if (word(player + 0x10C) != 0x246) return false;
		const auto reaction = ptr(duel + 0xA8);
		if (!IsReadableRange(reaction, 0xC0) || word(reaction + 0x40) != duelLayers[2].id ||
			ptr(reaction + 0x38) != player || ptr(reaction + 0xB8) != duel || word(reaction + 0x50) != 0 ||
			ptr(reaction + 0x68) != snakeDown || ptr(reaction + 0x78) || word(reaction + 0xA8) ||
			word(reaction + 0xA4)) return false;
		*reinterpret_cast<uint32_t*>(reaction + 0xA4) = 1;
		return true;
	}

	static bool RecoverLiquidFighter(uintptr_t body)
	{
		const auto word = [](uintptr_t a) { return *reinterpret_cast<const uint32_t*>(a); };
		const auto ptr = [](uintptr_t a) { return *reinterpret_cast<const uintptr_t*>(a); };
		if (!IsReadableRange(body, Layout::liquidActive + 4) || ptr(body) != liquidVtable ||
			word(body + Layout::liquidActive) != 1 || word(body + 0x34) != 5 ||
			!(word(body + 0x70) & 1) || (word(body + 0x1E0) & 2) || word(body + 0x46EC) ||
			!HasVitals(body, Layout::liquidStats, 0x31C)) return false;
		const auto layers = ptr(body + 0x38);
		constexpr size_t stride = 0x130;
		if (!IsReadableRange(layers, 5 * stride)) return false;
		const auto stance = layers + 3 * stride;
		const auto motion = stance + stride;
		const auto matches = [&](uintptr_t layer, unsigned index, unsigned action, unsigned step) {
			return word(layer + 0x128) == index && word(layer + 0xA4) == action &&
				word(layer + 0xCC) == action && !(word(layer + 0x12C) & 3) &&
				ptr(layer + 0x88) == layer + 0xD8 && word(layer + 0x120) == step;
		};
		const auto combat = stance - stride;
		const auto id = word(body + 0x18), action = word(stance + 0xA4), step = word(stance + 0x120);
		const auto motionAction = word(motion + 0xA4);
		if (!(word(motion + 0xA8) & 1) || motionAction == UINT32_MAX) return false;
		TrainerLog::Write("Liquid %06X recovery check: combat=%X/%X stance=%X/%X motion=%X/%X anim=%X",
			id, word(combat + 0xA4), word(combat + 0x120), action, step, motionAction,
			word(motion + 0x120), word(body + 0x68));

		// Combat action 6 accepts completed reactions 24/26/27 (hex), but
		// misses 2A. Forward the same completion result once, leaving the
		// phase controller to select the next action and run the exit handlers.
		if (liquidHitWait && word(body + 0x4700) == 2 &&
			matches(combat, 1, 6, UINT32_MAX) && !(word(combat + 0xA8) & 1) &&
			ptr(combat + 0x80) == liquidHitWait && ptr(stance + 0x80) == liquidHitDone &&
			matches(stance, 2, 0x2A, 0) && (word(stance + 0xA8) & 1) &&
			matches(motion, 3, motionAction, 0))
		{
			*reinterpret_cast<uint32_t*>(combat + 0x120) = 0;
			*reinterpret_cast<uint32_t*>(combat + 0xA8) |= 1;
			TrainerLog::Write("Liquid %06X forwarded hit reaction 2A completion, motion=%X", id, motionAction);
			return true;
		}

		// Completed grab. Idle can alternate steps 5 and 6 with distance.
		if (!liquidStance.enter || word(body + 0x4700) ||
			(word(body + 0x68) != 0x4E && word(body + 0x68) != 0x4F) ||
			!*reinterpret_cast<const uint8_t*>(body + 0x47BE) ||
			!matches(motion, 3, 0x46, 3) || ptr(motion + 0x80) != liquidStance.finish) return false;
		uintptr_t enter{};
		if (matches(stance, 2, 5, 2)) enter = liquidStance.enter;
		else if (matches(stance, 2, 1, 5) || matches(stance, 2, 1, 6)) enter = liquidStance.idle;
		if (!enter || ptr(stance + 0x68) != enter)
		{
			TrainerLog::Write("Liquid %06X recovery skipped: unverified stance %X/%X", id, action, step);
			return false;
		}
		using StartStance = void(__fastcall*)(uintptr_t, uintptr_t);
		reinterpret_cast<StartStance>(enter)(body, stance + 0x88);
		TrainerLog::Write("Liquid %06X requested combat stance %X/%X after grab", id, action, step);
		return true;
	}

	static void __fastcall UpdateLiquid(uintptr_t node)
	{
		const auto body = *reinterpret_cast<const uintptr_t*>(node + 0x90);
		if (body && body != *liquidOwner && actorThread)
		{
			const auto handle = *reinterpret_cast<const uint64_t*>(node + 0x30);
			for (size_t i = 0; i < tracked; ++i)
			{
				auto& r = spawned[i];
				if (r.program != NpcProgramId::LiquidOcelot || r.body != body || r.handle != handle ||
					r.identity != *reinterpret_cast<const uint32_t*>(body + 0x18) ||
					*reinterpret_cast<const uint64_t*>(body + 0x10) != handle) continue;
				CountLiquidDamage(r);
				// Only the original advances the shared timer.
				const float timer = *liquidTimer;
				const auto previous = updatingCopy;
				updatingCopy = r.identity;
				__try { originalLiquidUpdate(node); }
				__finally { updatingCopy = previous; *liquidTimer = timer; }
				if (*reinterpret_cast<const uint64_t*>(node + 0x30) == handle &&
					*reinterpret_cast<const uintptr_t*>(node + 0x90) == body)
					CountLiquidDamage(r);
				return;
			}
		}
		originalLiquidUpdate(node);
	}

	static bool InstallLiquid(HookGroup& hooks)
	{
		const auto ctor = Signature("Liquid.constructor", "48 8D 05 ?? ?? ?? ?? 48 89 03 48 8D 8B A0 48 00 00 C7 83 DC 42 00 00 00 00 00 00 E8 ?? ?? ?? ?? 48 8B CB E8 ?? ?? ?? ?? 48 89 1D ?? ?? ?? ?? 48 8B CB 48 8B 03 48 89 B3 58 46 00 00");
		const auto node = Signature("Liquid.node", "4C 8D 0D ?? ?? ?? ?? 48 89 74 24 38 4C 8D 05 ?? ?? ?? ?? 48 8B D3 4C 89 74 24 40 48 8B C8 E8 ?? ?? ?? ?? 48 8B E8 48 85 C0 0F 84 ?? ?? ?? ?? 48 8B 77 30 45 33 C0 44 8B 35 ?? ?? ?? ?? BA A0 4A 00 00");
		const auto cleanup = Signature("Liquid.destructor", "48 8D 05 ?? ?? ?? ?? 48 8B D9 48 89 01 8B FA 48 81 C1 A0 48 00 00 48 C7 05 ?? ?? ?? ?? 00 00 00 00 E8 ?? ?? ?? ?? 48 8B CB");
		const auto bar = Signature("Liquid.bar", "48 89 5C 24 10 48 89 6C 24 18 57 41 56 41 57 48 83 EC 20 8B EA 44 8B F1 48 BF 00 00 00 80 00 00 00 0B B9 D0 01 00 00 48 8B D7 4D 8B F8 E8");
		const auto hud = Signature("Liquid.hud", "48 8B 87 ?? ?? 00 00 4C 8D 05 ?? ?? ?? ?? 8B 90 20 03 00 00 8B 88 18 03 00 00 E8 ?? ?? ?? ?? 48 89 87 ?? ?? 00 00 48 85 C0 74 ?? 4C 8D 05");
		const auto bind = Signature("Liquid.player", "48 8B 8F ?? ?? 00 00 48 8D 15 ?? ?? ?? ?? 4C 8B C7 48 8B 49 08 E8 ?? ?? ?? ?? 48 8B CF E8 ?? ?? ?? ?? 48 8D 8F DC 42 00 00");
		const auto setter = Signature("Liquid.binding", "48 8B 81 C8 00 00 00 48 89 10 48 8B 81 C8 00 00 00 4C 89 40 08 C3");
		const auto fx = Signature("Liquid.effects", "48 89 87 ?? ?? 00 00 48 8B CF 48 8B 07 FF 90 28 01 00 00 BA B1 1B FE 00 48 8B 08 E8 ?? ?? ?? ?? 48 89 87 ?? ?? 00 00");
		const auto hit = Signature("Liquid.damage", "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 20 48 8B 99 ?? ?? 00 00 48 8B E9 0F BF 93 C0 00 00 00 8B 8B 74 01 00 00 E8");
		if (!Together(ctor, node) || !cleanup || !Together(hud, bind) || !setter || !fx || !hit ||
			!bar || ReassembleRelativeTarget(hud + 26, 1, 5) != bar || ReassembleRelativeTarget(bind + 21, 1, 5) != setter) return false;
		const auto destroy = ReassembleRelativeTarget(node, 3, 7);
		const auto update = ReassembleRelativeTarget(node + 12, 3, 7);
		const auto updateEnd = Compatibility::LocalSignature("Liquid.update", update,
			{0x83,0xBB,-1,-1,0,0,1,0x75,-1,0x48,0x8B,0xCB,0xE8,-1,-1,-1,-1,0x48,0x8B,0xCB,0xE8,-1,-1,-1,-1,
			 0x48,0x8B,0xCB,0xE8,-1,-1,-1,-1,0x48,0x83,0xC4,0x30,0x5B,0xE9,-1,-1,-1,-1});
		if (!updateEnd) return false;
		const auto tick = ReassembleRelativeTarget(updateEnd + 38, 1, 5);
		const auto clock = Signature("Liquid.timer", "F3 0F 10 05 ?? ?? ?? ?? F3 0F 5C 05 ?? ?? ?? ?? F3 0F 11 05 ?? ?? ?? ?? C3");
		if (!clock || clock != tick || !Together(update, updateEnd) || !Code(destroy)) return false;
		liquidTimer = reinterpret_cast<float*>(ReassembleRelativeTarget(clock, 4, 8));
		liquidVtable = ReassembleRelativeTarget(ctor, 3, 7);
		liquidOwner = reinterpret_cast<uintptr_t*>(ReassembleRelativeTarget(ctor + 40, 3, 7));
		liquidCallback = ReassembleRelativeTarget(bind + 7, 3, 7);
		uint32_t stats{}, second{};
		if (!Data(liquidVtable) || !Data(reinterpret_cast<uintptr_t>(liquidOwner)) || !Code(liquidCallback) ||
			!Data(reinterpret_cast<uintptr_t>(liquidTimer), 4) ||
			ReassembleRelativeTarget(clock + 16, 4, 8) != reinterpret_cast<uintptr_t>(liquidTimer) ||
			ReassembleRelativeTarget(cleanup, 3, 7) != liquidVtable ||
			ReassembleRelativeTarget(cleanup + 22, 3, 11) != reinterpret_cast<uintptr_t>(liquidOwner) ||
			!Field(hud, 3, Layout::liquidStats, 0x4700, 0x4900) || !Field(hit, 23, stats, 0x4700, 0x4900) ||
			stats != Layout::liquidStats || !Field(hud, 34, Layout::liquidBar, 0x4600, 0x4700) ||
			!Field(bind, 3, Layout::liquidPlayer, 0x4700, 0x4800) ||
			!Field(updateEnd, 2, Layout::liquidActive, 0x4900, 0x49F0, 4) ||
			!Field(fx, 3, Layout::liquidEffects, 0x4608, 0x4700) ||
			!Field(fx, 35, second, 0x4610, 0x4708) || second != Layout::liquidEffects + 8) return false;
		return hooks.Add(reinterpret_cast<void*>(bar), &CreateLiquidBar, reinterpret_cast<void**>(&originalLiquidBar)) &&
			hooks.Add(reinterpret_cast<void*>(destroy), &DestroyLiquid, reinterpret_cast<void**>(&originalLiquidDestroy)) &&
			hooks.Add(reinterpret_cast<void*>(update), &UpdateLiquid, reinterpret_cast<void**>(&originalLiquidUpdate));
	}

	static bool AttachLiquidEffects(uintptr_t node, uintptr_t body)
	{
		const auto model = *reinterpret_cast<const uintptr_t*>(body + 0x540);
		const auto handles = reinterpret_cast<const uint64_t*>(body + Layout::liquidEffects - 8);
		if (!model) return false;
		// One model worker and four damage overlays. Validate all five
		// before giving the node ownership of any of them.
		for (unsigned i = 0; i < 5; ++i)
		{
			const auto effect = handles[i] & 0x000FFFFFFFFFFFFFull;
			if (!effect || effect == node || !IsReadableRange(effect, 0x98) ||
				*reinterpret_cast<const uint64_t*>(effect + 0x30) != handles[i] ||
				*reinterpret_cast<const uintptr_t*>(effect + 0x90) != model ||
				(*reinterpret_cast<const uint32_t*>(effect + 0x14) & 4) ||
				*reinterpret_cast<const uint64_t*>(effect + 0x40)) return false;
			for (unsigned j = 0; j < i; ++j) if (handles[j] == handles[i]) return false;
		}
		for (unsigned i = 0; i < 5; ++i) attachChild(node, handles[i]);
		return true;
	}

	static std::array<uint8_t, 79> LiquidScript(const BossCommands& commands, uint32_t identity, const Point& spot)
	{
		// Copy only the actor command, not the stage's follow-up messages.
		// Expand the short X. The deck's Y (~37233) also needs a full integer.
		std::array<uint8_t, 79> cmd{};
		const auto source = commands.create;
		std::memcpy(cmd.data(), source, 31);
		cmd[1] = 76;
		std::memcpy(cmd.data() + 11, &identity, 3);
		cmd[26] = 19;
		const int32_t pos[]{std::lround(spot.x), std::lround(spot.y), std::lround(spot.z)};
		for (unsigned i = 0; i < 3; ++i)
		{
			cmd[31 + i*5] = 9;
			std::memcpy(cmd.data() + 32 + i*5, &pos[i], 4);
		}
		std::memcpy(cmd.data()+46, source+44, 6); // facing
		// Omit the phase and event procedures. Keep the player target,
		// bind completion to a verified empty procedure and start active.
		std::memcpy(cmd.data()+52, source+66, 17);
		std::memcpy(cmd.data()+67, &commands.noop, 2);
		// The stage creates a hidden opponent and wakes him by message.
		// Explicit -w 1 makes the native initializer send that message itself.
		constexpr uint8_t active[]{ 0x57, 'w', 0x94, 0x11, 0x3D, 0x01, 1, 0 };
		std::memcpy(cmd.data()+69, active, sizeof(active));
		return cmd;
	}

	static NpcSpawnStatus SpawnLiquid(uint32_t identity, const Point& spot, unsigned registered)
	{
		const auto owner = ActiveLiquid();
		if (!LiquidFreeCombat(owner)) return NpcSpawnStatus::WrongEncounter;
		auto binding = PlayerBinding(owner);
		if (!binding || binding->function != liquidCallback || binding->context != owner)
			return NpcSpawnStatus::WrongEncounter;
		if (!*slotsInitialized || FreeRenderSlots(RavenReserve+1) <= RavenReserve)
			return NpcSpawnStatus::RenderCapacityLow;
		BossCommands commands{};
		if (ResolveBossCommands(NpcProgramId::LiquidOcelot, commands)) return NpcSpawnStatus::UnsupportedSpawnProfile;
		auto cmd = LiquidScript(commands, identity, spot);
		const auto saved = *binding;
		const auto marker = RunWithPrivateBar(cmd.data(), owner, identity);
		// Restore even on a constructor failure, before looking up the new node.
		*liquidOwner = owner;
		*binding = saved;
		const auto node = FindActor(identity, LiquidProgram);
		const auto body = Body(node, identity, LiquidProgram);
		if (!body || *reinterpret_cast<const uint64_t*>(body + 0x10) != *reinterpret_cast<const uint64_t*>(node + 0x30))
			return NpcSpawnStatus::ActorCaptureFailed;
		auto& bar = *reinterpret_cast<uint64_t*>(body + Layout::liquidBar);
		const bool privateBar = bar == marker;
		if (privateBar) bar = *reinterpret_cast<const uint64_t*>(node + 0x30) ^ (1ULL << 63);
		const auto state = reinterpret_cast<const int*>(body + Layout::liquidActive);
		if (!AttachLiquidEffects(node, body))
		{
			TrainerLog::Write("Liquid model attachments unverified id=%06X", identity);
			return NpcSpawnStatus::EffectsUnlinked;
		}
		if (!privateBar || state[0] != 1 || state[-1] || state[-2] || state[-3] != commands.noop ||
			PlayerBinding(body) != binding || ActiveLiquid() != owner ||
			!HasVitals(body, Layout::liquidStats, 0x31C) || !MoveActor(body, spot))
		{
			TrainerLog::Write("Liquid setup incomplete id=%06X active=%d callbacks=%d/%d/%d bar=%d",
				identity, state[0], state[-3], state[-2], state[-1], privateBar);
			requestDestroy(*reinterpret_cast<const uint64_t*>(node + 0x30));
			return NpcSpawnStatus::ActorInitializationFailed;
		}
		Remember(NpcProgramId::LiquidOcelot, identity, body);
		const auto stats = *reinterpret_cast<const uintptr_t*>(body + Layout::liquidStats);
		auto& copy = spawned[tracked-1];
		copy.liquidLife = copy.liquidBaseline = *reinterpret_cast<const int*>(stats + 0x314);
		countAfterSpawn.store(registered + 1, std::memory_order_relaxed);
		TrainerLog::Write("Liquid copy %06X live=%u life=%d at %.0f %.0f %.0f", identity, registered + 1,
			copy.liquidLife, spot.x, spot.y, spot.z);
		return NpcSpawnStatus::Success;
	}

	static uintptr_t ActiveMantis()
	{
		if (!mantisReady || !*mantisOwner) return 0;
		const auto node = FindActor(MantisIdentity, MantisProgram);
		const auto body = Body(node, MantisIdentity, MantisProgram);
		return body && body == *mantisOwner &&
			*reinterpret_cast<const uint64_t*>(body + 0x10) == *reinterpret_cast<const uint64_t*>(node + 0x30) &&
			HasVitals(body, Layout::mantisStats, 0x31C) ? body : 0;
	}

	// Mantis uses a body pointer, unlike Octopus's node pointer. The native
	// destructor clears it even when destroying a different actor.
	static Destroy originalDestroyMantis{};
	static void __fastcall DestroyMantis(uintptr_t node)
	{
		const auto owner = *mantisOwner;
		const bool other = owner && owner != *reinterpret_cast<const uintptr_t*>(node + 0x90);
		originalDestroyMantis(node);
		if (other && !*mantisOwner && Body(FindActor(MantisIdentity, MantisProgram), MantisIdentity, MantisProgram) == owner)
			*mantisOwner = owner;
	}

	static const SpawnRecord* MantisCopy(uintptr_t body, uint64_t handle)
	{
		if (!body || body == *mantisOwner || *reinterpret_cast<const uintptr_t*>(body) != mantisVtable ||
			*reinterpret_cast<const uint64_t*>(body + 0x10) != handle) return nullptr;
		const auto id = *reinterpret_cast<const uint32_t*>(body + 0x18);
		if (id == MantisIdentity) return nullptr;
		for (size_t i = 0; i < tracked; ++i)
		{
			const auto& record = spawned[i];
			if (record.program == NpcProgramId::ScreamingMantisBeast && !record.retire &&
				record.handle == handle && record.body == body && record.identity == id) return &record;
		}
		return nullptr;
	}

	// PlayerDoll_UpdateAimAtControlledActor starts with the stage boss's
	// position, then sends 0x1E001E to the actual target with a writable
	// float4. Supply the copy's motion center only for this aim query.
	using MantisMessage = uint32_t(__fastcall*)(uintptr_t, uint32_t, uintptr_t, uintptr_t);
	static MantisMessage originalMantisMessage{};
	static uint32_t __fastcall HandleMantisMessage(uintptr_t node, uint32_t message, uintptr_t payload, uintptr_t context)
	{
		if (message == 0x1E001E && payload && actorThread && tracked)
		{
			const auto handle = *reinterpret_cast<const uint64_t*>(node + 0x30);
			const auto body = *reinterpret_cast<const uintptr_t*>(node + 0x90);
			if (const auto* record = MantisCopy(body, handle))
			{
				std::memcpy(reinterpret_cast<void*>(payload), reinterpret_cast<const void*>(body + 0x2D0), 4 * sizeof(float));
				static thread_local uint64_t lastTarget{};
				if (lastTarget != handle)
				{
					lastTarget = handle;
					TrainerLog::Write("Mantis doll aim target=%08X", record->identity);
				}
				return 4; // handled, do not forward to attachments
			}
		}
		return originalMantisMessage(node, message, payload, context);
	}

	// The rig owns its body at +8, but the native solver reads the stage
	// singleton for height, the five limb targets and both arm transforms.
	// Bind it only during this copy's active physics step, including release.
	using PuppetStep = void(__fastcall*)(uintptr_t);
	static PuppetStep originalPuppetStep{};
	static void __fastcall UpdateMantisPuppet(uintptr_t rig)
	{
		const auto owner = *mantisOwner;
		if (owner && actorThread && tracked && (*reinterpret_cast<const uint8_t*>(rig + 0x38) & 1))
		{
			const auto body = *reinterpret_cast<const uintptr_t*>(rig + 8);
			if (body && body != owner && *reinterpret_cast<const uintptr_t*>(body + Layout::mantisRig) == rig)
			{
				const auto handle = *reinterpret_cast<const uint64_t*>(body + 0x10);
				if (const auto* record = MantisCopy(body, handle))
				{
					static thread_local uint64_t lastRig{};
					if (lastRig != handle)
					{
						lastRig = handle;
						TrainerLog::Write("Mantis puppet physics target=%08X", record->identity);
					}
					*mantisOwner = body;
					__try { originalPuppetStep(rig); }
					__finally { if (*mantisOwner == body) *mantisOwner = owner; }
					return;
				}
			}
		}
		originalPuppetStep(rig);
	}

	static bool InstallMantisPuppet(HookGroup& hooks)
	{
		const auto site = Signature("Mantis.solver", "48 8B C4 55 56 57 48 8D A8 98 FE FF FF 48 81 EC 50 02 00 00 F6 41 38 01 48 8B F1 48 8B 79 08");
		// Verify all three reads of the singleton, including the helper actually
		// called by this solver. Their positions can move independently.
		const auto height = Signature("Mantis.height", "48 8B 0D ?? ?? ?? ?? F3 0F 58 86 5C 01 00 00 F3 0F 11 86 5C 01 00 00 48 8B 01");
		const auto call = Signature("Mantis.limbCall", "48 8B CE E8 ?? ?? ?? ?? 49 8B 86 38 02 00 00 48 8B 4E 30 0F B7 58 52");
		const auto limbs = Signature("Mantis.limbOwner", "48 8B 59 08 48 8B F1 48 8B 3D ?? ?? ?? ?? 48 8B CB 0F 29 74 24 40 0F 29 7C 24 30 48 8B 03");
		const auto arms = Signature("Mantis.armOwner", "4C 8B 3D ?? ?? ?? ?? 49 8B CF 49 8B 07 FF 90 28 01 00 00 0F 28 B4 24 ?? ?? ?? ?? 4C 8B E8 45 85 E4 75 ?? 4D 8B B7 ?? ?? 00 00 48 8B 7E 50 EB ?? 4D 8B B7 ?? ?? 00 00 48 8B 7E 58");
		const auto slot = reinterpret_cast<uintptr_t>(mantisOwner);
		uint32_t left{}, right{};
		if (!Together(site, height) || !Together(site, call) || !Together(site, arms) ||
			!Together(ReassembleRelativeTarget(call + 3, 1, 5), limbs) ||
			ReassembleRelativeTarget(height, 3, 7) != slot || ReassembleRelativeTarget(arms, 3, 7) != slot ||
			ReassembleRelativeTarget(limbs + 7, 3, 7) != slot ||
			!Field(arms, 38, left, 0x4200, 0x4400) || !Field(arms, 51, right, 0x4200, 0x4400) ||
			left != Layout::mantisArms || right != left + 8) return false;
		auto* hook = reinterpret_cast<void*>(site);
		return hooks.Add(hook, &UpdateMantisPuppet, reinterpret_cast<void**>(&originalPuppetStep));
	}

	static bool InstallMantisAim(HookGroup& hooks)
	{
		const auto site = Signature("Mantis.aim", "48 89 5C 24 08 57 48 83 EC 20 48 8B 1D ?? ?? ?? ?? 49 8B F8 81 FA 1D 00 1E 00 0F 87");
		if (!site || ReassembleRelativeTarget(site + 10, 3, 7) != reinterpret_cast<uintptr_t>(mantisOwner)) return false;
		auto* hook = reinterpret_cast<void*>(site);
		return hooks.Add(hook, &HandleMantisMessage, reinterpret_cast<void**>(&originalMantisMessage));
	}

	static bool InstallMantis(HookGroup& hooks)
	{
		const auto ctor = Signature("Mantis.constructor", "48 8D 05 ?? ?? ?? ?? 48 89 03 48 8D 8B D0 42 00 00 E8 ?? ?? ?? ?? 90 33 D2 48 89 93 B0 5D 00 00");
		const auto store = Signature("Mantis.owner", "48 8D 40 20 48 83 E9 01 75 ?? 48 89 1D ?? ?? ?? ?? 48 8B C3 48 83 C4 20 5B C3");
		const auto destroy = Signature("Mantis.destroy", "40 53 48 83 EC 20 48 8B D9 48 8B 89 90 00 00 00 48 85 C9 0F 84 ?? ?? ?? ?? 48 89 7C 24 30 48 8B B9 ?? ?? 00 00 48 85 FF 74 ?? 48 8B CF E8 ?? ?? ?? ?? BA 10 03 00 00");
		const auto dolls = Signature("Mantis.dolls", "4C 8B 81 ?? ?? 00 00 48 8B 7C 24 30 4D 85 C0 74 ?? 49 8B 00 BA 01 00 00 00 49 8B C8 FF 10 48 8B 8B 90 00 00 00 4C 8B 81 ?? ?? 00 00 4D 85 C0");
		const auto stats = Signature("Mantis.stats", "48 8B AF ?? ?? 00 00 48 89 B4 24 ?? ?? 00 00 40 32 F6 4C 89 74 24 68 45 32 F6");
		const auto events = Signature("Mantis.dollEvents", "40 38 B7 ?? ?? 00 00 75 ?? 48 8B CF C6 87 ?? ?? 00 00 01 C6 87 ?? ?? 00 00 01 E8 ?? ?? ?? ?? E9 ?? ?? ?? ?? 3B 87 ?? ?? 00 00 75 ?? 40 38 B7 ?? ?? 00 00 75 ?? 48 8B CF C6 87 ?? ?? 00 00 01 66 C7 87 ?? ?? 00 00 01 01");
		const auto rig = Signature("Mantis.rig", "48 8B 8F ?? ?? 00 00 E8 ?? ?? ?? ?? 48 8B 07 48 8B CF FF 90 28 01 00 00 48 8B 17 48 8B CF 48 8B D8 FF 92");
		uint32_t second{}, written{}, next{}, both{};
		if (!Together(ctor, store) || !Together(destroy, dolls) || !Together(stats, events) ||
			!Field(stats, 3, Layout::mantisStats, 0x4200, 0x4300) ||
			!Field(rig, 3, Layout::mantisRig, 0x4200, 0x4400) ||
			!Field(destroy, 33, Layout::mantisArms, 0x4200, 0x4400) ||
			!Field(dolls, 3, Layout::mantisDolls, 0x4200, 0x4400) ||
			!Field(dolls, 40, second, 0x4200, 0x4400) || second != Layout::mantisDolls + 8 ||
			Layout::mantisStats >= Layout::mantisRig || Layout::mantisRig >= Layout::mantisArms ||
			Layout::mantisArms + 8 >= Layout::mantisDolls ||
			!Field(events, 3, Layout::mantisEvents, 0x5C00, 0x5DFF, 1) ||
			!Field(events, 21, written, 0x5C00, 0x5DFF, 1) || written != Layout::mantisEvents ||
			!Field(events, 47, next, 0x5C00, 0x5DFF, 1) || next != written + 1 ||
			!Field(events, 66, both, 0x5C00, 0x5DFF, 1) || both != written) return false;
		mantisVtable = ReassembleRelativeTarget(ctor, 3, 7);
		mantisOwner = reinterpret_cast<uintptr_t*>(ReassembleRelativeTarget(store + 10, 3, 7));
		if (!Data(mantisVtable) || !Data(reinterpret_cast<uintptr_t>(mantisOwner))) return false;
		auto cleanup = reinterpret_cast<void*>(destroy);
		return hooks.Add(cleanup, &DestroyMantis, reinterpret_cast<void**>(&originalDestroyMantis));
	}

	// Search the room at hover height. The native body has radius 400
	// and half-height 800. Leave additional room for both suspended dolls.
	static bool MantisSpot(uintptr_t motion, float heading, float range, unsigned& candidate, uintptr_t owner, Point& spot)
	{
		const auto p = reinterpret_cast<const float*>(motion + 0x10);
		while (candidate < 36)
		{
			const auto slot = candidate++;
			const float angle = heading + (slot % 12) * .52359878f;
			const float reach = range + (slot / 12) * 1800.f;
			const float x = p[0] + reach * std::cos(angle), z = p[2] + reach * std::sin(angle);
			const float y = p[1] + 2200.f;
			if (!(std::abs(y) < 32767.f && std::abs(x) < 1.e7f && std::abs(z) < 1.e7f)) return false;
			const auto overlaps = [&](uintptr_t body) {
				const auto pos = reinterpret_cast<const float*>(body + 0x2D0);
				return std::hypot(pos[0]-x, pos[2]-z) < 1500.f;
			};
			if (owner && (overlaps(owner) || std::any_of(spawned.begin(), spawned.begin()+tracked,
				[&](const SpawnRecord& other) { return overlaps(other.body); }))) continue;
			if (Trace(motion, {p[0],p[1]+600.f,p[2]}, {x,y,z}, 450.f) != SweepResult::Clear ||
				Trace(motion, {x,y-500.f,z}, {x,y+500.f,z}, 600.f) != SweepResult::Clear) continue;
			spot = {x,y,z};
			return true;
		}
		return false;
	}

	static NpcSpawnStatus SpawnMantis(uint32_t identity, float x, float z, uintptr_t motion, unsigned registered)
	{
		const auto owner = ActiveMantis();
		if (!owner) return NpcSpawnStatus::WrongEncounter;
		BossCommands commands{};
		if (ResolveBossCommands(NpcProgramId::ScreamingMantisBeast, commands)) return NpcSpawnStatus::UnsupportedSpawnProfile;
		const auto source = commands.create;
		if (!*slotsInitialized || FreeRenderSlots(RavenReserve+1) <= RavenReserve)
			return NpcSpawnStatus::RenderCapacityLow;
		Point spot{};
		const auto p = reinterpret_cast<const float*>(motion + 0x10);
		const float dx = x - p[0], dz = z - p[2];
		unsigned candidate = 0;
		if (!MantisSpot(motion, std::atan2(dz, dx), std::clamp(std::hypot(dx, dz), 2200.f, 5000.f), candidate, owner, spot))
			return NpcSpawnStatus::NoClearGround;

		// Keep only the native factory and full-width identity. The optional
		// Meryl, phase-end, down, radio and intro commands belong to the original.
		uint8_t create[17]{};
		std::memcpy(create, source, 11);
		create[1] = 14;
		std::memcpy(create + 11, &identity, sizeof(identity));
		const auto marker = RunWithPrivateBar(create, owner, identity);
		// The constructor publishes the body before initialization can fail.
		*mantisOwner = owner;
		const auto node = FindActor(identity, MantisProgram);
		const auto body = Body(node, identity, MantisProgram);
		if (!body || body == owner || *reinterpret_cast<const uint64_t*>(body + 0x10) != *reinterpret_cast<const uint64_t*>(node + 0x30))
			return NpcSpawnStatus::ActorCaptureFailed;
		Remember(NpcProgramId::ScreamingMantisBeast, identity, body);
		auto& bar = *reinterpret_cast<uint64_t*>(body + 0x4420);
		const bool privateBar = bar == marker;
		if (privateBar) bar = *reinterpret_cast<const uint64_t*>(node + 0x30) ^ (1ULL << 63);
		if (!privateBar || ActiveMantis() != owner || !HasVitals(body, Layout::mantisStats, 0x31C) ||
			!*reinterpret_cast<const uintptr_t*>(body + Layout::mantisDolls) || !*reinterpret_cast<const uintptr_t*>(body + Layout::mantisDolls + 8) ||
			!MoveActor(body, spot))
		{
			spawned[tracked-1].retire = retirementPending = true;
			return NpcSpawnStatus::ActorInitializationFailed;
		}
		// Mantis_ProcessDollAndBodyHits queues a Meryl cutscene at each
		// threshold (+5DE8/+5DEC). Copies have no stage callbacks, so step
		// 0x3EA would wait forever. Mark just those two events consumed.
		// Leave the hit counter, doll health and drop logic to the game.
		auto* events = reinterpret_cast<uint8_t*>(body + Layout::mantisEvents);
		events[0] = events[1] = 1;
		countAfterSpawn.store(registered+1);
		TrainerLog::Write("Mantis registered=%u id=%08X position=%.0f %.0f %.0f", registered+1, identity, spot.x, spot.y, spot.z);
		return NpcSpawnStatus::Success;
	}

	// Strings are created lazily during combat. Unlike the two doll effects
	// linked by the factory, these retain pointers into the body, rig and arms
	// without being children. Collect them at removal, after the last update.
	static bool AttachMantisEffects(const SpawnRecord& record)
	{
		const auto body = record.body;
		const auto node = record.handle & 0x000FFFFFFFFFFFFFull;
		const auto read = [](uintptr_t address) { return *reinterpret_cast<const uintptr_t*>(address); };
		std::array<uint64_t, 10 + 35 + 2 * 6> effects{};
		size_t count = 0;
		const auto collect = [&](uint64_t handle, uintptr_t transform, bool attachment = false) {
			if (!handle) return true;
			const auto effect = handle & 0x000FFFFFFFFFFFFFull;
			if (!effect || effect == node || !IsReadableCommittedAddress(effect + 0x30)) return false;
			if (read(effect + 0x30) != handle) return true; // already released or recycled
			if (!IsReadableCommittedAddress(effect + (attachment ? 0xC7 : 0x97)) ||
				(*reinterpret_cast<const uint32_t*>(effect + 0x14) & 4)) return false;
			if (attachment)
			{
				if (read(effect + 0xC0) != transform) return false;
			}
			else
			{
				const auto data = read(effect + 0x90);
				if (!data || !IsReadableCommittedAddress(data + 0x100) || !IsReadableCommittedAddress(data + 0x117) ||
					read(data + 0x110) != transform || read(data + 0x100) != transform + 0x30) return false;
			}
			effects[count++] = handle;
			return true;
		};
		for (unsigned i = 0; i < 10; ++i)
			if (!collect(read(body + 0x43B0 + i*8), body + 0x4440 + i*0x40)) return false;
		const auto rig = read(body + 0x4380);
		if (!rig || !IsReadableCommittedAddress(rig + 0x3617) || read(rig + 0x38) != body) return false;
		for (unsigned i = 0; i < 35; ++i)
			if (!collect(read(rig + 0x3500 + i*8), rig + 0x80 + i*0x40)) return false;
		for (unsigned side = 0; side < 2; ++side)
		{
			const auto doll = read(body + Layout::mantisDolls + side*8);
			const auto arm = read(body + Layout::mantisArms + side*8);
			if (!doll || !arm || !IsReadableCommittedAddress(doll + 0x18FF) || read(doll + 0x18F8) != arm ||
				read(doll + 0x10) != record.handle || !IsReadableCommittedAddress(arm + 0x27)) return false;
			const auto model = read(arm + 0x20);
			if (!model || !IsReadableCommittedAddress(model + 0x107)) return false;
			const auto bones = read(model + 0x100);
			constexpr uintptr_t fingers[]{0xB80, 0xC40, 0xAC0, 0xD00, 0xA00};
			if (!bones || !collect(read(doll + 0x18D0), doll + 0xEC0, true)) return false;
			for (unsigned i = 0; i < 5; ++i)
				if (!collect(read(doll + 0x1090 + i*8), bones + fingers[i])) return false;
		}
		// Validate the entire set before changing any parent links.
		std::sort(effects.begin(), effects.begin() + count);
		if (std::adjacent_find(effects.begin(), effects.begin() + count) != effects.begin() + count) return false;
		for (size_t i = 0; i < count; ++i) attachChild(node, effects[i]);
		TrainerLog::Write("Mantis linked effects=%zu id=%08X", count, record.identity);
		return true;
	}

	static uintptr_t ActiveWolf()
	{
		if (!wolfReady) return 0;
		const auto node = FindActor(WolfIdentity, WolfProgram);
		const auto body = Body(node, WolfIdentity, WolfProgram);
		return body && *reinterpret_cast<const uint64_t*>(body + 0x10) == *reinterpret_cast<const uint64_t*>(node + 0x30)
			&& HasVitals(body, Layout::wolfStats, 0x31C) ? body : 0;
	}

	// Wolf's motion center is higher than Snake's. Compare their feet
	// when probing the arena floor. Keep a clear approach from the player.
	static bool GroundSpot(uintptr_t motion, float x, float z, float radius, float height, Point& spot)
	{
		const auto player = reinterpret_cast<const float*>(motion + 0x10);
		const float delta = height - *reinterpret_cast<const short*>(motion + 0x152);
		TrainerFlight::Contact floor{};
		if (Trace(motion, {x,player[1]+950.f,z}, {x,player[1]-1450.f,z}, radius, &floor) != SweepResult::Blocked ||
			!(floor.normalY >= .85f)) return false;
		spot = {x, floor.height + height - radius + 12.f, z};
		if (!(std::abs(spot.y - player[1] - delta) <= 600.f)) return false;
		const float top = spot.y + height - radius;
		return Trace(motion, {player[0], player[1]+delta, player[2]}, spot, radius) == SweepResult::Clear &&
			Trace(motion, {x, floor.height+12.f, z}, {x, top, z}, radius) == SweepResult::Clear;
	}

	static bool NearbySpot(uintptr_t motion, float x, float z, bool wolf, Point& spot)
	{
		const auto p = reinterpret_cast<const float*>(motion + 0x10);
		const float start = std::atan2(z-p[2], x-p[0]);
		const float distance = std::clamp(std::hypot(x-p[0], z-p[2]), wolf ? 3000.f : 1200.f, 5000.f);
		for (unsigned k = 0; k < 24; ++k)
		{
			const float angle = start + (k % 12) * .52359878f;
			const float r = distance + (k / 12) * 1600.f;
			if (!GroundSpot(motion, p[0]+r*std::cos(angle), p[2]+r*std::sin(angle),
				wolf ? 600.f : 400.f, wolf ? 1550.f : 700.f, spot)) continue;
			const auto tooClose = [&](uintptr_t body) {
				const auto pos = reinterpret_cast<const float*>(body + 0x2D0);
				return std::hypot(pos[0]-spot.x,pos[2]-spot.z) < (wolf ? 2400.f : 950.f);
			};
			if (wolf)
			{
				const auto owner = ActiveWolf();
				if (!owner) return false;
				if (tooClose(owner)) continue;
			}
			if (std::none_of(spawned.begin(), spawned.begin()+tracked,
				[&](const SpawnRecord& other) { return tooClose(other.body); })) return true;
		}
		return false;
	}

	// CryingWolfBeast_Initialize leaves six independently scheduled effects.
	// +AE1900 dereferences the model slot even after the model is released.
	// The other five read transforms embedded in the same body. Validate all
	// handles before linking any of them to the copy's GV destruction queue.
	static bool AttachWolfEffects(uintptr_t node, uintptr_t body)
	{
		if (!IsReadableCommittedAddress(body + 0x4D5F)) return false;
		const auto handles = reinterpret_cast<const uint64_t*>(body + 0x4D30);
		for (unsigned i = 0; i < 6; ++i)
		{
			if (!handles[i]) continue; // optional effect allocation failed
			const auto effect = handles[i] & 0x000FFFFFFFFFFFFFull;
			const auto slot = i == 0 ? body + 0x540 : body + 0x4F40 + (i - 1) * 0x40;
			const auto link = effect + (i == 0 ? 0xA0 : 0xC0);
			if (!effect || effect == node || !IsReadableCommittedAddress(effect + 0x14) ||
				!IsReadableCommittedAddress(effect + 0x37) || !IsReadableCommittedAddress(link + 7) ||
				*reinterpret_cast<const uint64_t*>(effect + 0x30) != handles[i] ||
				(*reinterpret_cast<const uint32_t*>(effect + 0x14) & 4) ||
				*reinterpret_cast<const uintptr_t*>(link) != slot) return false;
		}
		unsigned attached = 0;
		for (unsigned i = 0; i < 6; ++i)
		{
			if (!handles[i]) continue;
			attachChild(node, handles[i]);
			const auto effect = handles[i] & 0x000FFFFFFFFFFFFFull;
			if (*reinterpret_cast<const uintptr_t*>(node + 0x38) != effect ||
				*reinterpret_cast<const uintptr_t*>(effect + 0x40) != node) return false;
			++attached;
		}
		TrainerLog::Write("Wolf linked effects=%u", attached);
		return true;
	}

	static NpcSpawnStatus SpawnWolf(uint32_t identity, float x, float z, uintptr_t motion, unsigned registered)
	{
		const auto owner = ActiveWolf();
		if (!owner) return NpcSpawnStatus::WrongEncounter;
		// Only the create command in proc523. Preserve the arena routes, cover
		// and difficulty settings. Substitute the stage's empty procedure for
		// callbacks 534 and 529..533, without touching shared script memory.
		BossCommands commands{};
		if (ResolveBossCommands(NpcProgramId::CryingWolfBeast, commands)) return NpcSpawnStatus::UnsupportedSpawnProfile;
		if (!*slotsInitialized || FreeRenderSlots(RavenReserve+1) <= RavenReserve)
			return NpcSpawnStatus::RenderCapacityLow;
		Point spot{};
		if (!NearbySpot(motion, x, z, true, spot)) return NpcSpawnStatus::NoClearGround;
		std::array<uint8_t, 0x72C> create{};
		std::memcpy(create.data(), commands.create, create.size()-1);
		std::memcpy(create.data()+12, &identity, 3);
		for (unsigned i = 0; i < 6; ++i)
			std::memcpy(create.data() + 22 + 3*i, &commands.noop, sizeof(commands.noop));
		const auto marker = RunWithPrivateBar(create.data(), owner, identity);
		const auto node = FindActor(identity, WolfProgram);
		const auto body = Body(node, identity, WolfProgram);
		if (!body || *reinterpret_cast<const uint64_t*>(body + 0x10) != *reinterpret_cast<const uint64_t*>(node + 0x30))
			return NpcSpawnStatus::ActorCaptureFailed;
		auto& bar = *reinterpret_cast<uint64_t*>(node + 0x90);
		const bool privateBar = bar == marker;
		if (privateBar) bar = *reinterpret_cast<const uint64_t*>(body + 0x10) ^ (1ULL << 63);
		if (body == owner || !AttachWolfEffects(node, body)) return NpcSpawnStatus::EffectsUnlinked;
		Remember(NpcProgramId::CryingWolfBeast, identity, body);
		if (!privateBar || !HasVitals(body, Layout::wolfStats, 0x31C) || ActiveWolf() != owner || !MoveActor(body, spot))
		{
			spawned[tracked-1].retire = retirementPending = true;
			return NpcSpawnStatus::ActorInitializationFailed;
		}
		countAfterSpawn.store(registered+1);
		TrainerLog::Write("Wolf registered=%u id=%06X position=%.0f %.0f %.0f", registered+1, identity, spot.x, spot.y, spot.z);
		return NpcSpawnStatus::Success;
	}

	static NpcSpawnStatus Spawn(NpcProgramId profile, uint32_t identity, float x, float y, float z, uintptr_t motion)
	{
		const bool liquid = profile == NpcProgramId::LiquidOcelot;
		const auto state = *reinterpret_cast<const uintptr_t*>(playerStateSlot);
		if (!state || !IsReadableCommittedAddress(state + 0x3B) ||
			std::abs(y) > (liquid ? 1.e7f : 32767.f) || std::abs(x) > 1.e7f || std::abs(z) > 1.e7f)
			return NpcSpawnStatus::WrongEncounter;
		const auto stage = reinterpret_cast<const char*>(state + 0x34);
		const bool vamp = profile == NpcProgramId::Vamp;
		const bool raven = profile == NpcProgramId::RagingRavenBeast;
		const bool ravenBeauty = profile == NpcProgramId::RagingRavenBeauty;
		const bool wolf = profile == NpcProgramId::CryingWolfBeast;
		const bool wolfBeauty = profile == NpcProgramId::CryingWolfBeauty;
		const bool mantis = profile == NpcProgramId::ScreamingMantisBeast;
		const bool mantisBeauty = profile == NpcProgramId::ScreamingMantisBeauty;
		if (std::memcmp(stage, liquid ? "s05a50l" : (mantis || mantisBeauty) ? "s05a20l" : (wolf || wolfBeauty) ? "s04a30l" : (raven || ravenBeauty) ? "s03a70l" : vamp ? "s04a60l" : "s02a50l", 8))
			return NpcSpawnStatus::WrongEncounter;

		const bool beauty = IsBeauty(profile);
		const auto program = static_cast<uint32_t>(profile);
		const auto owner = profile == NpcProgramId::LaughingOctopusBeast ? *stageActor : 0;
		if (beauty && !ActiveBeauty(program)) return NpcSpawnStatus::WrongEncounter;
		bool foundOwner = false;
		bool freeSlot = false;
		unsigned registered = 0;
		for (size_t i = 0; i < RegistrySize; ++i)
		{
			const auto& entry = registry[i];
			if (!entry.identity) { freeSlot = true; continue; }
			if (entry.identity == identity) return NpcSpawnStatus::IdentityInUse;
			if (entry.program != program) continue;
			const auto node = ResolveNode(entry);
			if (!Body(node, entry.identity, program)) return NpcSpawnStatus::InvalidRegistration;
			if (entry.identity == OriginalId(program))
				foundOwner = profile != NpcProgramId::LaughingOctopusBeast || node == owner;
			++registered;
		}
		if (!foundOwner) return NpcSpawnStatus::WrongEncounter;
		// Count the original and any duplicates left by an earlier trainer session.
		if (registered >= SpawnLimit) return NpcSpawnStatus::SpawnLimitReached;
		if (!freeSlot) return NpcSpawnStatus::RegistryFull;
		if (mantis) return SpawnMantis(identity, x, z, motion, registered);
		if (wolf) return SpawnWolf(identity, x, z, motion, registered);
		if (raven) return SpawnRaven(identity, x, z, motion, registered);
		if (vamp || liquid)
		{
			const auto player = reinterpret_cast<const float*>(motion + 0x10);
			const float dx = x - player[0], dz = z - player[2];
			Point spot{};
			if (!FindFighterSpot(motion, dx, dz, spot, 0, program)) return NpcSpawnStatus::NoClearGround;
			if (liquid) return SpawnLiquid(identity, spot, registered);
			return SpawnVamp(identity, spot.x, spot.y, spot.z, registered);
		}
		if (beauty) return SpawnBeauty(profile, identity, x, y, z, registered);
		const auto originalBody = Body(owner, StageIdentity, Program);
		if (!originalBody || !HasVitals(originalBody, Layout::octopusStats, 0x31C)) return NpcSpawnStatus::WrongEncounter;
		const auto pool = StagePoolHandle(owner);
		if (!pool) return NpcSpawnStatus::WrongEncounter;

		// proc511 contains unrelated encounter actors before the beast, then a
		// shared table reset at +C30. Run only its per-instance commands.
		BossCommands script{};
		if (ResolveBossCommands(profile, script)) return NpcSpawnStatus::UnsupportedSpawnProfile;
		const auto commands = script.create;
		const auto actions = script.actions;
		std::array<uint8_t, 0x9D + 1> create{};
		std::memcpy(create.data(), commands, create.size() - 1);
		std::memcpy(create.data() + 0x0B, &identity, 3); // 0x06 strcode
		const int32_t px = std::lround(x), pz = std::lround(z);
		const int16_t py = static_cast<int16_t>(std::lround(y));
		std::memcpy(create.data() + 0x28, &px, sizeof(px));
		std::memcpy(create.data() + 0x2D, &py, sizeof(py));
		std::memcpy(create.data() + 0x30, &pz, sizeof(pz));

		// Inline proc523's one command to avoid a nested frame. Remaining
		// commands use the stage's live difficulty and health variables.
		constexpr size_t actionBytes = 0xA0;
		std::array<uint8_t, actionBytes + 0xC30 - 0xA1 + 1> configure{};
		std::memcpy(configure.data(), actions + 2, actionBytes);
		std::memcpy(configure.data() + actionBytes, commands + 0xA1, 0xC30 - 0xA1);
		const auto run = reinterpret_cast<RunGclScript>(runGclScriptAddress);
		const auto savedId = *currentIdentity, savedResult = *gclResult;
		combatOwner = *reinterpret_cast<const uint64_t*>(owner + 0x30);
		reusePool = pool;
		run(create.data(), nullptr, 0);
		reusePool = 0;
		const auto node = *stageActor;
		const auto body = node != owner && node == FindActor(identity) ? Body(node, identity, Program) : 0;
		const bool attached = body && AttachModelEffects(node, body);
		if (body) run(configure.data(), nullptr, 0);
		combatOwner = 0;
		*stageActor = owner;
		*currentIdentity = savedId;
		*gclResult = savedResult;
		if (!body) return NpcSpawnStatus::ActorCaptureFailed;
		// Never free the body while an independent effect can still use it.
		if (!attached) return NpcSpawnStatus::EffectsUnlinked;
		Remember(NpcProgramId::LaughingOctopusBeast, identity, body);
		if (*reinterpret_cast<const uint32_t*>(body + 0x4C6C) != 14 ||
			!*reinterpret_cast<const uintptr_t*>(body + 0x540) ||
			!*reinterpret_cast<const uintptr_t*>(body + 0x4418))
			return NpcSpawnStatus::ActorInitializationFailed;
		countAfterSpawn.store(registered + 1, std::memory_order_relaxed);
		TrainerLog::Write("Octopus registered after spawn=%u", registered + 1);
		return NpcSpawnStatus::Success;
	}
}

namespace Pmc
{
using Initialize = bool(__fastcall*)(uintptr_t, uint32_t, uint32_t, uint32_t);
static Initialize originalInitialize{};
static uintptr_t managerSlot{};
using ReleaseHistory = void(__fastcall*)(uintptr_t, uintptr_t);
static ReleaseHistory releaseHistory{};
static const uintptr_t* historySlot{};
static const uintptr_t* downedManagerSlot{};
using ProcessBodyRemoval = bool(__fastcall*)(uintptr_t);
static ProcessBodyRemoval processBodyRemoval{};
using EquipmentTransform = int(__fastcall*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);
static EquipmentTransform originalEquipmentTransform{};
static uintptr_t attachedItemUpdate{};
static uintptr_t modelEffectUpdate{};
static thread_local ULONGLONG lastSoldierRemoval{};

// A magazine can be created after its controller has already drained
// its item list. Keep the controller generation AND the owner's motion
// address. A recycled soldier address on its own is not ownership.
struct ReleasedController { uint64_t handle; uintptr_t motion; };
struct DetachedItem { uint64_t handle; ReleasedController owner; };
static thread_local std::array<ReleasedController, SpawnLimit> releasedControllers{};
static thread_local unsigned releaseIndex{};
static std::array<DetachedItem, SpawnLimit * 2> detachedItems{};
static unsigned detachedCount{};

static void QueueDetachedItem(uintptr_t item, uintptr_t motion)
{
	if (!motion || detachedCount == detachedItems.size()) return;
	const auto controller = *reinterpret_cast<const uint64_t*>(item + 0x90);
	const auto handle = *reinterpret_cast<const uint64_t*>(item + 0x30);
	if (!controller || (handle & 0x000FFFFFFFFFFFFFull) != item) return;
	for (const auto& owner : releasedControllers)
		if (owner.handle == controller && owner.motion == motion)
		{
			detachedItems[detachedCount++] = {handle, owner};
			return;
		}
}

// Called on the next player update, outside the equipment callback.
// Never follow a dead soldier pointer, remove a pickup or touch a
// reattached item. +9B4760 must have cleared the transform callback.
static void RetireDetachedItems()
{
	while (detachedCount)
	{
		const auto entry = detachedItems[--detachedCount];
		const auto item = entry.handle & 0x000FFFFFFFFFFFFFull;
		const auto controller = entry.owner.handle & 0x000FFFFFFFFFFFFFull;
		if (!item || !controller || !requestDestroy ||
			!IsReadableCommittedAddress(item + 8) || !IsReadableCommittedAddress(item + 0x97) ||
			!IsReadableCommittedAddress(item + Layout::equipmentContext) || !IsReadableCommittedAddress(item + Layout::equipmentContext + 0xE7) ||
			*reinterpret_cast<const uint64_t*>(item + 0x30) != entry.handle ||
			*reinterpret_cast<const uintptr_t*>(item + 8) != attachedItemUpdate ||
			*reinterpret_cast<const uintptr_t*>(item + 0x40) ||
			*reinterpret_cast<const uint64_t*>(item + 0x90) != entry.owner.handle ||
			*reinterpret_cast<const uintptr_t*>(item + Layout::equipmentContext) ||
			*reinterpret_cast<const uintptr_t*>(item + Layout::equipmentContext + 0xE0) != entry.owner.motion ||
			(IsReadableCommittedAddress(controller + 0x37) &&
			*reinterpret_cast<const uint64_t*>(controller + 0x30) == entry.owner.handle)) continue;
		requestDestroy(entry.handle);
		TrainerLog::Write("Detached magazine removal requested handle=%llX", entry.handle);
	}
}

// +9B4760 clears this item's transform callback when it returns zero.
// A late +B61E00 update can arrive after a soldier has lost its model.
// Only check the owner-relative path during soldier cleanup. The explicit
// transform path (+08) does not require an owner model.
static int __fastcall UpdateEquipmentTransform(uintptr_t context, uintptr_t model, uintptr_t frame, uintptr_t item)
{
	if (lastSoldierRemoval && context == item + Layout::equipmentContext &&
		*reinterpret_cast<const uintptr_t*>(item + 8) == attachedItemUpdate &&
		!*reinterpret_cast<const uintptr_t*>(context + 8) &&
		GetTickCount64() - lastSoldierRemoval < 2000)
	{
		const auto motion = *reinterpret_cast<const uintptr_t*>(context + 0xE0);
		const auto parent = motion && IsReadableCommittedAddress(motion + 0x19F)
			? *reinterpret_cast<const uintptr_t*>(motion + 0x198) : 0;
		if (!parent || !IsReadableCommittedAddress(parent + 0xF) ||
			!*reinterpret_cast<const uintptr_t*>(parent + 8))
		{
			QueueDetachedItem(item, motion);
			TrainerLog::Write("Detached equipment missing parent model: item=%p motion=%p",
				reinterpret_cast<void*>(item), reinterpret_cast<void*>(motion));
			return 0;
		}
	}
	return originalEquipmentTransform(context, model, frame, item);
}

struct Capture
{
	uint32_t identity;
	uintptr_t actor;
};
static thread_local Capture* active{};

static bool __fastcall InitializeActor(uintptr_t actor, uint32_t model, uint32_t type, uint32_t flags)
{
	const bool ok = originalInitialize(actor, model, type, flags);
	if (ok && active && *reinterpret_cast<const uint32_t*>(actor + 0x18) == active->identity)
		active->actor = actor;
	return ok;
}

using Lookup = void* (__fastcall*)(uint32_t, uint32_t, uint32_t);
static Lookup findStageRecord{};

static bool Install(HookGroup& hooks)
{
	const auto init = Signature("Soldier.initialize", "48 89 5C 24 08 48 89 74 24 10 48 89 7C 24 18 55 41 56 41 57 48 8D 6C 24 B9 48 81 EC 90 00 00 00 4C 8B 3D ?? ?? ?? ?? 48 B8 30 30 00 80 81 02 00 01");
	auto lookup = reinterpret_cast<void*>(Signature("Soldier.lookup", "48 83 EC 28 E8 ?? ?? ?? ?? 48 85 C0 75 05 48 83 C4 28 C3 48 83 C0 14"));
	const auto release = Signature("Soldier.history", "48 8B 0D ?? ?? ?? ?? 48 8B D7 E8 ?? ?? ?? ?? 83 63 30 FD 48 8B 5B 08 48 85 DB 74 ??");
	// DownedSoldier_RegisterAndInitialize (+8C03E0), before the 64-slot search.
	const auto bodies = Signature("Soldier.downedManager", "4C 8B 15 ?? ?? ?? ?? 45 8B E9 8B BC 24 A0 00 00 00 44 8B E2 8B 84 24 A8 00 00 00 48 8B D9 89 B9 0C 44 00 00 89 81 10 44 00 00");
	const auto bodyUpdate = Signature("Soldier.bodyRemoval", "40 53 48 83 EC 20 8B 91 04 44 00 00 48 8B D9 8B 89 08 44 00 00 8B C2 C1 E8 1D A8 01 74 ?? 0F BA F1 09 81 C9 11 20 00 00");
	modelEffectUpdate = Signature("Soldier.modelEffectUpdate", "48 8B C4 55 53 57 41 54 41 55 41 57 48 8D 6C 24 ?? 48 81 EC ?? ?? 00 00 4C 8B 81 A0 00 00 00 48 8B D9 44 8B A9 A8 00 00 00");
	if (!init || !lookup || !release || !bodies || !bodyUpdate || !modelEffectUpdate || !requestDestroy) return false;
	processBodyRemoval = reinterpret_cast<ProcessBodyRemoval>(bodyUpdate);
	downedManagerSlot = reinterpret_cast<const uintptr_t*>(ReassembleRelativeTarget(bodies, 3, 7));
	historySlot = reinterpret_cast<const uintptr_t*>(ReassembleRelativeTarget(release, 3, 7));
	releaseHistory = reinterpret_cast<ReleaseHistory>(ReassembleRelativeTarget(release + 10, 1, 5));
	if (!historySlot || !releaseHistory || !downedManagerSlot || !processBodyRemoval) return false;
	attachedItemUpdate = Signature("Soldier.equipmentUpdate", "40 53 48 83 EC 20 48 8B D9 E8 ?? ?? ?? ?? 48 8B CB E8 ?? ?? ?? ?? 8B 83 ?? ?? 00 00 89 83 ?? ?? 00 00 48 83 C4 20 5B C3");
	auto transform = reinterpret_cast<void*>(Signature("Soldier.transform", "48 89 5C 24 10 56 48 83 EC 40 8B 42 50 48 8B DA 89 81 B0 00 00 00 48 8B F1 8B 42 54 89 81 B4 00 00 00"));
	const auto binding = Signature("Soldier.squadBinding", "48 89 B3 ?? ?? 00 00 48 8B 46 20 48 89 83 ?? ?? 00 00 48 8B 3D ?? ?? ?? ?? 48 8B CF E8");
	if (!Together(registerActorAddress, binding) ||
		!Field(binding, 3, Layout::squad, 0x4400, 0x4700) ||
		!Field(binding, 14, Layout::navigation, 0x4400, 0x4700) ||
		Layout::squad != Layout::navigation + 8) return false;
	const auto combat = Compatibility::LocalSignature("Soldier.statsLoad", init,
		{0x48,0x8B,0x93,-1,-1,0,0,0x4C,0x8D,0x0D,-1,-1,-1,-1,0x48,0x8B,0xC8,0x41,0xB8,0x54,0x1B,0x14,0,0xE8});
	if (!Compatibility::Check("Soldier.stats", Field(combat, 3, Layout::soldierStats, 0x4200, 0x4400))) return false;
	const auto bind = Signature("Soldier.equipmentBinding", "48 8D 05 ?? ?? ?? ?? 48 89 87 ?? ?? 00 00 66 89 9F ?? ?? 00 00 48 89 9F ?? ?? 00 00 C7 87");
	uint32_t offset{}, clear{}, callback{}, updateField{}, cacheField{};
	if (!attachedItemUpdate || !transform || !bind ||
		ReassembleRelativeTarget(bind, 3, 7) != reinterpret_cast<uintptr_t>(transform) ||
		!Field(bind, 10, offset, 0x1400, 0x2000) || !Field(bind, 17, clear, 0x1400, 0x2200, 4) ||
		!Field(bind, 24, callback, 0x1400, 0x2200) || clear != offset + 0xC4 || callback != offset + 8 ||
		!Field(attachedItemUpdate, 24, updateField, 0x1400, 0x2400, 4) ||
		!Field(attachedItemUpdate, 30, cacheField, 0x1400, 0x2400, 4) || cacheField != updateField + 0x9C || updateField != offset + 0x244) return false;
	// The equipment model begins after the 0xC0-byte item header.
	Layout::equipmentContext = offset + 0xC0;
	managerSlot = ReassembleRelativeTarget(init + 0x20, 3, 7);
	if (!Data(managerSlot) || !Data(reinterpret_cast<uintptr_t>(downedManagerSlot)) ||
		!Data(reinterpret_cast<uintptr_t>(historySlot)) || !Code(reinterpret_cast<uintptr_t>(releaseHistory))) return false;
	auto target = reinterpret_cast<void*>(init);
	findStageRecord = reinterpret_cast<Lookup>(lookup);
	return hooks.Add(transform, &UpdateEquipmentTransform, reinterpret_cast<void**>(&originalEquipmentTransform)) &&
		hooks.Add(target, &InitializeActor, reinterpret_cast<void**>(&originalInitialize));
}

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

// EnemyManager_AddActor uses 16-byte slots. Inspect only live manager entries.
struct ManagerEntry { uintptr_t reserved, actor; };
static std::span<const ManagerEntry> Actors()
{
	const auto manager = *reinterpret_cast<const uintptr_t*>(managerSlot);
	if (!manager || !IsReadableCommittedAddress(manager + 0x3F)) return {};
	const auto count = *reinterpret_cast<const uint32_t*>(manager + 0x30);
	const auto slots = *reinterpret_cast<const uintptr_t*>(manager + 0x38);
	if (!slots || !count || count > MaxManagerSlots || !IsReadableCommittedAddress(slots) ||
		!IsReadableCommittedAddress(slots + sizeof(ManagerEntry) * count - 1)) return {};
	return {reinterpret_cast<const ManagerEntry*>(slots), count};
}

// A downed soldier has a second GV node. Its model can still call back
// into the source (+92ABA0) after the soldier leaves its squad. +8BF840
// copies the full source handle, including generation, to body +4390.
static bool DownedBodiesReleased(uintptr_t actor)
{
	const auto manager = *downedManagerSlot;
	if (!manager) return true;
	if (!IsReadableCommittedAddress(manager + 0x28) ||
		!IsReadableCommittedAddress(manager + 0x227)) return false;
	const auto owner = *reinterpret_cast<const uint64_t*>(actor + 0x10);
	if (!owner) return false;
	const auto slots = reinterpret_cast<const uintptr_t*>(manager + 0x28);
	// Preflight every match before making changes. Native bodies and
	// recycled slots must never be targeted by name or ID alone.
	uintptr_t matches[64];
	unsigned count = 0;
	for (unsigned i = 0; i < 64; ++i)
	{
		const auto body = slots[i];
		if (!body) continue;
		if (!IsReadableCommittedAddress(body + 0x4397)) return false;
		if (*reinterpret_cast<const uint64_t*>(body + 0x4390) != owner) continue;

		if (!IsReadableCommittedAddress(body + 0x4447) || !IsReadableCommittedAddress(body + 0x10) ||
			!*reinterpret_cast<const uintptr_t*>(body + 0x4440) ||
			*reinterpret_cast<const uint32_t*>(body + 0x440C) !=
				*reinterpret_cast<const uint32_t*>(actor + 0x18)) return false;
		const auto handle = *reinterpret_cast<const uint64_t*>(body + 0x10);
		const auto node = handle & 0x000FFFFFFFFFFFFFull;
		if (!node || !IsReadableCommittedAddress(node + 0x37) ||
			!IsReadableCommittedAddress(node + 0x97) ||
			*reinterpret_cast<const uint64_t*>(node + 0x30) != handle ||
			*reinterpret_cast<const uintptr_t*>(node + 0x90) != body) return false;
		matches[count++] = body;
	}
	// Setting bit 10 and waiting for another update lets the hidden
	// soldier re-equip against a missing model (+A17544). Run the game's
	// removal branch now, then retire its source in this same update.
	for (unsigned i = 0; i < count; ++i)
	{
		const auto body = matches[i];
		const auto handle = *reinterpret_cast<const uint64_t*>(body + 0x10);
		const auto node = handle & 0x000FFFFFFFFFFFFFull;
		auto& flags = *reinterpret_cast<uint32_t*>(body + 0x4404);
		flags |= 0x400;
		if (!processBodyRemoval(body) ||
			(IsReadableCommittedAddress(node + 0x37) &&
			*reinterpret_cast<const uint64_t*>(node + 0x30) == handle)) return false;
		TrainerLog::Write("Downed body unlinked id=%08X handle=%llX",
			*reinterpret_cast<const uint32_t*>(actor + 0x18), handle);
	}
	return true;
}

// EnemySquad_AddActor stores a pointer independently of the manager.
// EnemyManager_RemoveActor only clears the latter. A stale squad member
// would be virtual-called by the next squad update at +80D0BA.
static void DetachMember(uintptr_t squad, uintptr_t actor)
{
	if (!squad || !actor || !IsReadableCommittedAddress(squad + 0x28) ||
		!IsReadableCommittedAddress(squad + 0x6B)) return;
	auto& count = *reinterpret_cast<uint32_t*>(squad + 0x68);
	for (uintptr_t slot = squad + 0x30; slot <= squad + 0x60; slot += 0x10)
	{
		auto& member = *reinterpret_cast<uintptr_t*>(slot);
		if (member != actor) continue;
		member = 0;
		*reinterpret_cast<uint32_t*>(slot - 8) = 0;
		if (count) --count;
	}
}

// Soldier_UpdatePerception (+833FF0) passes AI+30 to +82B700. Each
// observer keeps its own references even after the squad slot is cleared.
// Mirror its entry retirement path before the target's vtable goes away.
static unsigned ForgetSoldier(uintptr_t ai, uintptr_t actor)
{
	if (!ai || !actor) return 0;
	const auto perception = ai + 0x30;
	if (!IsReadableCommittedAddress(perception + 0x40) ||
		!IsReadableCommittedAddress(perception + 0x4E917)) return 0;
	auto& count = *reinterpret_cast<uint32_t*>(perception + 0x40);
	auto& selected = *reinterpret_cast<uintptr_t*>(perception + 0x4E900);
	auto& last = *reinterpret_cast<uintptr_t*>(perception + 0x4E910);
	if (last == actor) last = 0;
	unsigned removed = 0;
	for (unsigned index = 0; index < 58; ++index)
	{
		const auto entry = perception + 0x50 + index * 0x1590;
		auto& active = *reinterpret_cast<uint32_t*>(entry + 0x40);
		if (!active) continue;
		const auto type = *reinterpret_cast<const uint32_t*>(entry + 0x5C);
		if ((type != 1 && type != 4) || *reinterpret_cast<const uintptr_t*>(entry + 0x60) != actor)
			continue;
		if (selected == entry)
		{
			*reinterpret_cast<uint32_t*>(entry + 0x44) &= ~4u;
			selected = 0;
		}
		active = 0;
		if (count) --count;
		++removed;
	}
	return removed;
}

// +909E60 marks the slot. +909A00 can still call through its actor until
// +9091D0 drains the buffer. Never free a soldier while the slot is live.
static bool HistoryReleased(uintptr_t actor)
{
	const auto history = *historySlot;
	if (!history) return true;
	if (!IsReadableCommittedAddress(history + 0x28F)) return false;
	for (unsigned i = 0; i < 16; ++i)
	{
		const auto entry = history + 0x10 + i * 0x28;
		if (*reinterpret_cast<const uintptr_t*>(entry + 8) != actor) continue;
		if (!(*reinterpret_cast<const uint32_t*>(entry + 0x20) & 4))
		{
			releaseHistory(history, actor);
			TrainerLog::Write("Soldier release requested id=%08X slot=%u",
				*reinterpret_cast<const uint32_t*>(actor + 0x18), i);
		}
		return false;
	}
	return true;
}

// Soldier_InitializeEquipmentAttachments (+832110) stores a controller
// handle at +4530. Its +9AE040 update follows motion -> model even while
// hidden. Release it before the destructor clears the soldier's model.
static bool ReleaseEquipment(uintptr_t actor)
{
	if (!IsReadableCommittedAddress(actor + 0x4537)) return false;
	const auto handle = *reinterpret_cast<const uint64_t*>(actor + 0x4530);
	if (!handle) return true;
	const auto node = handle & 0x000FFFFFFFFFFFFFull;
	if (!node || !IsReadableCommittedAddress(node + 0x37)) return false;
	const auto generation = reinterpret_cast<const uint64_t*>(node + 0x30);
	if (*generation != handle) return true; // Already retired or recycled.
	const auto owner = *reinterpret_cast<const uint64_t*>(actor + 0x10);
	if (!owner || !requestDestroy || !IsReadableCommittedAddress(node + 0xAF) ||
		*reinterpret_cast<const uint64_t*>(node + 0xA0) != owner ||
		*reinterpret_cast<const uintptr_t*>(node + 0xA8) != actor + 0x2C0) return false;
	const bool hasItems = *reinterpret_cast<const uint64_t*>(node + 0x90) != 0;
	releasedControllers[releaseIndex++ % releasedControllers.size()] = {handle, actor + 0x2C0};
	requestDestroy(handle);
	// The controller's +90 list isn't a GV child list. Invalidating its
	// handle only queues +9AE270, which retires the items at end of tick.
	// Let it run with both models intact before allowing body removal.
	return !hasItems && (!IsReadableCommittedAddress(node + 0x37) || *generation != handle);
}

// +8FC580 saves the first effect at +DF0. +8A6FF0 can attach another
// without saving its handle. Both read through the model slot at +540
// on every update (+AE198D), even after the soldier has died.
static bool ReleaseModelEffects(uintptr_t actor)
{
	constexpr uint64_t mask = 0x000FFFFFFFFFFFFFull;
	const auto owner = *reinterpret_cast<const uint64_t*>(actor + 0x10);
	const auto parent = owner & mask;
	if (!parent || !requestDestroy || !modelEffectUpdate || !IsReadableRange(parent, 0x98) ||
		*reinterpret_cast<const uint64_t*>(parent + 0x30) != owner ||
		*reinterpret_cast<const uintptr_t*>(parent + 0x90) != actor) return false;

	const auto release = [actor](uintptr_t node, uint64_t handle) {
		if (!IsReadableRange(node, 0xA8) ||
			*reinterpret_cast<const uintptr_t*>(node + 0xA0) != actor + 0x540) return false;
		requestDestroy(handle);
		return !IsReadableRange(node + 0x30, 8) ||
			*reinterpret_cast<const uint64_t*>(node + 0x30) != handle;
	};
	auto child = *reinterpret_cast<const uintptr_t*>(parent + 0x38);
	for (unsigned count = 0; child; ++count)
	{
		if (count >= 64 || !IsReadableRange(child, 0x50)) return false;
		// Unlinking changes the sibling links.
		const auto next = *reinterpret_cast<const uintptr_t*>(child + 0x48);
		if (*reinterpret_cast<const uintptr_t*>(child + 8) == modelEffectUpdate)
		{
			const auto handle = *reinterpret_cast<const uint64_t*>(child + 0x30);
			if ((handle & mask) != child || !release(child, handle)) return false;
		}
		child = next;
	}
	// A detached effect can still be scheduled. Ignore recycled handles.
	const auto saved = *reinterpret_cast<const uint64_t*>(actor + 0xDF0);
	const auto node = saved & mask;
	if (!node || !IsReadableRange(node, 0x38) ||
		*reinterpret_cast<const uint64_t*>(node + 0x30) != saved) return true;
	return *reinterpret_cast<const uintptr_t*>(node + 8) == modelEffectUpdate && release(node, saved);
}

static bool DestroySoldier(uintptr_t actor)
{
	using Destroy = void*(__fastcall*)(uintptr_t, unsigned);
	const auto destroy = **reinterpret_cast<Destroy const* const*>(actor);
	// Attached items (+B61E00 -> +9B6290) still read the model while
	// history is draining. Retire them before either model can disappear.
	if (!destroy || !HistoryReleased(actor) || !ReleaseEquipment(actor) ||
		!ReleaseModelEffects(actor) || !DownedBodiesReleased(actor)) return false;
	const auto manager = *reinterpret_cast<const uintptr_t*>(managerSlot);
	if (manager && IsReadableCommittedAddress(manager + 0x87))
	{
		auto& current = *reinterpret_cast<uintptr_t*>(manager + 0x80);
		if (current == actor) current = 0;
	}
	unsigned removed = 0;
	for (const auto& slot : Actors())
	{
		const auto observer = slot.actor;
		if (!observer || observer == actor || !IsReadableCommittedAddress(observer + 0x42BF)) continue;
		removed += ForgetSoldier(*reinterpret_cast<const uintptr_t*>(observer + 0x42B8), actor);
	}
	DetachMember(*reinterpret_cast<const uintptr_t*>(actor + Layout::squad), actor);
	TrainerLog::Write("Removing soldier id=%08X perception entries=%u",
		*reinterpret_cast<const uint32_t*>(actor + 0x18), removed);
	lastSoldierRemoval = GetTickCount64();
	destroy(actor, 1);
	return true;
}

static void DiscardSoldier(NpcProgramId program, uint32_t identity, uintptr_t actor)
{
	if (DestroySoldier(actor)) return;
	Remember(program, identity, actor);
	spawned[tracked - 1].retire = retirementPending = true;
}

static uintptr_t rebelVtable{};
static uintptr_t squadVtable{};
static const uintptr_t* currentSpawnSquad{};

// GCL_SpawnEnemySquadActor -> GCL_CreateEnemySquad -> EnemyManager_RegisterSquad.
// The last routine appends without a capacity check. Only enable expansion
// when we can verify the registry, squad class and scoped spawn context.
static bool ResolveSquadCreation()
{
	const auto wrapper = Signature("Squad.spawn", "48 89 5C 24 08 57 48 83 EC 20 48 BF 00 00 00 22 00 00 00 07 B9 A0 00 00 00 48 8B D7 E8");
	const auto reg = Signature("Squad.register", "44 8B 59 20 45 33 C9 4C 8B 51 28 45 85 DB 7E 14 49 8B 02 39 50 18 74 0E 41 FF C1 49 83 C2 08 45 3B CB 7C EC 33 C0 48 63 50 24 48 8B 48 28 4C 89 04 D1 FF 40 24 49 89 40 20 B0 01 4C 89 05");
	if (!wrapper || !reg) return false;
	const auto call = Compatibility::LocalSignature("Squad.create", wrapper,
		{0x48,0x8B,0xCB,0xE8,-1,-1,-1,-1,0x85,0xC0,0x78});
	if (!call) return false;
	const auto create = ReassembleRelativeTarget(call + 3, 1, 5);
	if (!Compatibility::Code(create)) return false;
	const auto ctor = Compatibility::LocalSignature("Squad.class", create,
		{0x48,0x8D,5,-1,-1,-1,-1,0x48,0x89,7,0xEB,3,0x49,0x8B,0xFE,0x48,0x89,0xBE,0x90,0,0,0});
	const auto add = Compatibility::LocalSignature("Squad.append", create,
		{0x4C,0x8B,0x86,0x90,0,0,0,0x8B,0x52,0x18,0x48,0x8B,0xCD,0xE8});
	if (!ctor || !add || ReassembleRelativeTarget(add + 13, 1, 5) != reg) return false;
	const auto table = ReassembleRelativeTarget(ctor, 3, 7);
	const auto context = ReassembleRelativeTarget(reg + 59, 3, 7);
	if (!Compatibility::Data(table) || !Compatibility::Data(context) || context != managerSlot + 8) return false;
	squadVtable = table;
	currentSpawnSquad = reinterpret_cast<const uintptr_t*>(context);
	return true;
}

// Keep the game's four members per squad. Additional squads are owned by
// the stage and can be reused even after their last member was removed.
struct SquadPlan
{
	uintptr_t existing{}, team{};
	uint32_t id{}, faction{}, group{}, area{};
	explicit operator bool() const { return existing || id; }

	uintptr_t Acquire() const
	{
		if (existing) return ControllerHasFreeActorSlot(existing) ? existing : 0;
		if (!id || !currentSpawnSquad || *currentSpawnSquad) return 0;
		const auto count = reinterpret_cast<const uint32_t*>(team + 0x24);
		const auto before = *count;
		if (before >= *reinterpret_cast<const uint32_t*>(team + 0x20)) return 0;
		// Squad only. Never replay the stage's member list, reinforcements
		// or event callbacks. Register the requested soldier separately.
		uint8_t script[]{
			0x6D,0x2A,0xA7,0x92,0x65,9,6,0x79,0x69,7,0x0D,0,0,0,0,
			0x58,'s',0xE5,0x30,0x3B,6,0,0,0,
			0x5C,'b',0xEF,0xCA,0x9E,6,0,0,0,6,0,0,0,
			0x55,'t',0x65,0xF2,0x3B,0xC9,0,0
		};
		static_assert(sizeof(script) == 45);
		std::memcpy(script + 11, &id, 4);
		std::memcpy(script + 21, &faction, 3);
		std::memcpy(script + 30, &group, 3);
		std::memcpy(script + 34, &area, 3);
		const auto savedId = *Boss::currentIdentity, savedResult = *Boss::gclResult;
		reinterpret_cast<RunGclScript>(runGclScriptAddress)(script, nullptr, 0);
		*Boss::currentIdentity = savedId;
		*Boss::gclResult = savedResult;
		if (*count != before + 1 || *currentSpawnSquad) return 0;
		const auto list = *reinterpret_cast<const uintptr_t* const*>(team + 0x28);
		const auto squad = list[before];
		if (!IsReadableRange(squad, 0xDC) || *reinterpret_cast<const uintptr_t*>(squad) != squadVtable ||
			*reinterpret_cast<const uint32_t*>(squad + 0x18) != id ||
			*reinterpret_cast<const uintptr_t*>(squad + 0x20) != team ||
			*reinterpret_cast<const uint32_t*>(squad + 0x68) || !ControllerHasFreeActorSlot(squad)) return 0;
		TrainerLog::Write("Created soldier squad %08X faction=%06X area=%06X", id, faction, area);
		return squad;
	}
};

static SquadPlan PlanSquad(uintptr_t table, uint32_t preferredArea = 0)
{
	if (!table) return {};
	bool room = false;
	uintptr_t donor = 0, available = 0;
	for (const auto& slot : Actors())
	{
		const auto actor = slot.actor;
		if (!actor) { room = true; continue; }
		if (*reinterpret_cast<const uintptr_t*>(actor) != table ||
			!HasVitals(actor, Layout::soldierStats, 0x31C)) continue;
		const auto squad = *reinterpret_cast<const uintptr_t*>(actor + Layout::squad);
		if (!ControllerContainsActor(squad, actor) || !*reinterpret_cast<const uintptr_t*>(squad + 0x20)) continue;
		const bool matches = preferredArea && *reinterpret_cast<const uint32_t*>(squad + 0xD8) == preferredArea;
		if (!donor || matches) donor = squad;
		if ((!available || matches) && ControllerHasFreeActorSlot(squad)) available = squad;
	}
	if (!room || !donor) return {};
	if (available) return {available};
	if (!squadVtable || *reinterpret_cast<const uintptr_t*>(donor) != squadVtable) return {};
	const auto team = *reinterpret_cast<const uintptr_t*>(donor + 0x20);
	const auto manager = *reinterpret_cast<const uintptr_t*>(managerSlot);
	if (!IsReadableRange(team, 0x30) || !IsReadableRange(manager, 0x17C)) return {};
	const auto faction = *reinterpret_cast<const uint32_t*>(team + 0x18);
	const auto mask = *reinterpret_cast<const uint32_t*>(team + 0x1C);
	const auto teams = *reinterpret_cast<const uintptr_t* const*>(manager + 0x28);
	const auto size = *reinterpret_cast<const uint32_t*>(manager + 0x20);
	if (!faction || faction > 0xFFFFFF || !size || size > 4 ||
		!IsReadableRange(reinterpret_cast<uintptr_t>(teams), size * sizeof(uintptr_t))) return {};
	// The GCL constructor maps the faction to a mask, then indexes the team
	// array. A missing faction would pass a null team to the registration call.
	unsigned index = 0;
	while (index < size && *reinterpret_cast<const uint32_t*>(manager + 0x15C + 8 * index) != faction) ++index;
	if (index == size || index >= *reinterpret_cast<const uint32_t*>(manager + 0x1C) ||
		teams[index] != team || mask != (1u << index)) return {};
	const auto capacity = *reinterpret_cast<const uint32_t*>(team + 0x20);
	const auto count = *reinterpret_cast<const uint32_t*>(team + 0x24);
	const auto list = *reinterpret_cast<const uintptr_t* const*>(team + 0x28);
	if (!capacity || capacity > 64 || count > capacity ||
		!IsReadableRange(reinterpret_cast<uintptr_t>(list), capacity * sizeof(uintptr_t))) return {};
	const uint32_t base = table == rebelVtable ? 0x01F4C100 : 0x01F4C200;
	std::array<bool, (SpawnLimit + 3) / 4> used{};
	for (unsigned i = 0; i < count; ++i)
	{
		const auto squad = list[i];
		if (!IsReadableRange(squad, 0x70)) return {};
		const auto key = *reinterpret_cast<const uint32_t*>(squad + 0x18) - base;
		if (key >= used.size()) continue;
		used[key] = true;
		if (*reinterpret_cast<const uintptr_t*>(squad) == squadVtable &&
			*reinterpret_cast<const uintptr_t*>(squad + 0x20) == team &&
			!*reinterpret_cast<const uint32_t*>(squad + 0x68) && ControllerHasFreeActorSlot(squad)) return {squad};
	}
	const auto group = *reinterpret_cast<const uint32_t*>(donor + 0xD4);
	const auto area = *reinterpret_cast<const uint32_t*>(donor + 0xD8);
	if (count == capacity || !group || group > 0xFFFFFF || !area || area > 0xFFFFFF) return {};
	for (unsigned k = 0; k < used.size(); ++k)
		if (!used[k]) return {0, team, base + k, faction, group, area};
	return {};
}

static uintptr_t FindController(uintptr_t table, uintptr_t actor = 0)
{
	if (!table) return 0;
	for (const auto& slot : Actors())
	{
		const auto other = slot.actor;
		if (!other || other == actor || !IsReadableCommittedAddress(other) ||
			*reinterpret_cast<const uintptr_t*>(other) != table)
			continue;
		const auto controller = *reinterpret_cast<const uintptr_t*>(other + Layout::squad);
		if (ControllerContainsActor(controller, other) && ControllerHasFreeActorSlot(controller))
			return controller;
	}
	return 0;
}

static bool StartSoldier(uintptr_t actor, const FrogPost& post);
static bool localPostsReady{};
static thread_local uintptr_t startingPmc{};
// EnemyManager registers hit volumes inside the spawn command, before
// Remember can store the completed actor and its generation.
static thread_local uint32_t registeringFriendly{}, registeringHostile{};

static uintptr_t RegisteredSoldier(uint32_t identity)
{
	for (const auto& slot : Actors())
		if (slot.actor && *reinterpret_cast<const uint32_t*>(slot.actor + 0x18) == identity) return slot.actor;
	return 0;
}

static bool HasSoldierSpace()
{
	return std::ranges::any_of(Actors(), [](const auto& slot) { return !slot.actor; });
}

// A restored soldier sets +45AC bit 28 and starts in state 6, bypassing
// normal patrol selection. Never substitute a saved record for a fresh spawn.
static bool FreshIdentity(uint32_t identity)
{
	const auto state = *reinterpret_cast<const uintptr_t*>(playerStateSlot);
	if (!state || !IsReadableCommittedAddress(state + 0x2F)) return false;
	if (RegisteredSoldier(identity)) return false;
	return !findStageRecord(0x16B90D, *reinterpret_cast<const uint32_t*>(state + 0x2C), identity);
}

// The Cove Valley call supplies the model's local frame. Match the argument
// template and validate both procedure IDs from the live call. A renumbered
// call is safe only when both target procedures still have their known bodies.
static const uint8_t* CoveValleyCall(NpcProgramId program)
{
	StageScript script;
	if (!script.Read()) return nullptr;
	if (program == NpcProgramId::SouthAmericaRebel)
	{
		// Use one armed reinforcement with an empty event callback. The
		// opening captives have their own rescue and equipment scripts.
		const auto call = script.Find(0x46010E, 22, 42, [](const uint8_t* p) {
			return p[0] == 0x7D && p[1] == 0x28 && Hash(p + 4, 33) == 0xA5DF81D4 &&
				p[39] == 0xC3 && p[40] == 0xC2 && !p[41];
		});
		if (!call) return nullptr;
		const auto spawn = script.Procedure(call[2] | call[3] << 8);
		const auto callback = script.Procedure(call[37] | call[38] << 8);
		return spawn.size() == 317 && Hash(spawn.data(), spawn.size()) == 0xEE696366 &&
			callback.size() == 2 && callback[0] == 0x81 && !callback[1] ? call : nullptr;
	}
	if (program != NpcProgramId::SouthAmericaPMC) return nullptr;
	const auto call = script.Find(0x46010E, 23, 46, [](const uint8_t* p) {
		return p[0] == 0x7D && p[1] == 0x2C && Hash(p + 4, 37) == 0xC78F57F2 &&
			p[43] == 0xC1 && p[44] == 0xC2 && !p[45];
	});
	if (!call) return nullptr;
	const auto spawn = script.Procedure(call[2] | call[3] << 8);
	const auto callback = script.Procedure(call[41] | call[42] << 8);
	if (spawn.size() != 522 || callback.size() != 300 ||
		Hash(callback.data(), callback.size()) != 0x4CD19AD3) return nullptr;
	// This covers both PMC command branches in the Cove Valley archive.
	return Hash(spawn.data(), spawn.size()) == 0x9004E5CB ? call : nullptr;
}

static NpcSpawnStatus Spawn(NpcProgramId program, uint32_t actorIdentity, float spawnX, float spawnZ, uintptr_t motion, Attitude attitude)
{
	char stage[9]{};
	if (!CurrentStage(stage) || std::strcmp(stage, "s02a10l")) return NpcSpawnStatus::WrongEncounter;
	const auto call = CoveValleyCall(program);
	if (!call || !localPostsReady) return NpcSpawnStatus::UnsupportedSpawnProfile;
	const bool rebel = program == NpcProgramId::SouthAmericaRebel;
	if (!HasSoldierSpace()) return NpcSpawnStatus::RegistryFull;
	Boss::Point spot{};
	if (!Boss::NearbySpot(motion, spawnX, spawnZ, false, spot)) return NpcSpawnStatus::NoClearGround;
	uint8_t create[47]{};
	std::memcpy(create, call, call[1] + 2);
	std::memcpy(create + 5, &actorIdentity, 4);
	// Bind behavior, set up navigation, then arm it. GCL advances by each
	// command's encoded length, so place the standalone terminator at the end.
	uint8_t configure[] = {
		0x6D,0x1D,0xC9,0x2B,0x08,0x04,0x06,0x43,0x80,0x5D,
		0x59,'n',0x05,0x92,0x38,0x0D,0,0,0,0, 0x59,'p',0xFB,0x59,0x54,0x0D,0xDD,0x57,0x8A,1,0,
		0x6D,0x2C,0xC9,0x2B,0x08,0x04,0x06,0x73,0xAB,0x0F,
		0x59,'e',0x1F,0xA2,0x88,0x0D,0,0,0,0, 0x58,'t',0x50,0xF9,0x55,0x06,0x34,0x90,0xE3,
		0x57,'s',0x2A,0xB3,0xE7,0x01,0x58,0x1B, 0x57,'u',0x97,0x3B,0x37,0x01,0x40,0x1F,0,
		0x6D,0x13,0xC9,0x2B,0x08,0x04,0x06,0x6C,0xA4,0x8C,
		0x59,'e',0x1F,0xA2,0x88,0x0D,0,0,0,0,0, 0
	};
	static_assert(sizeof(create) == 47 && sizeof(configure) == 31 + 46 + 21 + 1);
	if (rebel)
	{
		constexpr uint32_t rebelBehavior = 0x10B663A9;
		std::memcpy(configure + 26, &rebelBehavior, sizeof(rebelBehavior));
	}
	for (size_t offset : {0, 31, 31 + 46})
		std::memcpy(configure + offset + 16, &actorIdentity, 4);
	if (!FreshIdentity(actorIdentity)) return NpcSpawnStatus::IdentityInUse;
	const auto rebelSquad = rebel ? PlanSquad(rebelVtable).Acquire() : 0;
	if (rebel && !rebelSquad) return NpcSpawnStatus::RegistryFull;
	Capture capture{actorIdentity};
	const auto savedId = *Boss::currentIdentity, savedResult = *Boss::gclResult;
	const auto run = reinterpret_cast<RunGclScript>(runGclScriptAddress);
	active = rebel ? nullptr : &capture;
	registeringFriendly = attitude == Attitude::Friendly ? actorIdentity : 0;
	registeringHostile = rebel && attitude == Attitude::Hostile ? actorIdentity : 0;
	run(create, nullptr, 0);
	// SouthAmericaRebel_InitializeAndRegister (+8F24E0) adds the actor
	// directly to EnemyManager, bypassing the PMC initialization hook.
	// FreshIdentity excluded this ID immediately before running the call.
	const auto actor = rebel ? RegisteredSoldier(actorIdentity) : capture.actor;
	const bool valid = actor && (!rebel || *reinterpret_cast<const uintptr_t*>(actor) == rebelVtable);
	if (valid) run(configure, nullptr, 0);
	registeringFriendly = registeringHostile = 0;
	active = nullptr;
	*Boss::currentIdentity = savedId;
	*Boss::gclResult = savedResult;
	if (!valid) return NpcSpawnStatus::ActorCaptureFailed;
	uintptr_t& navigationContext = *reinterpret_cast<uintptr_t*>(actor + Layout::navigation);
	uintptr_t& controller = *reinterpret_cast<uintptr_t*>(actor + Layout::squad);
	if (!ControllerContainsActor(controller, actor))
	{
		const auto sharedController = rebel && ControllerHasFreeActorSlot(rebelSquad) ? rebelSquad :
			FindController(*reinterpret_cast<const uintptr_t*>(actor), actor);
		if (sharedController != 0)
		{
			// Register with an existing squad of the same soldier class.
			using RegisterActorWithController = void(__fastcall*)(void* controller, void* actor);
			auto registerActor = reinterpret_cast<RegisterActorWithController>(registerActorAddress);
			registerActor(reinterpret_cast<void*>(sharedController), reinterpret_cast<void*>(actor));
		}
	}

	const auto combatContext = *reinterpret_cast<const uintptr_t*>(actor + Layout::soldierStats);
	if (rebel) TrainerLog::Write("Rebel id=%08X registered=%d navigation=%d combat=%d",
		actorIdentity, ControllerContainsActor(controller, actor), !!navigationContext, !!combatContext);
	if (!navigationContext || !controller || !ControllerContainsActor(controller, actor) ||
		!combatContext || !IsReadableCommittedAddress(combatContext + 0x358))
	{
		DiscardSoldier(program, actorIdentity, actor);
		return NpcSpawnStatus::ActorInitializationFailed;
	}

	Remember(program, actorIdentity, actor);
	auto& record = spawned[tracked - 1];
	record.attitude = attitude;
	// The native route may begin in an unloaded area. Bind its initial
	// waypoint before the engine decides whether to activate this actor.
	record.post.cursor = *reinterpret_cast<const uintptr_t*>(actor + 0x42D8) + 0x30;
	record.post.home = record.post.turn = {spot.x, spot.y - 700.f, spot.z};
	startingPmc = actor;
	const bool started = StartSoldier(actor, record.post);
	startingPmc = 0;
	if (!started || !MoveActor(actor, spot))
	{
		--tracked;
		DiscardSoldier(program, actorIdentity, actor);
		return NpcSpawnStatus::ActorInitializationFailed;
	}
	reinterpret_cast<void(__fastcall*)(uintptr_t)>(restoreActorVitalsAddress)(combatContext);
	return NpcSpawnStatus::Success;
}

// GCL_RunScript accepts a private argument frame. Replay just the verified
// D0B817 command, never a wave, reinforcement trigger or event soldier.
// Arguments after the generated identity come from each stage's first squad.
struct FrogProfile
{
	const char* stage;
	unsigned size;
	uint32_t hash;
	uint64_t args[12];
};
static constexpr FrogProfile frogStages[] = {
	{"s01a40l",187,0x9F9ED625,{0,0xA3A553,0,0xA3A553,0,0x2FA53B,0}},
	{"s02a50l",166,0xA325A56B,{0,0x3C5B87,0,0x6E508B}},
	{"s02a60l",187,0xDBA16AB8,{0,0x16CC23,1,0xA00,0,2,0,3,0x16B6AE,0x87B698,0xC65978,6000}},
	{"s04a30l",166,0xA9C621E2,{0,0x03F1C0,0,0x03F1C0,0,0xF4BCC7,0x16CC23}},
	{"s05a10l",175,0xFE58947D,{0,0x16CC23,0x16CC51,1,0,2,0xC9CCFF,0xB50AB2,0xF98A9B,392,0x410A95}},
	{"s05a20l",167,0xD391F8A9,{0,0x16CC23,0x200006,0x9D0D82,0x6251D7,0x9EB1D6,548}},
};
static uintptr_t frogVtable{};
using BeginPatrol = void(__fastcall*)(uintptr_t);
static BeginPatrol beginPatrol{};
// Both soldier profiles use the state machine at +E7D0. Verify the
// specific actor's patrol method before starting it after registration.
static bool StartSoldier(uintptr_t actor, const FrogPost& post)
{
	const auto table = *reinterpret_cast<const uintptr_t*>(actor);
	if (!beginPatrol || !table || !IsReadableRange(table + 0x1C0, sizeof(uintptr_t)) ||
		*reinterpret_cast<const BeginPatrol*>(table + 0x1C0) != beginPatrol) return false;
	if (!(*reinterpret_cast<const uint32_t*>(actor + Layout::patrolFlags) & 0x10)) return false;
	const auto machine = *reinterpret_cast<const uintptr_t*>(actor + 0xE7D0);
	const auto route = *reinterpret_cast<const uintptr_t*>(actor + 0x42D8);
	if (!machine || !IsReadableCommittedAddress(machine + 0x57) ||
		*reinterpret_cast<const uintptr_t*>(machine + 0x50) != actor ||
		!*reinterpret_cast<const uintptr_t*>(machine + 0x20) ||
		!route || !IsReadableCommittedAddress(route + 0x77) ||
		!*reinterpret_cast<const uintptr_t*>(actor + 0x42B8)) return false;
	beginPatrol(actor);
	const auto state = *reinterpret_cast<const uint32_t*>(machine + 8);
	const auto path = *reinterpret_cast<const uint32_t*>(route + 0x74);
	TrainerLog::Write("Soldier startup id=%08X state=%u route=%06X",
		*reinterpret_cast<const uint32_t*>(actor + 0x18), state, path);
	// Soldier_SelectInitialState (+831A60) can enter alert states 3/4
	// directly. There is no patrol waypoint until the squad stands down.
	// Keep the local post for that transition, but reject a missing or
	// unrelated route when the soldier actually starts on patrol.
	return (!post.path && !startingPmc) || post.applied || (!path && (state == 3 || state == 4));
}

static const FrogProfile* FrogStage(const char* stage)
{
	for (const auto& profile : frogStages)
		if (!std::strcmp(profile.stage, stage)) return &profile;
	return nullptr;
}

static bool FrogCommand(const FrogProfile& profile, uint8_t (&script)[256])
{
	StageScript stage;
	if (profile.size < 12 || profile.size >= sizeof(script) || !stage.Read()) return false;
	const auto data = stage.Block(static_cast<uint32_t>(NpcProgramId::HavenTrooper), profile.size, profile.hash);
	if (!data || data[0] != 0x6D || data[1]+2u != profile.size || data[10] != 0x41 || data[profile.size-1]) return false;
	std::memcpy(script, data, 11);
	unsigned end = 11;
	for (unsigned at = 11; at < profile.size-1;)
	{
		const unsigned tag = data[at];
		if (tag < 0x54 || tag > 0x5D || at+5 >= profile.size) return false;
		const unsigned header = tag == 0x5D ? 2 : 1;
		const unsigned size = header + (header == 2 ? data[at+1] : tag-0x50);
		if (size < header+4 || at+size >= profile.size) return false;
		const auto key = data + at + header + 1;
		const unsigned option = key[0] | key[1]<<8 | key[2]<<16;
		if (option != 0x39D643 && option != 0x9CFB8B && option != 0xB34CE5)
		{
			std::memcpy(script+end, data+at, size);
			end += size;
		}
		at += size;
	}
	script[1] = static_cast<uint8_t>(end-1);
	script[end] = script[end+1] = 0;
	// Wolf's proc514 applies the native 0x200000 actor option separately.
	// Keep its arg1 binding but exclude the following fixed-size stage table.
	if (!std::strcmp(profile.stage, "s04a30l"))
	{
		const auto flags = stage.Block(0xC62349, 27, 0x1F04C287);
		if (!flags || end + 28 >= sizeof(script)) return false;
		std::memcpy(script+end+1, flags, 27);
		script[end+28] = 0;
	}
	return true;
}

// s01a40l stacks three combat floors above the street. Proc 741's
// A3A553 / 2FA53B routes are the scripted rooftop entrance. These are
// native patrol and alert paths chosen by the swept spawn floor instead.
struct FrogPatrol { uint32_t area, patrol, alert; };
static FrogPatrol ActOnePatrol(const Boss::Point& spot)
{
	if (spot.y > 13300.f) return {0x329E50, 0x83A553, 0x0FA53B};
	if (spot.y > 8300.f)
	{
		if (spot.z < -63000.f)
			return spot.x < -87500.f ? FrogPatrol{0x329E70, 0x83A677, 0x0FA65F} :
				FrogPatrol{0x329E70, 0x83A653, 0x0FA63B};
		return spot.x < -88500.f ? FrogPatrol{0x329E70, 0xC3A65C, 0x4FA644} :
			FrogPatrol{0x329E70, 0xC3A6B3, 0x4FA69B};
	}
	if (spot.y < 3300.f) return {0x329EB0, 0x83A853, 0x0FA83B};
	if (spot.z < -63000.f) return {0x329E90, 0x83A757, 0x2FBF7B};
	if (spot.x < -83000.f) return {0x329E90, 0x83A757, 0x6FA740};
	return {0x329E90, 0x83A753, 0x0FA73B};
}

// s02a60l allocates squad slots across the entire map. A missing patrol
// falls back to that squad's nearest path, including scripted cliff jumps.
// Use the first squad's two stationary routines, preserving their native
// actions and timers. Only the copy's resolved coordinates are local.
static constexpr uint32_t ActTwoPatrol = 0x16B6AE, ActTwoGuard = 0x16BEAE;
// s05a10l, area 329E31. Route 132 starts with a stationary sentry
// action. Its later scripted handoff belongs to the native encounter.
static constexpr uint32_t DeckGuard = 0x010A96;
using SetWaypoint = void(__fastcall*)(uintptr_t, int);
static SetWaypoint originalWaypoint{};

static bool NeedsDeckGuard()
{
	int balance = 0;
	for (size_t i = 0; i < tracked; ++i)
	{
		const auto& record = spawned[i];
		if (record.program == NpcProgramId::HavenTrooper && !record.retire)
			balance += record.post.path == DeckGuard ? 1 : -1;
	}
	return balance <= 0;
}

static Boss::Point DeckPost(Boss::Point center)
{
	// Deck waypoints are 250 above the floor. GroundSpot adds 700 + 12.
	center.y -= 462.f;
	return center;
}

static FrogPost MakePost(uintptr_t motion, Boss::Point center, bool patrol)
{
	FrogPost post{};
	post.path = ActTwoGuard;
	post.home = post.turn = {center.x, center.y - 700.f, center.z};
	if (!patrol) return post;
	const auto player = reinterpret_cast<const float*>(motion + 0x10);
	const float heading = std::atan2(center.z - player[2], center.x - player[0]);
	for (float offset : {0.f, 0.785398f, -0.785398f, 1.570796f, -1.570796f})
	{
		const float dx = 3200.f * std::cos(heading + offset), dz = 3200.f * std::sin(heading + offset);
		Boss::Point end{}, mid{};
		if (!Boss::GroundSpot(motion, center.x + dx, center.z + dz, 400.f, 700.f, end) ||
			std::abs(end.y - center.y) > 500.f ||
			!Boss::GroundSpot(motion, center.x + dx * .5f, center.z + dz * .5f, 400.f, 700.f, mid) ||
			std::abs(mid.y - (center.y + end.y) * .5f) > 180.f) continue;
		if (Boss::Trace(motion, center, end, 400.f) != Boss::SweepResult::Clear ||
			Boss::Trace(motion, {center.x,center.y+300.f,center.z}, {end.x,end.y+300.f,end.z}, 400.f)
				!= Boss::SweepResult::Clear) continue;
		post.path = ActTwoPatrol;
		post.turn = {end.x, end.y - 700.f, end.z};
		break;
	}
	return post;
}

static void PlaceWaypoint(FrogPost& post, int index)
{
	const auto& target = post.path == ActTwoPatrol && (index == 1 || index == 2) ? post.turn : post.home;
	auto& point = *reinterpret_cast<Boss::Point*>(post.cursor);
	auto& look = *reinterpret_cast<Boss::Point*>(post.cursor + 0x10);
	look.x += target.x - point.x;
	look.y += target.y - point.y;
	look.z += target.z - point.z;
	point = target;
	post.applied = true;
}

static void __fastcall SetLocalWaypoint(uintptr_t cursor, int index)
{
	originalWaypoint(cursor, index);
	if (!actorThread || !tracked) return;
	const auto path = *reinterpret_cast<const uint32_t*>(cursor + 0x44);
	if (!path) return;
	for (size_t k = 0; k < tracked; ++k)
	{
		auto& record = spawned[k];
		auto& post = record.post;
		if (post.cursor != cursor || record.retire || !IsSoldier(record.program)) continue;
		const auto actor = record.body;
		const bool first = actor == startingPmc && !post.path;
		if (!first && post.path != path) continue;
		if (*reinterpret_cast<const uintptr_t*>(cursor - 0x28) != actor ||
			*reinterpret_cast<const uintptr_t*>(actor) != record.vtable ||
			*reinterpret_cast<const uint64_t*>(actor + 0x10) != record.handle ||
			*reinterpret_cast<const uint32_t*>(actor + 0x18) != record.identity ||
			*reinterpret_cast<const uintptr_t*>(actor + 0x42D8) + 0x30 != cursor) return;
		// Keep only the guard's normal route on its first action. Combat
		// and pursuit use their own state and remain under game control.
		if (first) post.path = path;
		if (path == DeckGuard && index != 0) originalWaypoint(cursor, 0);
		PlaceWaypoint(post, index);
		return;
	}
}

static void MovePost(SpawnRecord& record, uintptr_t motion, const Boss::Point& spot)
{
	auto& post = record.post;
	const auto cursor = post.cursor;
	if (!cursor || *reinterpret_cast<const uintptr_t*>(record.body + 0x42D8) + 0x30 != cursor ||
		!IsReadableRange(cursor - 0x28, 0x80) || *reinterpret_cast<const uintptr_t*>(cursor - 0x28) != record.body) return;
	if (post.path == DeckGuard) post.home = post.turn = DeckPost(spot);
	else
	{
		const auto local = MakePost(motion, spot, post.path == ActTwoPatrol);
		post.home = local.home;
		post.turn = local.turn;
	}
	if (*reinterpret_cast<const uint32_t*>(cursor + 0x44) == post.path)
		PlaceWaypoint(post, *reinterpret_cast<const uint16_t*>(cursor + 0x30));
}

static NpcSpawnStatus SpawnFrog(uint32_t identity, float x, float z, uintptr_t motion, Attitude attitude)
{
	char stage[9]{};
	const auto profile = CurrentStage(stage) ? FrogStage(stage) : nullptr;
	uint8_t script[256]{};
	if (!profile || !frogVtable || !FrogCommand(*profile, script)) return NpcSpawnStatus::UnsupportedSpawnProfile;
	if (!FreshIdentity(identity)) return NpcSpawnStatus::IdentityInUse;
	Boss::Point spot{};
	if (!Boss::NearbySpot(motion, x, z, false, spot)) return NpcSpawnStatus::NoClearGround;
	auto local = *profile;
	local.args[0] = identity;
	const bool actTwo = !std::strcmp(stage, "s02a60l");
	auto path = !std::strcmp(stage, "s01a40l") ? ActOnePatrol(spot) : FrogPatrol{};
	FrogPost post{};
	if (actTwo)
	{
		if (!localPostsReady) return NpcSpawnStatus::UnsupportedSpawnProfile;
		post = MakePost(motion, spot, tracked % 2 == 0);
		path = {0x221E34, post.path, 0};
		local.args[8] = post.path;
	}
	else if (!std::strcmp(stage, "s05a10l") && localPostsReady && NeedsDeckGuard())
	{
		post.path = DeckGuard;
		post.home = post.turn = DeckPost(spot);
		local.args[7] = local.args[8] = local.args[10] = DeckGuard;
	}
	const auto squad = PlanSquad(frogVtable, path.area).Acquire();
	if (!squad) return NpcSpawnStatus::RegistryFull;
	if (path.area && !actTwo)
	{
		local.args[1] = local.args[3] = path.patrol;
		local.args[5] = path.alert;
	}
	struct Frame { uint64_t count; uint64_t* args; } frame{12, local.args};
	const auto savedId = *Boss::currentIdentity, savedResult = *Boss::gclResult;
	registeringFriendly = attitude == Attitude::Friendly ? identity : 0;
	reinterpret_cast<RunGclScript>(runGclScriptAddress)(script, &frame, 0);
	registeringFriendly = 0;
	*Boss::currentIdentity = savedId;
	*Boss::gclResult = savedResult;
	// FROGs register directly with EnemyManager, outside the named boss table.
	for (const auto& slot : Actors())
	{
		const auto actor = slot.actor;
		if (!actor || *reinterpret_cast<const uintptr_t*>(actor) != frogVtable ||
			*reinterpret_cast<const uint32_t*>(actor+0x18) != identity) continue;
		auto controller = *reinterpret_cast<const uintptr_t*>(actor+Layout::squad);
		if (!controller && ControllerHasFreeActorSlot(squad))
		{
			// +809AC0 clears incompatible paths. Preserve only the two
			// resolved, per-copy references when borrowing a different floor's slot.
			struct RouteRef { int32_t map; uint32_t group, area; int32_t path, point; };
			RouteRef patrol{}, alert{};
			if (path.area)
			{
				std::memcpy(&patrol, reinterpret_cast<const void*>(actor + 0x4640), sizeof(patrol));
				std::memcpy(&alert, reinterpret_cast<const void*>(actor + 0x4694), sizeof(alert));
			}
			reinterpret_cast<void(__fastcall*)(uintptr_t,uintptr_t)>(registerActorAddress)(squad,actor);
			controller = *reinterpret_cast<const uintptr_t*>(actor+Layout::squad);
			if (path.area && controller == squad)
			{
				const auto restore = [&](uintptr_t offset, const RouteRef& ref) {
					if (ref.area == path.area && ref.map == 0 && ref.group == 0xEA2C5E &&
						ref.path >= 0 && ref.point >= 0 && *reinterpret_cast<const int32_t*>(actor + offset) < 0)
						std::memcpy(reinterpret_cast<void*>(actor + offset), &ref, sizeof(ref));
				};
				restore(0x4640, patrol);
				if (!actTwo) restore(0x4694, alert);
			}
		}
		const auto combat = *reinterpret_cast<const uintptr_t*>(actor+Layout::soldierStats);
		if (!combat || !ControllerContainsActor(controller,actor) || !*reinterpret_cast<const uintptr_t*>(actor+Layout::navigation))
		{
			DiscardSoldier(NpcProgramId::HavenTrooper, identity, actor);
			return NpcSpawnStatus::ActorInitializationFailed;
		}
		// Own the copy before StartSoldier can resolve its first waypoint.
		Remember(NpcProgramId::HavenTrooper,identity,actor);
		spawned[tracked - 1].attitude = attitude;
		auto& owned = spawned[tracked-1].post;
		if (post.path)
		{
			post.cursor = *reinterpret_cast<const uintptr_t*>(actor + 0x42D8) + 0x30;
			owned = post;
		}
		if (*reinterpret_cast<const uintptr_t*>(actor) != frogVtable ||
			!StartSoldier(actor, owned) || !MoveActor(actor,spot))
		{
			--tracked;
			DiscardSoldier(NpcProgramId::HavenTrooper, identity, actor);
			return NpcSpawnStatus::ActorInitializationFailed;
		}
		reinterpret_cast<void(__fastcall*)(uintptr_t)>(restoreActorVitalsAddress)(combat);
		TrainerLog::Write("FROG stage=%s id=%08X position=%.0f %.0f %.0f",stage,identity,spot.x,spot.y,spot.z);
		return NpcSpawnStatus::Success;
	}
	return NpcSpawnStatus::ActorCaptureFailed;
}
// Squad masks are shared by the entire map. Override only individual
// contacts involving a copy, never the squad or the global hostility table.
static bool attitudesReady{};
using PlayerRelation = bool(__fastcall*)(uintptr_t, uintptr_t);
using AddContact = uintptr_t(__fastcall*)(uintptr_t, uintptr_t, uintptr_t);
using SelectContact = void(__fastcall*)(uintptr_t, uintptr_t);
using ForcePlayer = void(__fastcall*)(uintptr_t);
static PlayerRelation originalHostile{}, originalFriendly{}, originalNeutral{};
static AddContact originalContact{};
static SelectContact originalSelect{}, originalUpdate{};
static ForcePlayer originalForce{};

static const SpawnRecord* SoldierCopy(uintptr_t actor)
{
	if (!actorThread || !actor) return nullptr;
	for (size_t i = 0; i < tracked; ++i)
	{
		const auto& r = spawned[i];
		if (r.body == actor && IsSoldier(r.program) && !r.retire &&
			*reinterpret_cast<const uintptr_t*>(actor) == r.vtable &&
			*reinterpret_cast<const uint64_t*>(actor + 0x10) == r.handle &&
			*reinterpret_cast<const uint32_t*>(actor + 0x18) == r.identity) return &r;
	}
	return nullptr;
}

static Attitude Disposition(uintptr_t actor)
{
	const auto copy = SoldierCopy(actor);
	return copy ? copy->attitude : Attitude::Hostile;
}

// The same team getter also indexes route tables and squad orders. Override
// only its calls that build damage masks, including later weapon changes.
using TeamMask = uint32_t(__fastcall*)(uintptr_t);
static TeamMask originalTeam{};
static std::array<uintptr_t, 11> collisionReturns{};

static uint32_t CollisionTeam(uintptr_t actor, uintptr_t caller, uint32_t team)
{
	// The first registration runs before Remember sets actorThread.
	if (!actor || (!registeringFriendly && !registeringHostile && (!actorThread || !tracked)) ||
		std::find(collisionReturns.begin(), collisionReturns.end(), caller) == collisionReturns.end())
		return team;
	const auto id = *reinterpret_cast<const uint32_t*>(actor + 0x18);
	// Rebels already use side 2. Flipping their native mask would make
	// Friendly rebels immune to enemy fire and able to hit their allies.
	if (registeringFriendly && id == registeringFriendly) return 2;
	if (registeringHostile && id == registeringHostile) return 1;
	const auto copy = SoldierCopy(actor);
	if (copy && copy->attitude == Attitude::Friendly) return 2;
	if (copy && copy->program == NpcProgramId::SouthAmericaRebel && copy->attitude == Attitude::Hostile) return 1;
	return team;
}

static uint32_t __fastcall SoldierTeam(uintptr_t actor)
{
	return CollisionTeam(actor, reinterpret_cast<uintptr_t>(_ReturnAddress()), originalTeam(actor));
}

static bool InstallCollisionTeams(HookGroup& hooks)
{
	const auto getter = Signature("Soldier.team", "48 8B 81 78 45 00 00 48 85 C0 74 04 8B 40 1C C3 B8 01 00 00 00 C3");
	if (!getter) return false;
	// Each site starts with the six-byte virtual call. Both registration
	// calls must be in the same routine. All attack volume sites must use
	// one converter. Projectiles pass the team to a separate factory.
	const uintptr_t sites[]{
		Signature("Soldier.bodyTeam", "FF 90 D0 04 00 00 BB FF FF FF FF 8B CB 85 C0 74 06 FF C1 D1 E8 75 FA FF C1 E8 ?? ?? ?? ?? 8B D0 48 8D 8F A8 08 00 00"),
		Signature("Soldier.attackTeam", "FF 90 D0 04 00 00 85 C0 74 06 FF C3 D1 E8 75 FA 8D 4B 01 E8 ?? ?? ?? ?? 8B D0 48 8D 8F D8 08 00 00"),
		Signature("Soldier.attackReset", "FF 90 D0 04 00 00 B9 FF FF FF FF 85 C0 74 08 66 90 FF C1 D1 E8 75 FA FF C1 E8 ?? ?? ?? ?? 8B D0 48 8D 8F D8 08 00 00"),
		Signature("Soldier.attackInit", "FF 90 D0 04 00 00 85 C0 74 06 FF C6 D1 E8 75 FA 8D 4E 01 E8 ?? ?? ?? ?? 8B D0 48 8D 8F D8 08 00 00"),
		Signature("Soldier.weaponTeam", "FF 90 D0 04 00 00 B9 FF FF FF FF 85 C0 74 0C 66 0F 1F 44 00 00 FF C1 D1 E8 75 FA FF C1 E8 ?? ?? ?? ?? 41 B8 10 A2 3B 00"),
		Signature("Soldier.meleeTeam", "FF 90 D0 04 00 00 B9 FF FF FF FF 85 C0 74 06 FF C1 D1 E8 75 FA FF C1 E8 ?? ?? ?? ?? 41 B8 10 A2 3B 00"),
		Signature("Soldier.closeTeam", "FF 90 D0 04 00 00 B9 FF FF FF FF 85 C0 74 07 90 FF C1 D1 E8 75 FA FF C1 E8 ?? ?? ?? ?? 41 B8 10 A2 3B 00"),
		Signature("Soldier.resetTeamA", "FF 90 D0 04 00 00 B9 FF FF FF FF 85 C0 74 06 FF C1 D1 E8 75 FA FF C1 E8 ?? ?? ?? ?? 8B D0 48 8D 8B D8 08 00 00"),
		Signature("Soldier.resetTeamB", "FF 90 D0 04 00 00 8D 4E FF 85 C0 74 0D 0F 1F 80 00 00 00 00 FF C1 D1 E8 75 FA FF C1 E8 ?? ?? ?? ?? 8B D0 48 8D"),
		Signature("Soldier.resetTeamC", "FF 90 D0 04 00 00 8D 4D FF 85 C0 74 06 FF C1 D1 E8 75 FA FF C1 E8 ?? ?? ?? ?? 8B D0 48 8D 8B D8 08 00 00")
	};
	constexpr unsigned calls[]{25, 19, 25, 19, 29, 23, 24, 23, 28, 21};
	static_assert(std::size(sites) == std::size(calls) && std::size(sites) + 1 == collisionReturns.size());
	if (!Together(sites[0], sites[1])) return false;
	uintptr_t attack{};
	for (size_t i = 0; i < std::size(sites); ++i)
	{
		if (!sites[i]) return false;
		const auto converter = ReassembleRelativeTarget(sites[i] + calls[i], 1, 5);
		if (!Code(converter) || (i > 1 && converter != attack)) return false;
		if (i == 1) attack = converter;
		collisionReturns[i] = sites[i] + 6;
	}
	const auto projectile = Signature("Soldier.projectileTeam", "FF 90 D0 04 00 00 BA FF FF FF FF 85 C0 74 06 FF C2 D1 E8 75 FA 81 E7 FF 01 00 00 8D 42 01 F6 86 ?? ?? 00 00 20");
	if (!projectile || *reinterpret_cast<const uint32_t*>(projectile + 32) != Layout::patrolFlags) return false;
	collisionReturns.back() = projectile + 6;
	return hooks.Add(reinterpret_cast<void*>(getter), &SoldierTeam, reinterpret_cast<void**>(&originalTeam));
}

static bool __fastcall HostileToPlayer(uintptr_t group, uintptr_t actor)
{
	const auto copy = SoldierCopy(actor);
	if (copy && copy->program == NpcProgramId::SouthAmericaRebel) return copy->attitude == Attitude::Hostile;
	return (!copy || copy->attitude == Attitude::Hostile) && originalHostile(group, actor);
}

static bool __fastcall FriendlyToPlayer(uintptr_t group, uintptr_t actor)
{
	const auto copy = SoldierCopy(actor);
	if (copy && (copy->program == NpcProgramId::SouthAmericaRebel || copy->attitude != Attitude::Hostile))
		return copy->attitude == Attitude::Friendly;
	return originalFriendly(group, actor);
}

static bool __fastcall NeutralToPlayer(uintptr_t group, uintptr_t actor)
{
	const auto copy = SoldierCopy(actor);
	if (copy && (copy->program == NpcProgramId::SouthAmericaRebel || copy->attitude != Attitude::Hostile))
		return copy->attitude == Attitude::Passive;
	return originalNeutral(group, actor);
}

// +809F60 creates a perception entry and caches its relationship at +40.
// 0 is an unused entry, 1 an ally, 2 neutral and 3 a combat target.
// Let the game handle registration, line of sight, and threat scoring.
static void ClassifyContact(uintptr_t observer, uintptr_t other, uintptr_t entry)
{
	const auto a = SoldierCopy(observer), b = SoldierCopy(other);
	if (!a && !b) return;
	auto& relation = *reinterpret_cast<uint32_t*>(entry + 0x40);
	if (!relation || *reinterpret_cast<const uint32_t*>(entry + 0x5C) != 1 ||
		*reinterpret_cast<const uintptr_t*>(entry + 0x60) != other) return;
	// Preserve normal hostility for unmodified PMCs and FROGs. For
	// mixed encounters compare the selected sides, not the soldier models.
	const auto overrides = [](const SpawnRecord* r) {
		return r && (r->attitude != Attitude::Hostile || r->program == NpcProgramId::SouthAmericaRebel);
	};
	if (!overrides(a) && !overrides(b)) return;
	const auto side = [](uintptr_t body, const SpawnRecord* copy) {
		if (copy) return copy->attitude == Attitude::Passive ? 0u : copy->attitude == Attitude::Friendly ? 2u : 1u;
		const auto group = *reinterpret_cast<const uintptr_t*>(body + Layout::navigation);
		return group ? *reinterpret_cast<const uint32_t*>(group + 0x1C) : 0u;
	};
	const auto left = side(observer, a), right = side(other, b);
	relation = (left == 1 && right == 2) || (left == 2 && right == 1) ? 3u : 1u;
}

static uintptr_t __fastcall SoldierContact(uintptr_t perception, uintptr_t observer, uintptr_t other)
{
	const auto entry = originalContact(perception, observer, other);
	if (entry && actorThread && tracked) ClassifyContact(observer, other, entry);
	return entry;
}

static bool CanTarget(Attitude mode, uintptr_t entry)
{
	if (!entry) return true;
	if (mode == Attitude::Passive) return false;
	const auto type = *reinterpret_cast<const uint32_t*>(entry + 0x5C);
	if (mode == Attitude::Friendly) return type == 1 && *reinterpret_cast<const uint32_t*>(entry + 0x40) == 3;
	return type != 1 || Disposition(*reinterpret_cast<const uintptr_t*>(entry + 0x60)) != Attitude::Passive;
}

static void __fastcall SelectSoldierContact(uintptr_t perception, uintptr_t entry)
{
	if (actorThread && tracked && entry)
	{
		const auto actor = *reinterpret_cast<const uintptr_t*>(perception - 0x28);
		if (!CanTarget(Disposition(actor), entry)) return;
	}
	originalSelect(perception, entry);
}

static void __fastcall ForcePlayerTarget(uintptr_t ai)
{
	if (Disposition(*reinterpret_cast<const uintptr_t*>(ai + 8)) == Attitude::Hostile)
		originalForce(ai);
}

// Both the normal tick and a forced perception refresh end at +82D670.
// A hit or an alert can select Snake directly, bypassing +828A50.
static void __fastcall UpdateSoldierContact(uintptr_t perception, uintptr_t actor)
{
	const auto copy = SoldierCopy(actor);
	if (copy && (copy->attitude != Attitude::Hostile || copy->program == NpcProgramId::SouthAmericaRebel))
	{
		const auto mode = copy->attitude;
		// Squad reports can populate the contact list without calling
		// GetOrAddSoldierContact. Validate the actor and its serial before
		// using a cached contact, which can outlive its target.
		const auto soldiers = mode != Attitude::Passive ? Actors() : std::span<const ManagerEntry>{};
		for (unsigned i = 0; i < 58; ++i)
		{
			const auto entry = perception + 0x50 + i * 0x1590;
			auto& relation = *reinterpret_cast<uint32_t*>(entry + 0x40);
			if (!relation) continue;
			if (mode == Attitude::Passive || *reinterpret_cast<const uint32_t*>(entry + 0x5C) != 1)
			{
				if (mode != Attitude::Hostile) relation = 1;
				continue;
			}
			const auto other = *reinterpret_cast<const uintptr_t*>(entry + 0x60);
			if (other && std::ranges::any_of(soldiers, [other](const auto& slot) { return slot.actor == other; }) &&
				*reinterpret_cast<const uint32_t*>(other + 0x1C) == *reinterpret_cast<const uint32_t*>(entry + 0x68))
				ClassifyContact(actor, other, entry);
			else relation = 1;
		}
		const auto selected = *reinterpret_cast<const uintptr_t*>(perception + 0x4E900);
		if (!CanTarget(mode, selected) || (selected && mode == Attitude::Hostile &&
			*reinterpret_cast<const uint32_t*>(selected + 0x5C) == 1 &&
			*reinterpret_cast<const uint32_t*>(selected + 0x40) != 3)) originalSelect(perception, 0);
	}
	originalUpdate(perception, actor);
}

// The manager assigns footsteps to one listener. Skip allies here so
// they cannot consume Snake's steps ahead of a nearby hostile soldier.
using NoiseListener = bool(__fastcall*)(uintptr_t, const uint32_t*);
static NoiseListener originalListener{};

static bool __fastcall CanReceiveNoise(uintptr_t actor, const uint32_t* event)
{
	// Player footsteps use channel 1. Other soldiers also emit 0x15 on channel 4.
	if (event && event[0] == 0x15 && event[1] == 1 && Disposition(actor) == Attitude::Friendly)
		return false;
	return originalListener(actor, event);
}

// Soldier_UpdateHearing checks noisy player equipment directly, before
// polling world events. Let it fall through to those events for allies.
using PlayerDistance = int(__fastcall*)(uintptr_t);
static PlayerDistance originalDistance{};
static uintptr_t equipmentHearingReturn{};

static bool IgnoreEquipmentNoise(uintptr_t actor, uintptr_t caller)
{
	return caller == equipmentHearingReturn && Disposition(actor) == Attitude::Friendly;
}

static int __fastcall SoldierPlayerDistance(uintptr_t actor)
{
	if (IgnoreEquipmentNoise(actor, reinterpret_cast<uintptr_t>(_ReturnAddress()))) return INT_MAX;
	return originalDistance(actor);
}

static bool InstallEquipmentHearing(HookGroup& hooks)
{
	const auto range = Signature("Soldier.equipmentRange", "8B 5D 38 48 8B CE 03 5D 30 E8 ?? ?? ?? ?? 3B C3 7F ?? 48 8B 1D ?? ?? ?? ?? 48 8B D6 48 8B CB E8 ?? ?? ?? ?? 84 C0");
	const auto cue = Signature("Soldier.equipmentCue", "C7 87 D0 00 00 00 07 00 00 00 E8 ?? ?? ?? ?? 89 87 D8 00 00 00 8B 47 40 25 1F FF FF FF 83 C8 20 89 47 40");
	if (!Together(range, cue)) return false;
	const auto distance = ReassembleRelativeTarget(range + 9, 1, 5);
	if (!distance || Compatibility::FunctionRoot(distance) != distance) return false;
	equipmentHearingReturn = range + 14;
	return hooks.Add(reinterpret_cast<void*>(distance), &SoldierPlayerDistance, reinterpret_cast<void**>(&originalDistance));
}

static bool InstallAttitudes(HookGroup& hooks)
{
	const auto add = [&](const char* name, const char* pattern, auto detour, auto& original) {
		const auto address = Signature(name, pattern);
		return address && hooks.Add(reinterpret_cast<void*>(address), reinterpret_cast<void*>(detour),
			reinterpret_cast<void**>(&original));
	};
	return InstallCollisionTeams(hooks) && InstallEquipmentHearing(hooks) &&
		add("Soldier.noiseListener", "40 53 48 83 EC 20 48 8B D9 48 85 C9 74 ?? 48 85 D2 74 ?? 83 3A 06 75 ?? E8 ?? ?? ?? ?? 84 C0 75 ?? 8B 8B B4 45 00 00 8B C1 C1 E8 0E", CanReceiveNoise, originalListener) &&
		add("Soldier.hostile", "48 89 5C 24 08 57 48 83 EC 20 48 8B DA 48 8B F9 48 85 D2 74 ?? 48 8B 82 D0 43 00 00 48 85 C0 78 55 48 0F BA E0 3A", HostileToPlayer, originalHostile) &&
		add("Soldier.friendly", "48 89 5C 24 08 57 48 83 EC 20 48 8B DA 48 8B F9 48 85 D2 74 ?? 48 8B 82 D0 43 00 00 48 85 C0 78 48 48 0F BA E0 3A", FriendlyToPlayer, originalFriendly) &&
		add("Soldier.neutral", "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 20 48 8B DA 48 8B F9 48 85 D2 74 ?? 48 8B 82 D0 43 00 00", NeutralToPlayer, originalNeutral) &&
		add("Soldier.contact", "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 48 83 EC 20 48 8B 1D ?? ?? ?? ?? 49 8B F8 48 8B F1 48 85 DB 0F 84 ?? ?? ?? ?? 48 8B 8A 78 45 00 00", SoldierContact, originalContact) &&
		add("Soldier.select", "48 8B 81 00 E9 04 00 48 85 C0 74 0B 83 60 44 FB 48 8B 81 00 E9 04 00 48 3B C2 74 07 48 89 91 00 E9 04 00", SelectSoldierContact, originalSelect) &&
		add("Soldier.forcePlayer", "48 89 5C 24 08 57 48 83 EC 20 48 8B F9 E8 ?? ?? ?? ?? 48 8B 57 08 48 8D 4F 30 44 8B C0 E8 ?? ?? ?? ?? 33 D2 48 8D 4F 30 E8 ?? ?? ?? ?? 48 8B 97 30 E9 04 00", ForcePlayerTarget, originalForce) &&
		add("Soldier.updateContact", "48 89 5C 24 08 57 48 83 EC 20 48 8B B9 00 E9 04 00 48 8B D9 48 8B CA E8 ?? ?? ?? ?? 89 83 08 E9 04 00", UpdateSoldierContact, originalUpdate);
}

} // namespace Pmc

static bool StillOwned(const SpawnRecord& record)
{
	const auto node = record.handle & 0x000FFFFFFFFFFFFFull;
	const auto body = record.body;
	if (!node || !body) return false;
	if (IsBoss(record.program))
	{
		const auto program = static_cast<uint32_t>(record.program);
		if (Compatibility::Issue(record.program) ||
			(record.program == NpcProgramId::LaughingOctopusBeast && node == *Boss::stageActor) ||
			record.identity == Boss::OriginalId(program) ||
			Boss::FindActor(record.identity, program) != node || Boss::Body(node, record.identity, program) != body)
			return false;
	}
	else if (IsSoldier(record.program))
	{
		if (!pmcReady || !std::ranges::any_of(Pmc::Actors(),
			[body](const auto& slot) { return slot.actor == body; })) return false;
	}
	else return false;
	const auto bodyOffset = record.program == NpcProgramId::CryingWolfBeast ? 0x98 : 0x90;
	return IsReadableCommittedAddress(node + 0x30) && IsReadableCommittedAddress(node + bodyOffset + 7) &&
		*reinterpret_cast<const uint64_t*>(node + 0x30) == record.handle &&
		*reinterpret_cast<const uintptr_t*>(node + bodyOffset) == body &&
		IsReadableCommittedAddress(body) && IsReadableCommittedAddress(body + 0x1B) &&
		*reinterpret_cast<const uintptr_t*>(body) == record.vtable &&
		*reinterpret_cast<const uint64_t*>(body + 0x10) == record.handle &&
		*reinterpret_cast<const uint32_t*>(body + 0x18) == record.identity;
}

static void PruneRecords()
{
	const auto end = std::remove_if(spawned.begin(), spawned.begin() + tracked,
		[](const SpawnRecord& record) { return !StillOwned(record); });
	tracked = static_cast<size_t>(end - spawned.begin());
}

namespace Boss
{
	using VampHit = int(__fastcall*)(uintptr_t, uint32_t, char);
	static VampHit originalVampHit{};
	using BeautyHit = void(__fastcall*)(uintptr_t, uint32_t, int);
	using BeastHit = uint32_t(__fastcall*)(uintptr_t);
	using SetBar = int(__fastcall*)(uint64_t, int);
	static BeautyHit originalBeautyHit{};
	static BeastHit originalBeastHit{};
	static SetBar setLife{}, setPsyche{};

	// These handlers run inside the GV actor update. Never unlink an actor
	// while its own combat code is still on the stack.
	static bool ResolveDefeat(uintptr_t body, NpcProgramId profile)
	{
		if (!actorThread || !tracked) return false;
		const bool beauty = IsBeauty(profile);
		const bool vamp = profile == NpcProgramId::Vamp;
		if (*reinterpret_cast<const uintptr_t*>(body) != ActorVtable(static_cast<uint32_t>(profile))) return false;
		const bool raven = profile == NpcProgramId::RagingRavenBeast;
		const bool wolf = profile == NpcProgramId::CryingWolfBeast;
		const auto combat = *reinterpret_cast<const uintptr_t*>(body + (wolf ? Layout::wolfStats : vamp ? Layout::vampStats : beauty ? Layout::beautyStats : raven ? Layout::ravenStats : Layout::octopusStats));
		if (!combat) return false;
		auto& life = *reinterpret_cast<int*>(combat + 0x314);
		auto& psyche = *reinterpret_cast<int*>(combat + (vamp ? 0x324 : 0x31C));
		const auto id = *reinterpret_cast<const uint32_t*>(body + 0x18);
		const auto program = static_cast<uint32_t>(profile);
		if (id == OriginalId(program))
		{
			// A downed original Vamp must still revive until the native finisher.
			if (vamp) return false;
			// Leave the actual boss's damage and story callbacks intact.
			if ((life > 0 && psyche > 0) || Body(FindActor(id, program), id, program) != body) return false;
			for (size_t i = 0; i < tracked; ++i)
				if (spawned[i].program == profile)
					spawned[i].retire = retirementPending = true;
			return false;
		}
		for (size_t i = 0; i < tracked; ++i)
		{
			auto& record = spawned[i];
			if (record.program != profile || record.body != body || record.identity != id ||
				!StillOwned(record)) continue;
			// Beast hits write the shared HUD even for a copy. Keep it on
			// the original, which is the only actor that advances the story.
			if (!beauty && !vamp && !raven && !wolf)
			{
				const auto owner = Body(FindActor(StageIdentity), StageIdentity, Program);
				const auto stats = owner ? *reinterpret_cast<const uintptr_t*>(owner + Layout::octopusStats) : 0;
				if (stats)
				{
					setLife(0, *reinterpret_cast<const int*>(stats + 0x314));
					setPsyche(0, *reinterpret_cast<const int*>(stats + 0x31C));
				}
			}
			if (life > 0 && psyche > 0) return false;
			// The caller interprets zero as a phase change. Keep the copy
			// out of that branch until the player update removes it.
			if (life <= 0) life = 1;
			if (psyche <= 0) psyche = 1;
			record.retire = retirementPending = true;
			TrainerLog::Write("Boss copy defeated id=%06X program=%06X", id, program);
			return true;
		}
		return false;
	}

	static int __fastcall VampDamage(uintptr_t body, uint32_t flags, char mode)
	{
		const int damage = originalVampHit(body, flags, mode);
		ResolveDefeat(body, NpcProgramId::Vamp);
		return damage;
	}

	static void __fastcall BeautyDamage(uintptr_t body, uint32_t flags, int damage)
	{
		originalBeautyHit(body, flags, damage);
		const auto type = *reinterpret_cast<const uintptr_t*>(body);
		if (type == beautyVtable) ResolveDefeat(body, NpcProgramId::LaughingOctopusBeauty);
		else if (ravenBeautyVtable && type == ravenBeautyVtable) ResolveDefeat(body, NpcProgramId::RagingRavenBeauty);
		else if (wolfBeautyVtable && type == wolfBeautyVtable) ResolveDefeat(body, NpcProgramId::CryingWolfBeauty);
		else if (mantisBeautyVtable && type == mantisBeautyVtable) ResolveDefeat(body, NpcProgramId::ScreamingMantisBeauty);
	}

	static uint32_t __fastcall BeastDamage(uintptr_t body)
	{
		auto result = originalBeastHit(body);
		if (ResolveDefeat(body, NpcProgramId::LaughingOctopusBeast))
		{
			// F065C0 mirrors the psyche/life defeat bits in the actor flags.
			*reinterpret_cast<uint64_t*>(body + 0x43A0) &= ~0x1800000000000ULL;
			result &= ~0x28u;
		}
		return result;
	}

	using RavenHit = uint64_t(__fastcall*)(uintptr_t, uint32_t*, int*);
	static RavenHit originalRavenHit{};
	static uint64_t __fastcall RavenDamage(uintptr_t body, uint32_t* info, int* reaction)
	{
		const auto result = originalRavenHit(body, info, reaction);
		if (!ResolveDefeat(body, NpcProgramId::RagingRavenBeast)) return result;
		// EB9690 tests these bits immediately after ED2AA0, before the
		// next player tick can remove the defeated trainer copy.
		*reinterpret_cast<uint32_t*>(body + Layout::ravenFlags) &= ~0x30000u;
		return 0;
	}

	static BeastHit originalWolfHit{};
	static uint32_t __fastcall WolfDamage(uintptr_t body)
	{
		const auto result = originalWolfHit(body);
		return ResolveDefeat(body, NpcProgramId::CryingWolfBeast) ? 0xFFFFFFFFu : result;
	}

	// Wolf registers its secondary model with two different cloth managers.
	// The Beast destructor only releases the main manager. The other job
	// would keep writing matrices after the model allocation was recycled.
	static Destroy originalDestroyWolf{};
	static Destroy removeSecondaryCloth{};

	static void __fastcall DestroyWolf(uintptr_t node)
	{
		// GV can prune the actor record before the destructor runs. The
		// private bar marker belongs to this copy until native teardown.
		const auto body = *reinterpret_cast<const uintptr_t*>(node + 0x98);
		if (body && *reinterpret_cast<const uintptr_t*>(body) == wolfVtable &&
			*reinterpret_cast<const uint32_t*>(body + 0x18) != WolfIdentity &&
			*reinterpret_cast<const uint64_t*>(node + 0x90) ==
				(*reinterpret_cast<const uint64_t*>(body + 0x10) ^ (1ULL << 63)))
		{
			const auto model = *reinterpret_cast<const uintptr_t*>(body + 0x11B0);
			if (model && *reinterpret_cast<const uintptr_t*>(model + 0x100))
			{
				// The native helper matches model+100 to strip+190, waits for
				// the worker, unlinks the strip and releases its buffers.
				removeSecondaryCloth(model);
				TrainerLog::Write("Wolf secondary cloth cleanup id=%06X",
					*reinterpret_cast<const uint32_t*>(body + 0x18));
			}
		}
		originalDestroyWolf(node);
	}

	static bool InstallWolf(HookGroup& hooks)
	{
		const auto ctor = Signature("Wolf.constructor", "48 8D 05 ?? ?? ?? ?? 48 89 03 48 8D 8B 20 11 00 00 E8 ?? ?? ?? ?? 90 48 8D 8B 90 14 00 00");
		auto hit = reinterpret_cast<void*>(Signature("Wolf.damage", "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 50 48 8B 99 ?? ?? 00 00 33 ED 41 BE 01 00 00 00"));
		auto cleanup = reinterpret_cast<void*>(Signature("Wolf.destroy", "40 53 48 83 EC 20 48 8B D9 48 8B 89 98 00 00 00 48 85 C9 74 15 48 8B 01 BA 01 00 00 00 FF 10 48 C7 83 98 00 00 00 00 00 00 00"));
		// Resolve the first call in Cloth_RemoveAllModelSimulations. The
		// existing destructor already handles the final main-manager call.
		const auto release = Signature("Wolf.cloth", "40 53 48 83 EC 20 48 8B D9 E8 ?? ?? ?? ?? 48 8B CB E8 ?? ?? ?? ?? 48 8B CB E8 ?? ?? ?? ?? 48 8B CB 48 83 C4 20 5B E9 ?? ?? ?? ??");
		if (!ctor || !cleanup || !release ||
			!Field(reinterpret_cast<uintptr_t>(hit), 29, Layout::wolfStats, 0xD00, 0xF00)) return false;
		const auto secondary = ReassembleRelativeTarget(release + 9, 1, 5);
		if (!Code(secondary) || std::memcmp(reinterpret_cast<const void*>(secondary),
			"\x48\x8B\xD1\x48\x8B\x0D", 6)) return false;
		removeSecondaryCloth = reinterpret_cast<Destroy>(secondary);
		wolfVtable = ReassembleRelativeTarget(ctor, 3, 7);
		if (!Data(wolfVtable)) return false;
		return hooks.Add(hit, &WolfDamage, reinterpret_cast<void**>(&originalWolfHit)) &&
			hooks.Add(cleanup, &DestroyWolf, reinterpret_cast<void**>(&originalDestroyWolf));
	}

	static bool InstallDamage(HookGroup& hooks, NpcProgramId profile)
	{
		if (profile == NpcProgramId::RagingRavenBeast)
		{
			auto site = reinterpret_cast<void*>(Signature("Raven.damage", "40 53 55 56 57 41 54 41 56 41 57 48 83 EC 60 8B 81 ?? ?? 00 00 4D 8B F0 48 8B A9 ?? ?? 00 00 44 8B E0 0F BA F0 09 41 C1 EC 09 89 81 ?? ?? 00 00"));
			uint32_t written{};
			const auto hit = reinterpret_cast<uintptr_t>(site);
			return Field(hit, 27, Layout::ravenStats, 0x4200, 0x4400) &&
				Field(hit, 17, Layout::ravenFlags, 0x4200, 0x4400, 4) &&
				Field(hit, 44, written, 0x4200, 0x4400, 4) && written == Layout::ravenFlags &&
				Layout::ravenFlags < Layout::ravenStats &&
				hooks.Add(site, &RavenDamage, reinterpret_cast<void**>(&originalRavenHit));
		}
		const bool vamp = profile == NpcProgramId::Vamp;
		const bool beauty = IsBeauty(profile);
		const auto target = vamp ?
			Signature("Vamp.damage", "48 89 5C 24 10 48 89 6C 24 18 56 57 41 54 41 56 41 57 48 81 EC 80 00 00 00 48 8B 99 ?? ?? 00 00 48 8B E9") :
			beauty ?
			Signature("Beauty.damage", "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 41 56 41 57 48 83 EC 20 48 8B A9 ?? ?? 00 00 BE 01 00 00 00") :
			Signature("Octopus.damage", "48 89 5C 24 20 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 D9 48 81 EC C0 00 00 00 4C 8B B1 ?? ?? 00 00");
		if (beauty)
		{
			uint32_t stats{};
			if (!Field(target, 27, stats, 0x4600, 0x4800) || stats != Layout::beautyStats) return false;
		}
		else if (vamp)
		{
			if (!Field(target, 28, Layout::vampStats, 0x4A00, 0x4C00)) return false;
		}
		else
		{
			const auto hp = Signature("Octopus.lifeBar", "41 8B 96 14 03 00 00 41 83 CC 20 33 C9 E8 ?? ?? ?? ?? 41 F6 C4 28");
			const auto psy = Signature("Octopus.psycheBar", "41 8B 96 1C 03 00 00 41 83 CC 08 33 C9 E8 ?? ?? ?? ?? 44 8B 45 ?? 45 85 C0");
			if (!Field(target, 31, Layout::octopusStats, 0x4200, 0x4400) ||
				!Together(target, hp) || !Together(target, psy)) return false;
			const auto lifeBar = ReassembleRelativeTarget(hp + 13, 1, 5);
			const auto psycheBar = ReassembleRelativeTarget(psy + 13, 1, 5);
			if (!Code(lifeBar) || !Code(psycheBar) || lifeBar == psycheBar) return false;
			setLife = reinterpret_cast<SetBar>(lifeBar);
			setPsyche = reinterpret_cast<SetBar>(psycheBar);
		}
		auto address = reinterpret_cast<void*>(target);
		const auto hook = vamp ? reinterpret_cast<void*>(&VampDamage) :
			beauty ? reinterpret_cast<void*>(&BeautyDamage) : reinterpret_cast<void*>(&BeastDamage);
		auto original = vamp ? reinterpret_cast<void**>(&originalVampHit) :
			beauty ? reinterpret_cast<void**>(&originalBeautyHit) : reinterpret_cast<void**>(&originalBeastHit);
		return hooks.Add(address, hook, original);
	}
}

// All four actor profiles use Actor_GetEmbeddedMotion (+258BB0).
// CharacterMotion_TeleportAndResolveGround resets velocity and refreshes
// contacts and area membership. The next sweep still reads +200.
static bool MoveActor(uintptr_t body, const Boss::Point& spot)
{
	const auto control = body + 0x2C0;
	if (!teleportMotion || !IsReadableCommittedAddress(control + 0x20F) ||
		!*reinterpret_cast<const uintptr_t*>(control + 0x198)) return false;
	alignas(16) const float center[]{spot.x, spot.y, spot.z, 1.f};
	teleportMotion(control, center);
	const auto resolved = reinterpret_cast<const float*>(control + 0x10);
	for (auto offset : {0x40, 0x200})
		std::memcpy(reinterpret_cast<void*>(control + offset), resolved, 3 * sizeof(float));
	return true;
}

static bool HasVitals(uintptr_t body, uintptr_t combatOffset, uintptr_t psycheOffset)
{
	if (!combatOffset || !IsReadableRange(body + combatOffset, sizeof(uintptr_t))) return false;
	const auto stats = *reinterpret_cast<const uintptr_t*>(body + combatOffset);
	return stats && IsReadableCommittedAddress(stats + 0x314) && IsReadableCommittedAddress(stats + psycheOffset + 3) &&
		*reinterpret_cast<const int*>(stats + 0x314) > 0 && *reinterpret_cast<const int*>(stats + psycheOffset) > 0;
}

static thread_local uintptr_t originalVampBody{};
static thread_local uint64_t originalVampHandle{};
static std::atomic<bool> vampCollisionAssist{true};

// The scripted jump can turn off both gravity and the native world sweep.
// Keep gravity under animation control. Request the game's own sweep for
// this step only. Do not change the AI's persistent motion mode.
bool GuardVampMotion(uintptr_t motion, float deltaTime, void (__fastcall* update)(uintptr_t, float))
{
	if (!vampCollisionAssist.load(std::memory_order_relaxed) || !originalVampBody) return false;
	constexpr uint64_t gravity = 1ULL << 34, ground = 1ULL << 35, collision = 1ULL << 36;
	auto& flags = *reinterpret_cast<uint64_t*>(motion + 0x180);
	if ((flags & (gravity | ground | collision)) != ground) return false;
	const auto body = motion - 0x2C0;
	const bool original = body == originalVampBody;
	uint64_t handle = original ? originalVampHandle : 0;
	if (!original)
	{
		for (size_t i = 0; i < tracked; ++i)
			if (spawned[i].body == body && spawned[i].program == NpcProgramId::Vamp && !spawned[i].retire)
			{
				handle = spawned[i].handle;
				break;
			}
	}
	if (!handle || *reinterpret_cast<const uintptr_t*>(body) != Boss::vampVtable ||
		*reinterpret_cast<const uint64_t*>(body + 0x10) != handle ||
		*reinterpret_cast<const int*>(body + 0x4B60) != 1 ||
		*reinterpret_cast<const uintptr_t*>(motion + 0x198) != body + 0x540 ||
		!HasVitals(body, Layout::vampStats, 0x324)) return false;

	// +9A05A0 uses bit 36 to enter +99D510. The latter clips against
	// walls and resolves ground contact using the current capsule size.
	flags |= collision;
	update(motion, deltaTime);
	flags &= ~collision;
	static thread_local bool logged[2]{};
	if (!logged[original])
	{
		logged[original] = true;
		TrainerLog::Write("Vamp scripted movement collision enabled for %s", original ? "original" : "copy");
	}
	return true;
}

static void RecoverVamp(SpawnRecord& record, uintptr_t motion);

static void RecoverOriginalVamp(uintptr_t body, uintptr_t motion)
{
	// Keep the original separate from the deletion/defeat list. Reuse only
	// the obstruction detector, resetting its history on a change of actor.
	static SpawnRecord original{};
	static uint64_t falling{};
	originalVampBody = body;
	originalVampHandle = body ? *reinterpret_cast<const uint64_t*>(body + 0x10) : 0;
	if (original.handle != originalVampHandle)
	{
		original = { originalVampHandle, body, Boss::vampVtable, Boss::VampIdentity, NpcProgramId::Vamp };
		falling = 0;
	}
	if (!vampCollisionAssist.load(std::memory_order_relaxed) || !body || !teleportMotion || !HasVitals(body, Layout::vampStats, 0x324))
	{
		falling = 0;
		original.stall = {};
		return;
	}
	const auto pos = reinterpret_cast<const float*>(body + 0x2D0);
	if (!(pos[1] < -2000.f) || !std::isfinite(pos[1]))
	{
		falling = 0;
		RecoverVamp(original, motion);
		return;
	}
	original.stall = {};
	const auto handle = *reinterpret_cast<const uint64_t*>(body + 0x10);
	if (!handle || handle != falling) { falling = handle; return; }
	const float before = pos[1];
	Boss::Point spot{};
	if (!Boss::FindFighterSpot(motion, 2400.f, 0.f, spot, body) || !MoveActor(body, spot)) return;
	falling = 0;
	TrainerLog::Write("Recovered original Vamp from Y=%.0f to %.0f %.0f %.0f", before, pos[0], pos[1], pos[2]);
}

// Called only after validating ownership and vitals. A pause cannot advance
// the stall counter. Moving behind cover and jumping both reset the anchor.
static void RecoverVamp(SpawnRecord& record, uintptr_t motion)
{
	const auto body = record.body;
	auto& stall = record.stall;
	if (!vampCollisionAssist.load(std::memory_order_relaxed))
	{
		stall = {};
		return;
	}
	const auto control = body + 0x2C0;
	const auto pos = reinterpret_cast<const float*>(control + 0x10);
	const auto player = reinterpret_cast<const float*>(motion + 0x10);
	if (*reinterpret_cast<const int*>(body + 0x4B60) != 1 ||
		!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2]) ||
		!std::isfinite(player[0]) || !std::isfinite(player[1]) || !std::isfinite(player[2]))
	{
		stall = {};
		return;
	}
	const float dx = pos[0] - player[0], dz = pos[2] - player[2];
	// Absolute arena bound, independent of Snake's height on the upper level.
	const bool fallen = pos[1] < -2000.f;
	if (!fallen)
	{
		if (!stall.samples || std::hypot(pos[0] - stall.x, pos[2] - stall.z) > 650.f ||
			std::abs(pos[1] - stall.y) > 400.f || std::hypot(dx, dz) < 1600.f)
		{
			stall = {pos[0], pos[1], pos[2], 1};
			return;
		}
		if (++stall.samples < 21) return;
		// A thin ray can fit through a gap that Vamp cannot. Also check
		// for stacked copies when the world geometry itself is clear.
		const auto overlaps = [pos, body](uintptr_t other) {
			if (!other || other == body) return false;
			const auto p = reinterpret_cast<const float*>(other + 0x2D0);
			return std::abs(p[1] - pos[1]) < 800.f && std::hypot(p[0] - pos[0], p[2] - pos[2]) < 450.f;
		};
		const bool stacked = body != originalVampBody && (overlaps(originalVampBody) ||
			std::any_of(spawned.begin(), spawned.begin() + tracked, [&](const SpawnRecord& other) {
				return other.program == NpcProgramId::Vamp && other.body != body &&
					!other.retire && StillOwned(other) && overlaps(other.body);
			}));
		if (!stacked && Boss::Trace(motion, {player[0],player[1],player[2]}, {pos[0],pos[1],pos[2]}, 325.f)
			!= TrainerFlight::SweepResult::Blocked)
		{
			stall = {};
			return;
		}
		if (stall.samples < 25) return;
	}
	Boss::Point spot{};
	const float length = std::hypot(dx, dz);
	const float scale = length > 1.f ? 2400.f / length : 0.f;
	if (!Boss::FindFighterSpot(motion, scale ? dx * scale : 2400.f, dz * scale, spot, body)) return;

	if (!MoveActor(body, spot)) return;
	stall = {};
	TrainerLog::Write("Recovered Vamp %06X (%s) at %.0f %.0f %.0f", record.identity,
		fallen ? "below floor" : "blocked", spot.x, spot.y, spot.z);
}

// Both manual removal and defeat must detach the same live dependencies.
// Called only for an ownership-checked copy on the game thread.
static bool RemoveBossCopy(const SpawnRecord& record)
{
	if (record.program == NpcProgramId::ScreamingMantisBeast && !Boss::AttachMantisEffects(record)) return false;
	requestDestroy(record.handle);
	return true;
}

// Life and maximum life are adjacent. A zero maximum means the actor
// isn't initialized yet. Sleeping soldiers still have life and can wake up.
static const int* SoldierLife(uintptr_t actor)
{
	const auto slot = actor + Layout::soldierStats;
	if (!Layout::soldierStats || !IsReadableRange(slot, sizeof(uintptr_t))) return nullptr;
	const auto stats = *reinterpret_cast<const uintptr_t*>(slot);
	if (!stats || !IsReadableRange(stats + 0x314, 8)) return nullptr;
	const auto life = reinterpret_cast<const int*>(stats + 0x314);
	return life[1] > 0 ? life : nullptr;
}

static bool SampleSoldierLife(SpawnRecord& record)
{
	const auto life = SoldierLife(record.body);
	record.alive = life && *life > 0;
	// MaintainActors already verified ownership and soldier type. All
	// soldiers need the same grace period for their death animation.
	if (life && !record.alive)
		return ++record.lethalSamples >= 7; // six 250 ms intervals
	record.lethalSamples = 0;
	return false;
}

static void MaintainActors(uintptr_t motion)
{
	// Sample life on the player thread. This also catches late boss
	// life/psyche writes that bypassed a hit callback.
	static ULONGLONG nextCheck{};
	const auto now = GetTickCount64();
	const bool sample = now >= nextCheck;
	if (!retirementPending && !sample) return;
	if (sample) nextCheck = now + 250;
	const auto state = sample && playerStateSlot ? *reinterpret_cast<const uintptr_t*>(playerStateSlot) : 0;
	const auto original = Boss::vampReady && state && IsReadableCommittedAddress(state + 0x3B) &&
		!std::memcmp(reinterpret_cast<const char*>(state + 0x34), "s04a60l", 8) ? Boss::ActiveVampBody() : 0;
	if (sample) RecoverOriginalVamp(original, motion);
	bool prune = retirementPending;
	bool checkedLiquid = false, liquidActive = false;
	retirementPending = false;
	for (size_t i = tracked; i > 0; --i)
	{
		auto& record = spawned[i - 1];
		if (!record.retire && !sample) continue;
		if (!StillOwned(record))
		{
			prune = true;
			continue;
		}
		if (IsSoldier(record.program))
		{
			if (!record.retire && !SampleSoldierLife(record)) continue;
			if (!record.retire) TrainerLog::Write("Retiring killed soldier id=%08X", record.identity);
			record.retire = true;
			if (!Pmc::DestroySoldier(record.body)) retirementPending = true;
			else prune = true;
			continue;
		}
		const bool vamp = record.program == NpcProgramId::Vamp;
		const bool raven = record.program == NpcProgramId::RagingRavenBeast;
		const bool wolf = record.program == NpcProgramId::CryingWolfBeast;
		const bool mantis = record.program == NpcProgramId::ScreamingMantisBeast;
		const bool liquid = record.program == NpcProgramId::LiquidOcelot;
		if (!record.retire && record.program == NpcProgramId::LaughingOctopusBeast)
		{
			// Octopus handles defeat in her hit callback. Only sample here.
			record.alive = HasVitals(record.body, Layout::octopusStats, 0x31C);
			continue;
		}
		if (liquid && !checkedLiquid)
		{
			const auto owner = Boss::ActiveLiquid();
			// Retire copies at the scripted handoff before Snake's paired exchange.
			liquidActive = owner && *reinterpret_cast<const uint32_t*>(owner + 0x46D8) < 3;
			checkedLiquid = true;
		}
		record.alive = false;
		if (!record.retire && (!mantis || Boss::ActiveMantis()) && (!liquid || liquidActive))
		{
			const auto stats = *reinterpret_cast<const uintptr_t*>(record.body + (liquid ? Layout::liquidStats : mantis ? Layout::mantisStats : wolf ? Layout::wolfStats : vamp ? Layout::vampStats : raven ? Layout::ravenStats : Layout::beautyStats));
			if (!stats || !IsReadableCommittedAddress(stats + 0x314) || !IsReadableCommittedAddress(stats + (vamp ? 0x32B : 0x323)))
				continue;
			const auto depleted = [stats](uintptr_t offset) {
				const auto bar = reinterpret_cast<const int*>(stats + offset);
				return bar[1] > 0 && bar[0] <= 0; // positive maximum means initialized
			};
			if (!depleted(0x314) && !depleted(vamp ? 0x324 : 0x31C))
			{
				record.alive = !liquid || record.liquidLife > 0;
				if (vamp && original) RecoverVamp(record, motion);
				continue;
			}
		}
		if (!RemoveBossCopy(record))
		{
			auto previous = status.load();
			if (previous != NpcSpawnStatus::Queued && previous != NpcSpawnStatus::Running)
				status.compare_exchange_strong(previous, NpcSpawnStatus::EffectsUnlinked);
			continue;
		}
		prune = true;
	}
	const auto before = tracked;
	if (prune) PruneRecords();
	if (before) PublishSpawnCounts();
	if (sample) PublishNativeCounts();
	if (status.load() == NpcSpawnStatus::DeletePending && before != tracked)
	{
		removedCount.fetch_add(static_cast<unsigned>(before - tracked));
		if (!tracked)
		{
			auto expected = NpcSpawnStatus::DeletePending;
			status.compare_exchange_strong(expected, NpcSpawnStatus::Deleted);
			TrainerLog::Write("Delete spawned NPCs complete: remaining=0");
		}
	}
}

// All trainer-owned profiles participate automatically. A unique stage boss
// needs an explicit encounter and phase check. Never add it to spawned[].
static uintptr_t ActiveOriginalBoss(const char* stage)
{
	if (Compatibility::coreIssue) return 0;
	if (!std::memcmp(stage, "s05a50l", 8)) return Boss::ActiveLiquid();
	if (!std::memcmp(stage, "s05a20l", 8))
	{
		if (const auto beauty = Boss::ActiveBeauty(Boss::MantisBeautyProgram)) return beauty;
		return Boss::ActiveMantis();
	}
	if (!std::memcmp(stage, "s04a30l", 8))
	{
		if (const auto beauty = Boss::ActiveBeauty(Boss::WolfBeautyProgram)) return beauty;
		return Boss::ActiveWolf();
	}
	if (!std::memcmp(stage, "s03a70l", 8))
	{
		if (const auto beauty = Boss::ActiveBeauty(Boss::RavenBeautyProgram)) return beauty;
		const auto body = Boss::ActiveRavenBody();
		return body && HasVitals(body, Layout::ravenStats, 0x31C) ? body : 0;
	}
	if (!std::memcmp(stage, "s04a60l", 8) && Boss::vampReady)
	{
		const auto body = Boss::ActiveVampBody();
		return body && HasVitals(body, Layout::vampStats, 0x324) ? body : 0;
	}
	if (std::memcmp(stage, "s02a50l", 8)) return 0;
	if (const auto beauty = Boss::ActiveBeauty(Boss::BeautyProgram)) return beauty;
	if (!octopusReady || !*Boss::stageActor) return 0;
	const auto owner = *Boss::stageActor;
	const auto program = Boss::Program;
	const auto id = Boss::OriginalId(program);
	const auto node = Boss::FindActor(id, program);
	if (owner && node != owner) return 0;
	const auto body = Boss::Body(node, id, program);
	if (!body || *reinterpret_cast<const uint64_t*>(body + 0x10) != *reinterpret_cast<const uint64_t*>(node + 0x30))
		return 0;
	return HasVitals(body, Layout::octopusStats, 0x31C) ? body : 0;
}

// Soldier_GetPlayerDisposition uses the game's current alliance with Snake.
// Native neutral actors need not behave like the trainer's Passive copies.
using PlayerDisposition = int(__fastcall*)(uintptr_t);
static PlayerDisposition playerDisposition{};

static bool ResolvePlayerDisposition()
{
	const auto fn = Signature("Soldier.playerDisposition", "48 89 5C 24 08 57 48 83 EC 20 48 8B D9 BF 01 00 00 00 48 8B 89 ?? ?? 00 00 48 85 C9 74 ?? 48 8B D3 E8 ?? ?? ?? ?? 84 C0 75 ?? 48 8B 8B ?? ?? 00 00 48 85 C9 74 ?? 48 8B D3 E8 ?? ?? ?? ?? 33 C9 84 C0 0F 45 F9");
	uint32_t first{}, second{};
	if (!fn || !Field(fn, 21, first, 0x4400, 0x4700) || !Field(fn, 45, second, 0x4400, 0x4700) ||
		first != Layout::navigation || second != first || !Code(ReassembleRelativeTarget(fn + 33, 1, 5)) ||
		!Code(ReassembleRelativeTarget(fn + 57, 1, 5))) return false;
	playerDisposition = reinterpret_cast<PlayerDisposition>(fn);
	return true;
}

static NativeCounts CountNativeActors(std::span<const Pmc::ManagerEntry> roster, uintptr_t original)
{
	NativeCounts counts{};
	// Bosses have a separate registry. Count the active original once,
	// even when an encounter also lists it in the soldier manager.
	if (original) ++counts.hostile;
	for (size_t i = 0; i < roster.size(); ++i)
	{
		const auto actor = roster[i].actor;
		if (!actor || actor == original || !IsReadableRange(actor, Layout::navigation + sizeof(uintptr_t)) ||
			!Data(*reinterpret_cast<const uintptr_t*>(actor))) continue;
		const auto sameActor = [actor](const auto& slot) { return slot.actor == actor; };
		if (std::ranges::any_of(roster.first(i), sameActor)) continue;
		// Include retiring copies in the exclusion until their slot is released.
		const auto handle = *reinterpret_cast<const uint64_t*>(actor + 0x10);
		if (std::any_of(spawned.begin(), spawned.begin() + tracked, [=](const SpawnRecord& r) {
			return r.body == actor && r.handle == handle;
		})) continue;
		const auto life = SoldierLife(actor);
		if (!life || *life <= 0) continue;
		switch (playerDisposition(actor))
		{
		case 0: ++counts.friendly; break;
		case 1: ++counts.neutral; break;
		case 2: ++counts.hostile; break;
		default: return {};
		}
	}
	counts.valid = 1;
	return counts;
}

static void PublishNativeCounts()
{
	if (!playerDisposition) return;
	NativeCounts next{};
	char stage[9]{};
	__try
	{
		if (CurrentStage(stage) && stage[0] == 's')
			next = CountNativeActors(Pmc::Actors(), ActiveOriginalBoss(stage));
	}
	__except (EXCEPTION_EXECUTE_HANDLER) { next = {}; }
	nativeCounts.store(next, std::memory_order_relaxed);
}

static NpcSpawnStatus TeleportToPlayer(uintptr_t motion)
{
	const auto state = playerStateSlot ? *reinterpret_cast<const uintptr_t*>(playerStateSlot) : 0;
	if (!state || !IsReadableCommittedAddress(state + 0x3B)) return NpcSpawnStatus::PlayerUnavailable;
	const auto original = ActiveOriginalBoss(reinterpret_cast<const char*>(state + 0x34));
	const size_t total = tracked + (original ? 1 : 0);
	teleportedCount.store(0);
	teleportTotal.store(static_cast<unsigned>(total));
	if (!total) return NpcSpawnStatus::NothingToTeleport;
	if (!teleportMotion) return NpcSpawnStatus::UnsupportedSpawnProfile;
	const auto player = reinterpret_cast<const float*>(motion + 0x10);
	// Consume each candidate just once. Even at the cap the whole request
	// tests at most 36 places and never stacks two copies on one point.
	unsigned candidate = 0, moved = 0;
	for (size_t i = 0; i < total && candidate < 36; ++i)
	{
		// Give the original first choice, including when there are zero copies.
		auto* record = original && !i ? nullptr : &spawned[i - (original ? 1 : 0)];
		if (record && (record->retire || !StillOwned(*record) ||
			(record->program == NpcProgramId::HavenTrooper && !HasVitals(record->body,Layout::soldierStats,0x31C)))) continue;
		const auto body = record ? record->body : original;
		if (*reinterpret_cast<const uintptr_t*>(body) == Boss::mantisVtable)
		{
			Boss::Point spot{};
			if (Boss::MantisSpot(motion, 0.f, 3000.f, candidate, 0, spot) && MoveActor(body, spot)) ++moved;
			continue;
		}
		if (record ? record->program == NpcProgramId::RagingRavenBeast :
			*reinterpret_cast<const uint32_t*>(body + 0x18) == Boss::RavenIdentity)
		{
			Boss::Point spot{};
			if (Boss::RavenSpot(motion, 0.f, 3600.f, candidate, spot) && MoveActor(body, spot)) ++moved;
			continue;
		}
		const auto control = body + 0x2C0;
		if (!IsReadableCommittedAddress(control + 0x155)) continue;
		const float radius = *reinterpret_cast<const short*>(control + 0x154);
		const float height = *reinterpret_cast<const short*>(control + 0x152);
		if (radius <= 0 || radius > 700.f || height < radius || height > 1600.f) continue;
		while (candidate < 36)
		{
			const unsigned slot = candidate++;
			const unsigned ring = slot < 8 ? 0 : slot < 20 ? 1 : 2;
			const unsigned index = slot - (ring == 0 ? 0 : ring == 1 ? 8 : 20);
			const float angle = 6.2831853f * index / (8 + 4 * ring);
			const float range = 2200.f + 1500.f * ring;
			Boss::Point spot{};
			const bool localPost = record && record->post.cursor;
			const auto findSpot = localPost || *reinterpret_cast<const uintptr_t*>(body) == Boss::wolfVtable ? Boss::GroundSpot : Boss::ClearSpot;
			if (!findSpot(motion, player[0] + range * std::cos(angle), player[2] + range * std::sin(angle),
				localPost ? 400.f : radius, localPost ? 700.f : height, spot)) continue;
			if (MoveActor(body, spot))
			{
				if (record) record->stall = {};
				if (localPost) Pmc::MovePost(*record, motion, spot);
				++moved;
			}
			break;
		}
	}
	teleportedCount.store(moved);
	TrainerLog::Write("Teleport NPCs to player: moved=%u total=%zu original=%d", moved, total, original != 0);
	return NpcSpawnStatus::Teleported;
}

static NpcSpawnStatus DeleteSpawned()
{
	if (!tracked) return NpcSpawnStatus::NothingToDelete;
	const auto before = tracked;
	bool blocked = false;
	for (size_t i = tracked; i > 0; --i)
	{
		auto& record = spawned[i - 1];
		if (!StillOwned(record)) continue;
		if (IsBoss(record.program))
		{
			// The game unlinks the node and its children, then runs cleanup.
			if (!RemoveBossCopy(record)) blocked = true;
		}
		else if (IsSoldier(record.program))
		{
			if (!Pmc::DestroySoldier(record.body))
				record.retire = retirementPending = true;
		}
	}
	PruneRecords();
	removedCount.store(static_cast<unsigned>(before - tracked), std::memory_order_relaxed);
	TrainerLog::Write("Delete spawned NPCs: before=%zu remaining=%zu", before, tracked);
	if (blocked) return NpcSpawnStatus::EffectsUnlinked;
	return tracked ? NpcSpawnStatus::DeletePending : NpcSpawnStatus::Deleted;
}

// Evaluate dependencies once. A new enabled row has no access until its
// requirements are registered below and its native command validates.
static const char* ScriptIssue(NpcProgramId program, const char* stage);

static bool InstallSoldierPatrol()
{
	const auto begin = Signature("Soldier.patrol", "40 57 48 83 EC 20 48 8B 01 48 8B F9 FF 90 48 02 00 00 48 8B 07 48 8B CF FF 90 B8 01 00 00 F6 87 ?? ?? 00 00 10 48 8B CF 74 ?? 48 8B 07");
	if (!Field(begin, 32, Layout::patrolFlags, 0xB000, 0xC000, 4)) return false;
	Pmc::beginPatrol = reinterpret_cast<Pmc::BeginPatrol>(begin);
	return true;
}

static bool ResolveRebelPatrol()
{
	const auto ctor = Signature("Rebel.constructor", "48 8B CB 48 89 BB D8 E7 00 00 E8 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? 48 89 03 45 8B CE 44 8B C5 41 8B D7 48 8B CB E8 ?? ?? ?? ?? 84 C0");
	if (!ctor) return false;
	const auto table = ReassembleRelativeTarget(ctor + 15, 3, 7);
	if (!Data(table, 0x4D8) || *reinterpret_cast<const Pmc::BeginPatrol*>(table + 0x1C0) != Pmc::beginPatrol)
		return false;
	Pmc::rebelVtable = table;
	return true;
}

static bool InstallFrogPatrol()
{
	const auto ctor = Signature("FROG.constructor", "48 8D 05 ?? ?? ?? ?? 48 89 03 48 8D 8B 80 E9 00 00 48 89 BB 30 E8 00 00 89 BB 38 E8 00 00");
	if (!ctor) return false;
	const auto table = ReassembleRelativeTarget(ctor, 3, 7);
	if (!Data(table, 0x200)) return false;
	if (*reinterpret_cast<const Pmc::BeginPatrol*>(table + 0x1C0) != Pmc::beginPatrol) return false;
	Pmc::frogVtable = table;
	return true;
}

bool Install(uintptr_t stateSlot)
{
	using namespace Compatibility;
	using Id = NpcProgramId;
	coreIssue = "The game executable or player state could not be verified.";
	if (!InspectGame() || !Data(stateSlot)) return false;
	playerStateSlot = stateSlot;
	constexpr auto runGclScriptSig = "48 89 5C 24 08 57 48 83 EC 20 48 8B C2 48 8B D9 48 8B C8 41 8B D0";
	constexpr auto registerActorSig = "40 53 56 41 54 48 83 EC 20 48 89 7C 24 48 48 8D 41 28 48 8B DA";
	constexpr auto restoreActorVitalsSig = "40 53 48 83 EC 20 8B 81 18 03 00 00 48 8B D9 8B 91 20 03 00 00 89 81 14 03 00 00 8B 81 28 03 00 00 89 81 24 03 00 00 48 8B 41 30 89 91 1C 03 00 00";
	runGclScriptAddress = Signature("GCL.run", runGclScriptSig);
	coreIssue = "The stage script dispatcher is unavailable.";
	if (!runGclScriptAddress) return false;
	teleportMotion = reinterpret_cast<TeleportMotion>(Signature("NPC.teleport", "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 20 48 8B F2 48 8B D9 E8 ?? ?? ?? ?? 48 83 A3 80 01 00 00 F7"));
	TrainerLog::Write("NPC teleport and recovery available=%d", teleportMotion != nullptr);
	const auto lookup = Signature("GCL.lookup", "E8 ?? ?? ?? ?? 8B FB 4C 8B C0 81 E7 FF 7F 00 00 48 FF CF 48 8B 08 48 8D 3C B9");
	const auto table = lookup ? ReassembleRelativeTarget(lookup, 1, 5) : 0;
	const auto tableLoad = LocalSignature("GCL.table", table,
		{0x48,0x8D,0x1D,-1,-1,-1,-1,0x74,-1,0x48,0x8D,0x4C,0x24,0x40,0xE8,-1,-1,-1,-1,0x0F,0x10,0x0D});
	coreIssue = "The stage procedure table could not be verified.";
	if (!tableLoad) return false;
	procedures = reinterpret_cast<const ProcedureTable*>(ReassembleRelativeTarget(tableLoad, 3, 7));
	if (!Data(reinterpret_cast<uintptr_t>(procedures), sizeof(ProcedureTable))) return false;
	requestDestroy = reinterpret_cast<RequestDestroy>(Signature("NPC.destroy", "40 57 48 83 EC 20 48 8B F9 48 B8 FF FF FF FF FF FF 0F 00 48 23 F8 0F 84 ?? ?? ?? ?? 48 39 4F 30 74 20"));
	coreIssue = "NPC cleanup is unavailable. Spawning disabled.";
	if (!requestDestroy) return false;
	// Each group returns a stable failure label. A missing optional signature
	// cannot poison a subsequent independent group.
	const auto test = [](const char* label, auto fn) -> const char* {
		missing = nullptr;
		HookGroup hooks;
		bool ready{};
		if constexpr (std::is_invocable_v<decltype(fn), HookGroup&>) ready = fn(hooks);
		else ready = fn();
		if (Check(label, ready && hooks.Commit(label))) return nullptr;
		return missing ? missing : label;
	};
	const char* teleport = teleportMotion ? nullptr : "NPC.teleport";
	const auto gcl = test("GCL actor state", Boss::InstallGclState);
	const auto registry = gcl ? gcl : test("Boss registry and child effects", Boss::InstallRegistry);
	const auto octopus = registry ? registry : test("Octopus combat and cleanup", [](HookGroup& hooks) {
		return Boss::InstallOctopus(hooks) && Boss::InstallDamage(hooks, Id::LaughingOctopusBeast);
	});
	octopusReady = !octopus;
	const auto beauty = registry ? registry : test("Beauty HUD and damage", [](HookGroup& hooks) {
		return Boss::InstallBeauty(hooks) && Boss::InstallDamage(hooks, Id::LaughingOctopusBeauty);
	});
	Boss::beautyReady = !beauty;
	const auto bar = registry ? registry : test("Boss health bar", Boss::InstallBossBar);
	const auto render = registry ? registry : test("Render slots", Boss::ResolveRenderSlots);
	const auto slots = bar ? bar : render;
	const auto liquid = render ? render : teleport ? teleport : test("Liquid duel and cleanup", [](HookGroup& hooks) {
		return Boss::InstallLiquid(hooks) && Boss::InstallLiquidPhases(hooks);
	});
	const auto duel = liquid ? liquid : test("Liquid duel controller", Boss::ResolveDuelController);
	Boss::targetingIssue = duel ? duel : test("Liquid nearest target", Boss::InstallLiquidTargeting);
	if (!liquid && !test("Liquid grab recovery", Boss::InstallLiquidRecovery))
		test("Liquid idle recovery", Boss::InstallLiquidIdleRecovery);
	if (!liquid) test("Liquid hit recovery", Boss::InstallLiquidHitRecovery);
	if (!duel) test("Liquid duel get-up", Boss::InstallSnakeRecovery);
	if (!duel) test("Liquid ending recovery", Boss::InstallLiquidEnding);
	const auto fragments = slots ? slots : test("Fragment guard", Boss::InstallFragmentGuard);
	const auto vamp = fragments ? fragments : teleport ? teleport : test("Vamp cleanup and damage", [](HookGroup& hooks) {
		return Boss::InstallVamp(hooks) && Boss::InstallDamage(hooks, Id::Vamp);
	});
	Boss::vampReady = !vamp;
	const auto raven = fragments ? fragments : test("Raven combat and damage", [](HookGroup& hooks) {
		return Boss::InstallRaven(hooks) && Boss::InstallDamage(hooks, Id::RagingRavenBeast);
	});
	Boss::ravenReady = !raven;
	const auto wolf = slots ? slots : teleport ? teleport : test("Wolf combat and cleanup", Boss::InstallWolf);
	Boss::wolfReady = !wolf;
	const auto mantis = slots ? slots : teleport ? teleport : test("Mantis targeting and physics", [](HookGroup& hooks) {
		return Boss::InstallMantis(hooks) && Boss::InstallMantisAim(hooks) && Boss::InstallMantisPuppet(hooks);
	});
	Boss::mantisReady = !mantis;

	const auto soldiers = test("Soldier registration and cleanup", [&](HookGroup& hooks) {
		registerActorAddress = Signature("Soldier.register", registerActorSig);
		restoreActorVitalsAddress = Signature("Soldier.vitals", restoreActorVitalsSig);
		return registerActorAddress && restoreActorVitalsAddress && Pmc::Install(hooks);
	});
	const auto patrol = soldiers ? soldiers : gcl ? gcl : teleport ? teleport : test("Soldier patrol", InstallSoldierPatrol);
	pmcReady = !patrol;
	const auto frog = patrol ? patrol : test("FROG patrol", InstallFrogPatrol);
	if (!patrol) test("Additional squads", Pmc::ResolveSquadCreation);
	Pmc::localPostsReady = !patrol && !test("Soldier local patrols", [](HookGroup& hooks) {
		const auto waypoint = Signature("FROG.waypoint", "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 48 8B F9 8B F2 48 8B 49 50 E8 ?? ?? ?? ?? 48 8B D0 48 8B CF 48 8B D8 E8 ?? ?? ?? ?? 48 8D 4F 10");
		return waypoint && hooks.Add(reinterpret_cast<void*>(waypoint), &Pmc::SetLocalWaypoint,
			reinterpret_cast<void**>(&Pmc::originalWaypoint));
	});
	Pmc::attitudesReady = !patrol && !test("Soldier attitudes", Pmc::InstallAttitudes);
	const auto rebel = patrol ? patrol : test("Rebel patrol", ResolveRebelPatrol);
	if (!soldiers) test("Native NPC counter", ResolvePlayerDisposition);
	bool any = false;
	for (size_t i = 0; i < IM_ARRAYSIZE(g_NpcDefinitions); ++i)
	{
		const auto& npc = g_NpcDefinitions[i];
		auto& issue = issues[i];
		issue = "No compatibility checks registered.";
		if (!npc.hasSpawnProfile) continue;
		switch (npc.programId)
		{
		case Id::SouthAmericaPMC: issue = patrol; break;
		case Id::SouthAmericaRebel: issue = rebel; break;
		case Id::HavenTrooper: issue = frog; break;
		case Id::LaughingOctopusBeast: issue = octopus; break;
		case Id::Vamp: issue = vamp; break;
		case Id::LiquidOcelot: issue = liquid; break;
		case Id::RagingRavenBeast: issue = raven; break;
		case Id::CryingWolfBeast: issue = wolf; break;
		case Id::ScreamingMantisBeast: issue = mantis; break;
		default:
			if (IsBeauty(npc.programId))
				issue = beauty ? beauty : Data(Boss::ActorVtable(static_cast<uint32_t>(npc.programId))) ?
					nullptr : "Beauty constructor";
			break;
		}
		TrainerLog::Write("NPC profile [%s] %s%s", npc.name, issue ? "DISABLED " : "OK", issue ? issue : "");
		any |= !issue;
	}
	coreIssue = nullptr;
	// Seed the first preview even if the trainer is loaded while paused.
	PublishNativeCounts();
	return any;
}

static NpcSpawnStatus RecoverDuel(uintptr_t motion)
{
	char stage[9]{};
	if (!Boss::liquidStance.enter && !Boss::liquidHitWait && !Boss::snakeDown && !Boss::queueLiquidAction) return NpcSpawnStatus::UnsupportedSpawnProfile;
	if (!CurrentStage(stage) || std::strcmp(stage, "s05a50l")) return NpcSpawnStatus::WrongEncounter;
	const auto owner = Boss::ActiveLiquid();
	if (!owner) return NpcSpawnStatus::WrongEncounter;
	if (Boss::RecoverSlowDuel(owner, motion)) return NpcSpawnStatus::BothRecoveryRequested;
	const bool stand = Boss::RequestSnakeGetUp(owner, motion);
	unsigned requested = Boss::RecoverLiquidFighter(owner) ? 1u : 0u;
	for (size_t i = 0; i < tracked; ++i)
	{
		const auto& r = spawned[i];
		if (r.program == NpcProgramId::LiquidOcelot && !r.retire && r.liquidLife > 0 &&
			r.body != owner && StillOwned(r) && Boss::RecoverLiquidFighter(r.body)) ++requested;
	}
	TrainerLog::Write("Duel recovery: Snake get-up=%d Liquid fighters=%u", stand, requested);
	if (stand) return requested ? NpcSpawnStatus::BothRecoveryRequested : NpcSpawnStatus::SnakeRecoveryRequested;
	return requested ? NpcSpawnStatus::LiquidRecoveryRequested : NpcSpawnStatus::NoDuelRecovery;
}

static NpcSpawnStatus Dispatch(uintptr_t motion, const Request& request)
{
	if (GetTickCount64() > request.deadline) return NpcSpawnStatus::Expired;
	PruneRecords();
	if (request.program == NpcProgramId::DeleteSpawned) return DeleteSpawned();
	if (request.program == NpcProgramId::TeleportToPlayer) return TeleportToPlayer(motion);
	if (request.program == NpcProgramId::RecoverDuel) return RecoverDuel(motion);
	if (Compatibility::Issue(request.program)) return NpcSpawnStatus::UnsupportedSpawnProfile;
	if (request.attitude != Attitude::Hostile && (!IsSoldier(request.program) || !Pmc::attitudesReady))
		return NpcSpawnStatus::UnsupportedSpawnProfile;
	char stage[9]{};
	if (!CurrentStage(stage)) return NpcSpawnStatus::WrongEncounter;
	if (const auto error = ScriptIssue(request.program, stage))
	{
		TrainerLog::Write("NPC script rejected program=%06X %s", static_cast<unsigned>(request.program), error);
		return NpcSpawnStatus::UnsupportedSpawnProfile;
	}
	if (tracked >= TrainerLimit(request.program)) return NpcSpawnStatus::SpawnLimitReached;
	const auto player = reinterpret_cast<const float*>(motion + 0x10);
	float dx = 1, dz = 0;
	if (pitch && IsReadableCommittedAddress(pitch) && IsReadableCommittedAddress(pitch + 11))
	{
		dx = *reinterpret_cast<const float*>(pitch + 8);
		dz = -*reinterpret_cast<const float*>(pitch);
	}
	const float x = player[0] + dx * request.distance, y = player[1], z = player[2] + dz * request.distance;
	if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return NpcSpawnStatus::PlayerUnavailable;
	uint32_t id = ++nextId & 0xFFFFFF;
	if (!id) id = ++nextId & 0xFFFFFF;
	if (IsBoss(request.program))
		return Boss::Spawn(request.program, request.program == NpcProgramId::ScreamingMantisBeast ? 0x01000000u | id : id, x, y, z, motion);
	if (request.program == NpcProgramId::HavenTrooper && Pmc::frogVtable)
	{
		if (tracked >= SpawnLimit-1 && ActiveOriginalBoss(stage)) return NpcSpawnStatus::SpawnLimitReached;
		return Pmc::SpawnFrog(0x01000000u | id, x, z, motion, request.attitude);
	}
	if (IsSoldier(request.program) && pmcReady)
		return Pmc::Spawn(request.program, 0x01000000u | id, x, z, motion, request.attitude);
	return NpcSpawnStatus::UnsupportedSpawnProfile;
}

void Cancel()
{
	auto expected = NpcSpawnStatus::Queued;
	status.compare_exchange_strong(expected, NpcSpawnStatus::Idle);
}

void ProcessQueue(uintptr_t motion)
{
	const auto current = status.load(std::memory_order_acquire);
	if (current == NpcSpawnStatus::Running) return;
	// A manual recovery may be the first request after loading the trainer.
	// It must not depend on Remember() having registered a copy this session.
	if (Boss::endingRequest.owner) Boss::CompleteEndingMotion(Boss::ActiveLiquid());
	if (Pmc::detachedCount) Pmc::RetireDetachedItems();
	MaintainActors(motion);
	// MaintainActors now validates every owned profile even below capacity.
	if (current != NpcSpawnStatus::Queued) return;
	auto expected = NpcSpawnStatus::Queued;
	if (!status.compare_exchange_strong(expected, NpcSpawnStatus::Running)) return;
	const auto result = Dispatch(motion, pending);
	PublishSpawnCounts();
	TrainerLog::Write("Spawn program=%06X result=%u attitude=%u", static_cast<unsigned>(pending.program),
		static_cast<unsigned>(result), static_cast<unsigned>(pending.attitude));
	status.store(result, std::memory_order_release);
}

static bool CurrentStage(char (&name)[9])
{
	// The stage can unload between a preview or effect update and the next game tick.
	__try
	{
		const auto state = playerStateSlot ? *reinterpret_cast<const uintptr_t*>(playerStateSlot) : 0;
		if (!state) return false;
		std::memcpy(name, reinterpret_cast<const void*>(state + 0x34), 8);
		return name[0] != 0;
	}
	__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Read-only. The caller has already checked the boss encounter. Soldiers
// resolve their stage-specific templates here for both preview and dispatch.
static const char* ScriptIssue(NpcProgramId program, const char* stage)
{
	if (!stage || !*stage) return "Waiting for gameplay.";
	if (program == NpcProgramId::HavenTrooper)
	{
		const auto profile = Pmc::FrogStage(stage);
		if (!profile) return "Requires a FROG squad in s01a40l, s02a50l, s02a60l, s04a30l, s05a10l or s05a20l.";
		if (!std::strcmp(stage, "s02a60l") && !Pmc::localPostsReady) return "Local FROG patrols unavailable for this game build.";
		uint8_t script[256]{};
		return Pmc::FrogCommand(*profile, script) ? nullptr : "FROG spawn command missing, changed or ambiguous.";
	}
	if (program == NpcProgramId::SouthAmericaPMC || program == NpcProgramId::SouthAmericaRebel)
	{
		if (std::strcmp(stage, "s02a10l")) return "Requires Cove Valley.";
		if (!Pmc::localPostsReady) return "Local patrols unavailable for this game build.";
		if (program == NpcProgramId::SouthAmericaRebel && !Pmc::attitudesReady)
			return "Rebel targeting unavailable for this game build.";
		return Pmc::CoveValleyCall(program) ? nullptr : "Soldier call or procedure missing, changed or ambiguous.";
	}
	BossCommands commands{};
	return ResolveBossCommands(program, commands);
}

// Preview only. The player update repeats stage, capacity and owner checks.
static const char* Unavailable(const NpcDefinition& npc, const char* stage)
{
	if (!npc.hasSpawnProfile) return "No spawn profile yet.";
	if (const auto issue = Compatibility::Issue(npc.programId)) return issue;
	if (!*stage) return "Waiting for gameplay.";
	__try
	{
		switch (npc.programId)
		{
		case NpcProgramId::HavenTrooper:
		{
			if (!Pmc::frogVtable) return "FROG hooks unavailable.";
			if (const auto issue = ScriptIssue(npc.programId, stage)) return issue;
			if (!Pmc::PlanSquad(Pmc::frogVtable)) return "Requires an active FROG squad and room on the stage.";
			return nullptr;
		}
		case NpcProgramId::SouthAmericaRebel:
		case NpcProgramId::SouthAmericaPMC:
		{
			if (!pmcReady) return "Soldier hooks unavailable.";
			if (const auto issue = ScriptIssue(npc.programId, stage)) return issue;
			if (!Pmc::HasSoldierSpace()) return "All soldier slots on this stage are occupied.";
			if (npc.programId == NpcProgramId::SouthAmericaRebel && !Pmc::PlanSquad(Pmc::rebelVtable))
				return "Requires an active Rebel squad and room on the stage.";
			return nullptr;
		}
		case NpcProgramId::ScreamingMantisBeast:
			return !std::strcmp(stage,"s05a20l") && Boss::ActiveMantis() ? nullptr : "Requires the Screaming Mantis Beast fight.";
		case NpcProgramId::ScreamingMantisBeauty:
			return !std::strcmp(stage,"s05a20l") && Boss::ActiveBeauty(Boss::MantisBeautyProgram) ? nullptr : "Requires the Screaming Mantis Beauty fight.";
		case NpcProgramId::CryingWolfBeast:
			return !std::strcmp(stage,"s04a30l") && Boss::ActiveWolf() ? nullptr : "Requires the Crying Wolf Beast fight.";
		case NpcProgramId::CryingWolfBeauty:
			return !std::strcmp(stage,"s04a30l") && Boss::ActiveBeauty(Boss::WolfBeautyProgram) ? nullptr : "Requires the Crying Wolf Beauty fight.";
		case NpcProgramId::LiquidOcelot:
			{
			const auto owner = !std::strcmp(stage, "s05a50l") ? Boss::ActiveLiquid() : 0;
			if (!owner) return "Requires the active Liquid Ocelot duel.";
			return Boss::LiquidFreeCombat(owner) ? nullptr : "Spawning pauses during transitions and the final slow exchange.";
		}
		case NpcProgramId::Vamp:
			return !std::strcmp(stage,"s04a60l") && Boss::vampReady && Boss::VampActive() ? nullptr : "Requires the Vamp fight.";
		case NpcProgramId::RagingRavenBeast:
			return !std::strcmp(stage,"s03a70l") && Boss::ravenReady && Boss::ActiveRavenBody() ? nullptr : "Requires the Raven Beast fight.";
		case NpcProgramId::RagingRavenBeauty:
			return !std::strcmp(stage,"s03a70l") && Boss::ActiveBeauty(Boss::RavenBeautyProgram) ? nullptr : "Requires the Raven Beauty fight.";
		case NpcProgramId::LaughingOctopusBeast:
			return !std::strcmp(stage,"s02a50l") && octopusReady && *Boss::stageActor ? nullptr : "Requires the Octopus Beast fight.";
		case NpcProgramId::LaughingOctopusBeauty:
			return !std::strcmp(stage,"s02a50l") && Boss::ActiveBeauty(Boss::BeautyProgram) ? nullptr : "Requires the Octopus Beauty fight.";
		default: return "No spawn profile yet.";
		}
	}
	__except (EXCEPTION_EXECUTE_HANDLER) { return "Waiting for the stage to finish loading."; }
}

// The trainer worker reads the live tables only on request. Publish only
// copied stage data and static labels, never pointers to game objects.
struct MenuPreview
{
	char stage[9]{};
	const char* reasons[IM_ARRAYSIZE(g_NpcDefinitions)]{};
	int first = -1;
	bool hasBoss = false;
	bool hasDuel = false;
};
enum class PreviewState { Idle, Requested, Ready };
static std::atomic<PreviewState> previewState{PreviewState::Idle};
static MenuPreview previewResult{};

void RefreshPreview()
{
	if (previewState.load(std::memory_order_acquire) != PreviewState::Requested) return;
	MenuPreview next{};
	if (!CurrentStage(next.stage)) next.stage[0] = 0;
	if (!std::strcmp(next.stage, "s05a50l"))
	{
		__try { next.hasDuel = Boss::ActiveLiquid() != 0; }
		__except (EXCEPTION_EXECUTE_HANDLER) { next.hasDuel = false; }
	}
	for (int i = 0; i < IM_ARRAYSIZE(g_NpcDefinitions); ++i)
	{
		const auto& row = g_NpcDefinitions[i];
		next.reasons[i] = Unavailable(row, next.stage);
		if (!next.reasons[i] && IsBoss(row.programId))
		{
			__try { next.reasons[i] = ScriptIssue(row.programId, next.stage); }
			__except (EXCEPTION_EXECUTE_HANDLER) { next.reasons[i] = "Stage script unavailable during loading."; }
		}
		if (row.hasSpawnProfile && next.reasons[i] && !Compatibility::Issue(row.programId) &&
			(next.reasons[i] != previewResult.reasons[i] || std::strcmp(next.stage, previewResult.stage)))
			TrainerLog::Write("NPC preview [%s] %s", row.name, next.reasons[i]);
		if (next.reasons[i]) continue;
		if (next.first < 0) next.first = i;
		if (IsBoss(row.programId)) next.hasBoss = true;
	}
	previewResult = next;
	previewState.store(PreviewState::Ready, std::memory_order_release);
}

// Single render-thread consumer. Never wait for the worker inside Present.
static const MenuPreview* PreviewForStage(const char* stage)
{
	static MenuPreview cached{};
	static bool initialized{};
	static ULONGLONG nextRefresh{};
	static unsigned lastCount{};
	auto state = previewState.load(std::memory_order_acquire);
	if (state == PreviewState::Ready)
	{
		cached = previewResult;
		initialized = true;
		state = PreviewState::Idle;
		previewState.store(state, std::memory_order_release);
	}
	const auto now = GetTickCount64();
	const auto count = TrackedCount();
	const bool matches = initialized && !std::strcmp(cached.stage, stage);
	if (state == PreviewState::Idle && (!matches || now >= nextRefresh || count != lastCount))
	{
		lastCount = count;
		nextRefresh = now + 250;
		previewState.store(PreviewState::Requested, std::memory_order_release);
	}
	return matches ? &cached : nullptr;
}

void DrawTab(float scale)
{
	if (!ImGui::BeginTabItem("Actors")) return;
	align_text(nullptr, TextAlignment::BeginTabNoHotkeys);
	ImGui::TextUnformatted("NPC Spawner");
	if (Compatibility::changedBuild)
		ImGui::TextWrapped("%s Compatibility checks are active.", Compatibility::changedBuild);
	if (Compatibility::coreIssue)
	{
		ImGui::TextWrapped("%s", Compatibility::coreIssue);
		align_text(nullptr, TextAlignment::EndTab);
		ImGui::EndTabItem();
		return;
	}
	ImGui::Separator();
	static int selected = 3;
	static float distance = 1500;
	char stage[9]{};
	if (!CurrentStage(stage)) stage[0] = 0;
	const bool inVampArena = !std::strcmp(stage, "s04a60l");
	const auto* preview = PreviewForStage(stage);
	if (!preview)
	{
		ImGui::TextDisabled("Checking stage...");
		align_text(nullptr, TextAlignment::EndTab);
		ImGui::EndTabItem();
		return;
	}
	const auto& reasons = preview->reasons;
	const bool hasBoss = preview->hasBoss;
	const int first = preview->first;
	static char lastStage[9]{};
	if (std::strcmp(stage,lastStage))
	{
		std::memcpy(lastStage,stage,sizeof(stage));
		if (first >= 0) selected = first;
	}
	if (first >= 0 && reasons[selected] && IsBoss(g_NpcDefinitions[selected].programId)) selected = first;
	if (stage[0]=='s' && stage[1]=='0' && stage[2]>='1' && stage[2]<='5')
		ImGui::Text("Act %c   |   %s", stage[2], stage);
	else ImGui::Text("Current stage: %s", *stage ? stage : "Loading...");
	const auto counts = spawnCounts.load(std::memory_order_relaxed);
	const auto native = nativeCounts.load(std::memory_order_relaxed);
	const int spawnedAlive = counts.hostile + counts.friendly + counts.passive;
	ImGui::SameLine(0.f, ImGui::GetFontSize());
	if (native.valid)
	{
		ImGui::Text("Total alive  %d", native.Total() + spawnedAlive);
		ImGui::TextWrapped("Native NPCs alive  %d   |   Hostile  %d   |   Friendly  %d   |   Neutral  %d",
			native.Total(), native.hostile, native.friendly, native.neutral);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Living soldiers loaded by the stage and the active original boss, including those off screen.");
	}
	else
	{
		ImGui::TextDisabled("Total alive  --");
		ImGui::TextDisabled("Native NPCs alive  --");
	}
	ImGui::TextWrapped("Spawned NPCs alive  %d   |   Hostile  %d   |   Friendly  %d   |   Passive  %d",
		spawnedAlive, counts.hostile, counts.friendly, counts.passive);
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Only counts NPCs you spawned. Sleeping soldiers are alive. Boss copies count as hostile.");
	auto current = status.load(std::memory_order_acquire);
	if (current == NpcSpawnStatus::Queued && GetTickCount64() > pending.deadline &&
		status.compare_exchange_strong(current, NpcSpawnStatus::Expired))
		current = NpcSpawnStatus::Expired;
	const bool busy = current == NpcSpawnStatus::Queued || current == NpcSpawnStatus::Running;
	ImGui::BeginDisabled(busy);
	ImGui::SetNextItemWidth(400 * scale);
	if (TrainerLayout::BeginRememberedCombo("NPC", g_NpcDefinitions[selected].name))
	{
		for (int i = 0; i < IM_ARRAYSIZE(g_NpcDefinitions); ++i)
		{
			const auto& row = g_NpcDefinitions[i];
			if (!i || std::strcmp(row.act, g_NpcDefinitions[i - 1].act))
				ImGui::SeparatorText(row.act);
			ImGui::BeginDisabled(reasons[i] != nullptr);
			if (ImGui::Selectable(row.name, i == selected))
			{
				selected = i;
				status.store(NpcSpawnStatus::Idle);
			}
			ImGui::EndDisabled();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			{
				if (row.hasSpawnProfile && Compatibility::Issue(row.programId))
					ImGui::SetTooltip("%s\nCompatibility check failed: %s", row.act, reasons[i]);
				else ImGui::SetTooltip("%s\n%s", row.act, reasons[i] ? reasons[i] : "Available here");
			}
		}
		TrainerLayout::EndRememberedCombo();
	}
	const auto& npc = g_NpcDefinitions[selected];
	const bool boss = IsBoss(npc.programId);
	const bool vamp = npc.programId == NpcProgramId::Vamp;
	const bool liquid = npc.programId == NpcProgramId::LiquidOcelot;
	const bool raven = npc.programId == NpcProgramId::RagingRavenBeast;
	const bool wolf = npc.programId == NpcProgramId::CryingWolfBeast;
	const bool frog = npc.programId == NpcProgramId::HavenTrooper;
	const bool correctStage = !reasons[selected];
	const bool atLimit = counts.slots >= SpawnLimit - (boss || hasBoss ? 1u : 0u);
	if (boss || hasBoss) ImGui::Text("Limit: %u including the original boss", SpawnLimit);
	else ImGui::Text("Shared spawn limit: %u NPCs", SpawnLimit);
	ImGui::SetNextItemWidth(300 * scale);
	const float minimum = raven ? 3600.f : wolf ? 3000.f : npc.programId == NpcProgramId::ScreamingMantisBeast ? 2200.f :
		IsSoldier(npc.programId) ? 1200.f : liquid ? 1400.f : vamp ? 1100.f : 300.f;
	if (distance < minimum) distance = minimum;
	ImGui::SliderFloat("Spawn Distance", &distance, minimum, 5000.f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
	static Attitude enemyAttitude = Attitude::Hostile, rebelAttitude = Attitude::Friendly;
	auto& attitude = npc.programId == NpcProgramId::SouthAmericaRebel ? rebelAttitude : enemyAttitude;
	const bool canChoose = IsSoldier(npc.programId) && Pmc::attitudesReady;
	const auto option = [&](Attitude value, const char* label, const char* hint) {
		if (ImGui::RadioButton(label, (canChoose ? attitude : Attitude::Hostile) == value))
			attitude = value;
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("%s", canChoose ? hint : boss ? "Boss fights use scripted targeting." :
				"Soldier targeting is unavailable for this game build.");
	};
	ImGui::BeginDisabled(!canChoose);
	option(Attitude::Hostile, "Hostile", "Uses normal enemy behavior.");
	ImGui::SameLine();
	option(Attitude::Friendly, "Friendly", "Helps Snake fight enemy soldiers.");
	ImGui::SameLine();
	option(Attitude::Passive, "Passive", "Can move and take damage without fighting back.");
	ImGui::EndDisabled();
	ImGui::BeginDisabled(!correctStage || atLimit);
	if (ImGui::Button("Spawn NPC"))
	{
		pending = {npc.programId, distance, GetTickCount64() + 30000, canChoose ? attitude : Attitude::Hostile};
		status.store(NpcSpawnStatus::Queued, std::memory_order_release);
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled(current == NpcSpawnStatus::DeletePending || !counts.slots);
	if (ImGui::Button("Delete Spawned NPCs"))
	{
		pending = {NpcProgramId::DeleteSpawned, 0.f, GetTickCount64() + 30000};
		status.store(NpcSpawnStatus::Queued, std::memory_order_release);
	}
	ImGui::EndDisabled();
	if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
		ImGui::SetTooltip("Removes only NPCs and bosses spawned by this trainer session. Leaves original stage actors alone.");
	ImGui::BeginDisabled(!teleportMotion || (!counts.slots && !hasBoss));
	if (ImGui::Button("Teleport NPCs to Player"))
	{
		pending = {NpcProgramId::TeleportToPlayer, 0.f, GetTickCount64() + 30000};
		status.store(NpcSpawnStatus::Queued, std::memory_order_release);
	}
	ImGui::EndDisabled();
	if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
		ImGui::SetTooltip("Brings trainer spawns and the active original boss near Snake.");
	ImGui::EndDisabled();
	if (liquid || !std::strcmp(stage, "s05a50l"))
	{
		ImGui::BeginDisabled(busy || (!Boss::liquidStance.enter && !Boss::liquidHitWait && !Boss::snakeDown && !Boss::queueLiquidAction) || !preview->hasDuel || std::strcmp(stage, "s05a50l") != 0);
		if (ImGui::Button("Recover Duel"))
		{
			pending = {NpcProgramId::RecoverDuel, 0.f, GetTickCount64() + 30000};
			status.store(NpcSpawnStatus::Queued, std::memory_order_release);
		}
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
		{
			const char* snake = Boss::snakeDown ? "Helps Snake get up if the prompt is missing." : "Snake recovery unavailable for this build.";
			const char* opponent = Boss::liquidStance.enter && Boss::liquidHitWait ? "Helps Liquid or his copies resume fighting if he gets stuck after a hit or grab." :
				Boss::liquidStance.enter ? "Helps Liquid or his copies resume fighting if he gets stuck after a grab." :
				Boss::liquidHitWait ? "Helps Liquid or his copies resume fighting if he gets stuck after a hit." : "Liquid recovery unavailable for this build.";
			ImGui::SetTooltip("%s\n%s%s", snake, opponent,
				Boss::queueLiquidAction ? "\nResumes a stalled final exchange or ending." : "");
		}
		bool nearest = Boss::targetNearestLiquid.load(std::memory_order_relaxed);
		ImGui::BeginDisabled(Boss::targetingIssue != nullptr);
		if (ImGui::Checkbox("Target nearest Liquid Ocelot", &nearest))
			Boss::targetNearestLiquid.store(nearest, std::memory_order_relaxed);
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
		{
			if (Boss::targetingIssue) ImGui::SetTooltip("Targeting unavailable: %s", Boss::targetingIssue);
			else ImGui::SetTooltip("Face the closest active Liquid, including the original, while fighting freely.");
		}
	}
	if (vamp || inVampArena)
	{
		bool assist = vampCollisionAssist.load(std::memory_order_relaxed);
		if (ImGui::Checkbox("Vamp collision assist", &assist))
			vampCollisionAssist.store(assist, std::memory_order_relaxed);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Checks walls and floors during jumps and rescues stuck or fallen Vamps.\n"
				"Applies to the original and copies. Turn off for native movement and manual teleport only.");
	}
	if (!teleportMotion) ImGui::TextDisabled("Teleport and fall recovery unavailable for this game build.");
	if (npc.hasSpawnProfile && Compatibility::Issue(npc.programId))
		ImGui::TextWrapped("Compatibility check failed: %s", reasons[selected]);
	else if (!correctStage) ImGui::TextWrapped("%s", reasons[selected]);
	else if (atLimit)
		ImGui::TextWrapped("Spawn limit reached. Remove spawned NPCs to free slots.");
	else if (frog)
	{
		ImGui::TextWrapped("Squad and stage capacity may limit spawns. Killed copies clear automatically.");
		if (stealthCamo_Flag || Stealth_Ghost_Flag || Stealth_Overdrive_Flag || NoAlerts_Flag)
			ImGui::TextWrapped("Stealth or No Alerts is active. Soldiers may ignore Snake until contact.");
	}
	else if (npc.programId == NpcProgramId::SouthAmericaRebel || npc.programId == NpcProgramId::SouthAmericaPMC)
		ImGui::TextWrapped("Cove Valley only. Killed soldiers free their slots automatically. Sleeping soldiers stay.");
	else if (raven)
		ImGui::TextWrapped("Spawns in flight. Only the original Raven advances the fight. Delete copies before unloading the trainer.");
	else if (liquid)
		ImGui::TextWrapped("Copies fight independently. Only the original controls the life bar and duel phases. Delete copies before unloading the trainer.");
	else if (vamp)
		ImGui::TextWrapped("Copies disappear when life or psyche reaches zero. Only the original Vamp revives and can finish the encounter. Delete copies before unloading the trainer.");
	else if (boss)
		ImGui::TextWrapped("Defeated copies disappear. Defeating the original ends the phase. Large groups may crash the game. Delete spawned NPCs before unloading the trainer.");
	if (current == NpcSpawnStatus::Queued && ImGui::Button("Cancel request")) Cancel();
	switch (status.load())
	{
	case NpcSpawnStatus::Queued: ImGui::TextUnformatted("Queued. Resume gameplay within 30 seconds."); break;
	case NpcSpawnStatus::Running: ImGui::TextUnformatted("Processing request..."); break;
	case NpcSpawnStatus::NothingToDelete: ImGui::TextUnformatted("No active spawns from this trainer session."); break;
	case NpcSpawnStatus::LiquidRecoveryRequested: ImGui::TextUnformatted("Requested recovery for Liquid."); break;
	case NpcSpawnStatus::SnakeRecoveryRequested: ImGui::TextUnformatted("Requested Snake to get up."); break;
	case NpcSpawnStatus::BothRecoveryRequested: ImGui::TextUnformatted("Requested recovery for Snake and Liquid."); break;
	case NpcSpawnStatus::NoDuelRecovery: ImGui::TextUnformatted("No matching recovery available. No changes made."); break;
	case NpcSpawnStatus::NothingToTeleport: ImGui::TextUnformatted("No active boss or trainer spawns to teleport."); break;
	case NpcSpawnStatus::Teleported:
		ImGui::Text("Teleported %u of %u NPCs near Snake.", teleportedCount.load(), teleportTotal.load());
		if (teleportedCount.load() < teleportTotal.load())
			ImGui::TextWrapped("Some NPCs could not be placed. Move into open space and try again.");
		break;
	case NpcSpawnStatus::Deleted: ImGui::Text("Spawned NPCs removed: %u", removedCount.load()); break;
	case NpcSpawnStatus::DeletePending: ImGui::Text("Removed %u. Some NPCs are still registered.", removedCount.load()); break;
	case NpcSpawnStatus::SpawnLimitReached:
		if (!atLimit) ImGui::Text("Last spawn blocked at the limit of %u.", SpawnLimit);
		break;
	case NpcSpawnStatus::EffectsUnlinked: ImGui::TextWrapped("Effect ownership could not be verified. Reload the checkpoint to remove this boss."); break;
	case NpcSpawnStatus::Success:
		if (IsBoss(pending.program))
			ImGui::TextColored(ImVec4(0.3f, 1, 0.3f, 1), "%s after last spawn: %u/%u (including original)",
				pending.program == NpcProgramId::LiquidOcelot ? "Liquid Ocelots" :
				pending.program == NpcProgramId::CryingWolfBeast ? "Wolves" :
				pending.program == NpcProgramId::ScreamingMantisBeast ? "Mantises" :
				pending.program == NpcProgramId::RagingRavenBeast ? "Ravens" : pending.program == NpcProgramId::Vamp ? "Vamps" :
				IsBeauty(pending.program) ? "Beauties" : "Beasts",
				Boss::countAfterSpawn.load(std::memory_order_relaxed), SpawnLimit);
		else ImGui::TextColored(ImVec4(0.3f, 1, 0.3f, 1), "Actor created.");
		break;
	case NpcSpawnStatus::Expired: ImGui::TextUnformatted("Request expired. Try again during gameplay."); break;
	case NpcSpawnStatus::WrongEncounter: ImGui::TextWrapped("Requires the matching boss encounter and phase."); break;
	case NpcSpawnStatus::InvalidRegistration: ImGui::TextUnformatted("Existing boss registration is invalid. Reload the checkpoint."); break;
	case NpcSpawnStatus::IdentityInUse: ImGui::TextUnformatted("Actor ID in use. Try again."); break;
	case NpcSpawnStatus::RegistryFull:
		ImGui::TextUnformatted(pending.program == NpcProgramId::HavenTrooper ? "No free FROG squad slot." :
			pending.program == NpcProgramId::SouthAmericaRebel ? "No free Rebel squad slot." : "Actor registry full.");
		break;
	case NpcSpawnStatus::PlayerUnavailable: ImGui::TextUnformatted("Player coordinates unavailable."); break;
	case NpcSpawnStatus::NoClearGround: ImGui::TextWrapped("No clear space nearby. Move into the open and try again."); break;
	case NpcSpawnStatus::RenderCapacityLow: ImGui::TextWrapped("Too few free rendering slots. Wait for effects to clear or delete spawned NPCs, then retry."); break;
	case NpcSpawnStatus::ActorCaptureFailed: ImGui::TextUnformatted("No new actor confirmed."); break;
	case NpcSpawnStatus::ActorInitializationFailed: ImGui::TextUnformatted("Actor initialization incomplete."); break;
	case NpcSpawnStatus::UnsupportedSpawnProfile: ImGui::TextUnformatted("Stage data does not match this profile."); break;
	default: break;
	}
	align_text(nullptr, TextAlignment::EndTab);
	ImGui::EndTabItem();
}
} // namespace NpcSpawn
