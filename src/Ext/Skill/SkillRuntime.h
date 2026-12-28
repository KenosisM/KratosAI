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

// Everything that identifies *how* one cast is executed. Carried inside Pending
// across stages (windup/aim/approach) and applied through CastContextScope, so no
// call site has to hand-roll save/restore of ambient members.
struct SkillCastContext
{
	int Channel = -1;       // channel to pay with (-1 = first ready channel)
	int Slot = 0;           // FLH/muzzle slot of that channel
	bool ForceFire = false; // manual force-fire (ignores target allegiance)

	template <typename T>
	bool Serialize(T& stream)
	{
		return stream
			.Process(this->Channel)
			.Process(this->Slot)
			.Process(this->ForceFire)
			.Success();
	}

	bool Load(ExStreamReader& stream)
	{
		return this->Serialize(stream);
	}

	bool Save(ExStreamWriter& stream) const
	{
		return const_cast<SkillCastContext*>(this)->Serialize(stream);
	}
};

struct SkillCastContextScope
{
	SkillCastContext& Ref;
	SkillCastContext Prev;

	SkillCastContextScope(SkillCastContext& ref, const SkillCastContext& next)
		: Ref(ref), Prev(ref)
	{
		this->Ref = next;
	}

	~SkillCastContextScope()
	{
		this->Ref = this->Prev;
	}

	SkillCastContextScope(const SkillCastContextScope&) = delete;
	SkillCastContextScope& operator=(const SkillCastContextScope&) = delete;
};

enum class PendingCastPhase : uint8_t
{
	None = 0,
	RangeApproach,
	EngineApproach,
	RangeMove,
	Retreating,
	Aiming,
	Windup,
	Channel,
	Cast
};

struct SkillReadyTicket
{
	uint64_t OwnerProductionId = 0;
	uint64_t BoundNextSkillId = 0;
	bool Consumed = false;

	bool HasPendingOwner() const noexcept
	{
		return this->OwnerProductionId != 0;
	}

	bool IsConsumed() const noexcept
	{
		return this->Consumed;
	}

	void BindOwner(uint64_t productionSkillId) noexcept
	{
		this->OwnerProductionId = productionSkillId;
		this->BoundNextSkillId = 0;
		this->Consumed = false;
	}

	bool TryConsumeOnce(uint64_t nextSkillId, bool hasFallbackReadyOwner,
		uint64_t& outOwnerProductionId) noexcept
	{
		outOwnerProductionId = 0;
		if (this->Consumed)
		{
			return false;
		}
		if (this->OwnerProductionId == 0 && !hasFallbackReadyOwner)
		{
			return false;
		}
		this->Consumed = true;
		this->BoundNextSkillId = nextSkillId;
		outOwnerProductionId = this->OwnerProductionId;
		this->OwnerProductionId = 0;
		return true;
	}

	void Reset() noexcept
	{
		this->OwnerProductionId = 0;
		this->BoundNextSkillId = 0;
		this->Consumed = false;
	}

	template <typename T>
	bool Serialize(T& stream)
	{
		return stream
			.Process(this->OwnerProductionId)
			.Process(this->BoundNextSkillId)
			.Process(this->Consumed)
			.Success();
	}

	bool Load(ExStreamReader& stream, bool /*registerForChange*/ = false)
	{
		return this->Serialize(stream);
	}

	bool Save(ExStreamWriter& stream) const
	{
		return const_cast<SkillReadyTicket*>(this)->Serialize(stream);
	}
};

// Runtime state for one unit x one skill. Channel 0 is the SkillRuntime itself (it
// derives from SkillRuntimeChannel); channels 1..N live in ExtraChannels. Always
// address a channel through Ch(index) so channel 0 is never a special case.
struct SkillRuntime : SkillRuntimeChannel
{
	uint64_t SkillId = 0;   // stable FNV-1a of the canonical section name
	SkillTypeData* Data = nullptr; // cached, not serialized
	int Order = 0;          // order in the unit's Skills= list, for UI only
	bool AutoCastEnabled = false;
	std::vector<SkillRuntimeChannel> ExtraChannels{};
	int LastAvailability = -1; // cached UI availability, not serialized
	int LastCostAffordable = -1; // cached cost affordability, not serialized

	int InstanceCount() const
	{
		return 1 + static_cast<int>(this->ExtraChannels.size());
	}

	SkillRuntimeChannel& Ch(int index)
	{
		return index <= 0
			? static_cast<SkillRuntimeChannel&>(*this)
			: this->ExtraChannels[static_cast<size_t>(index - 1)];
	}

	const SkillRuntimeChannel& Ch(int index) const
	{
		return index <= 0
			? static_cast<const SkillRuntimeChannel&>(*this)
			: this->ExtraChannels[static_cast<size_t>(index - 1)];
	}

	template <typename T>
	bool Serialize(T& stream)
	{
		if (!SkillRuntimeChannel::Serialize(stream))
		{
			return false;
		}
		return stream
			.Process(this->SkillId)
			.Process(this->Order)
			.Process(this->AutoCastEnabled)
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
