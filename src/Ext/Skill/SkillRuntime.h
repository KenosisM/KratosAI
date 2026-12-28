#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <Windows.h>
#include <Utilities/Stream.h>

struct SkillTypeData;

enum class SkillChannelSource : uint8_t
{
	Base = 0,
	Effect = 1,
	Occupant = 2,
	Passenger = 3,
	Manual = 4
};

struct SkillRuntimeChannel
{
	SkillChannelSource Source = SkillChannelSource::Base;
	DWORD SourceUnitId = 0;
	std::string SourceEffectId{};
	int SlotHint = 0;
	int Cooldown = 0;
	int ChargeCount = 0;
	int RechargeTimer = 0;
	int AutoCastTimer = 0;

	template <typename T>
	bool Serialize(T& stream)
	{
		return stream
			.Process(this->Source)
			.Process(this->SourceUnitId)
			.Process(this->SourceEffectId)
			.Process(this->SlotHint)
			.Process(this->Cooldown)
			.Process(this->ChargeCount)
			.Process(this->RechargeTimer)
			.Process(this->AutoCastTimer)
			.Success();
	}

	bool Load(ExStreamReader& stream)
	{
		return this->Serialize(stream);
	}

	bool Save(ExStreamWriter& stream) const
	{
		return const_cast<SkillRuntimeChannel*>(this)->Serialize(stream);
	}
};

// Runtime state for one unit x one skill (supports 1 primary + N extra channels).
struct SkillRuntime
{
	uint64_t SkillId = 0;   // stable FNV-1a of the canonical section name
	SkillTypeData* Data = nullptr; // cached, not serialized
	int Order = 0;          // order in the unit's Skills= list, for UI only
	int Cooldown = 0;       // primary channel remaining cooldown frames
	int ChargeCount = 0;    // primary channel current charges
	int RechargeTimer = 0;  // primary channel frames until next charge
	bool AutoCastEnabled = false;
	int AutoCastTimer = 0;  // primary channel autocast timer
	SkillChannelSource PrimarySource = SkillChannelSource::Base;
	DWORD PrimarySourceUnitId = 0;
	std::string PrimarySourceEffectId{};
	int PrimarySlotHint = 0;
	std::vector<SkillRuntimeChannel> ExtraChannels{};
	int LastAvailability = -1; // cached UI availability, not serialized
	int LastCostAffordable = -1; // cached cost affordability, not serialized

	int InstanceCount() const
	{
		return 1 + static_cast<int>(this->ExtraChannels.size());
	}

	template <typename T>
	bool Serialize(T& stream)
	{
		return stream
			.Process(this->SkillId)
			.Process(this->Order)
			.Process(this->Cooldown)
			.Process(this->ChargeCount)
			.Process(this->RechargeTimer)
			.Process(this->AutoCastEnabled)
			.Process(this->AutoCastTimer)
			.Process(this->PrimarySource)
			.Process(this->PrimarySourceUnitId)
			.Process(this->PrimarySourceEffectId)
			.Process(this->PrimarySlotHint)
			.Process(this->ExtraChannels)
			.Success();
	}

	bool Load(ExStreamReader& stream)
	{
		return this->Serialize(stream);
	}

	bool Save(ExStreamWriter& stream) const
	{
		return const_cast<SkillRuntime*>(this)->Serialize(stream);
	}
};
