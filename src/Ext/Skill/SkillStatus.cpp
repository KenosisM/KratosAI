#include <cstdint>
#include <chrono>
namespace SkillPerf
{
	uint64_t UIRenderTicks = 0;
	uint64_t SelectionScanUnits = 0;
	uint64_t StatusUpdateCalls = 0;
	uint64_t StatusUpdateTicks = 0;
	uint64_t PanelBuilds = 0;
	uint64_t StatusUpdateUs = 0;
	uint64_t UIUpdateUs = 0;
	uint64_t DrawUs = 0;
}
#include <GameClasses.h>
#include "SkillStatus.h"
#include <Ext/Skill/SkillUI.h>
#include <Ext/Skill/CommandUI.h>
#include <Ext/Common/PlacementManager.h>
#include <Ext/Common/CommonStatus.h>
#include <Ext/Common/CommandLinkNative.h>
#include <Utilities/GeneralUtils.h>
#include <Ext/Helper/Status.h>

#include <algorithm>
#include <cstring>
#include <cmath>
#include <iterator>
#include <unordered_set>
#include <unordered_map>
#include <climits>
namespace SkillUiReport
{
	std::unordered_set<DWORD> MoneyWatchers;
	std::unordered_set<DWORD> LimboTimerWatchers;
}

#include <Helpers/Enumerators.h>

#include <HouseClass.h>
#include <BuildingClass.h>
#include <BuildingTypeClass.h>
#include <InputManagerClass.h>
#include <AnimTypeClass.h>
#include <FileSystem.h>
#include <Surface.h>
#include <ConvertClass.h>
#include <Ext/Helper/CastEx.h>

#include <Extension/TechnoExt.h>
#include <Extension/TechnoTypeExt.h>
#include <Extension/HouseExt.h>

#include <Ext/EffectType/Effect/CounterData.h>
#include <Ext/EffectType/Effect/CounterEffect.h>
#include <Ext/EffectType/Effect/VectorEffect.h>
#include <Ext/EffectType/Effect/CommandLinkEffect.h>
#include <Ext/Helper/FLH.h>
#include <Ext/Helper/Gift.h>
#include <LocomotionClass.h>
#include <Ext/Helper/Physics.h>
#include <Ext/Helper/Scripts.h>
#include <Ext/Helper/Weapon.h>
#include <Ext/ObjectType/AttachEffect.h>
#include <Ext/ObjectType/AttachFire.h>
#include <Ext/BulletType/BulletStatus.h>
#include <Extension/BulletExt.h>

#include <Utilities/Debug.h>

namespace
{
	bool IsFacingAligned(const DirStruct& current, const DirStruct& desired, int tolerance = 0x100)
	{
		int diff = static_cast<short>(current.Raw - desired.Raw);
		if (diff < 0)
		{
			diff = -diff;
		}
		if (diff > 0x8000)
		{
			diff = 0x10000 - diff;
		}
		return diff <= tolerance;
	}
	bool ContainsName(const std::vector<std::string>& names, const std::string& value)
	{
		for (const auto& name : names)
		{
			if (_stricmp(name.c_str(), value.c_str()) == 0)
			{
				return true;
			}
		}
		return false;
	}
	bool ChannelHasTimerWork(int cooldown, int chargeCount, int rechargeTimer,
		const SkillTypeData* data)
	{
		if (cooldown > 0 || rechargeTimer > 0)
		{
			return true;
		}
		return data && data->MaxCharges > 0 && data->ChargeTime > 0
			&& chargeCount < data->MaxCharges;
	}

	bool RuntimeHasTimerWork(const SkillRuntime& runtime, const SkillTypeData* data)
	{
		for (int i = 0; i < runtime.InstanceCount(); ++i)
		{
			const SkillRuntimeChannel& ch = runtime.Ch(i);
			if (ChannelHasTimerWork(ch.Cooldown, ch.ChargeCount, ch.RechargeTimer, data))
			{
				return true;
			}
		}
		return false;
	}

	// A channel can fire when it is off cooldown and (for charged skills) holds a charge.
	bool ChannelReady(const SkillTypeData* data, const SkillRuntimeChannel& ch)
	{
		return ch.Cooldown <= 0 && !(data && data->MaxCharges > 0 && ch.ChargeCount <= 0);
	}

	static_assert(offsetof(BuildingTypeClass, MuzzleFlash) == 0x1588,
		"BuildingTypeClass::MuzzleFlash offset must match gamemd.exe (0x1588)");

	int GetChannelSlotHint(const SkillRuntime& runtime, int channelIndex, const TechnoClass* owner = nullptr)
	{
		SkillChannelSource src = runtime.Source;
		DWORD srcUnitId = runtime.SourceUnitId;
		int hint = runtime.SlotHint >= 0 ? runtime.SlotHint : 0;
		if (channelIndex > 0)
		{
			if (channelIndex < runtime.InstanceCount())
			{
				const SkillRuntimeChannel& ch = runtime.Ch(channelIndex);
				src = ch.Source;
				srcUnitId = ch.SourceUnitId;
				hint = ch.SlotHint >= 0 ? ch.SlotHint : channelIndex;
			}
			else
			{
				hint = channelIndex;
			}
		}

		if (owner && srcUnitId != 0 && src == SkillChannelSource::Occupant)
		{
			if (const BuildingClass* bld = abstract_cast<const BuildingClass*>(owner))
			{
				for (int i = 0; i < bld->Occupants.Count; ++i)
				{
					if (const InfantryClass* occ = bld->Occupants.Items[i];
						occ && occ->UniqueID == srcUnitId)
					{
						return i;
					}
				}
			}
		}
		else if (owner && srcUnitId != 0 && src == SkillChannelSource::Passenger)
		{
			int index = 0;
			for (const FootClass* p = owner->Passengers.FirstPassenger; p;
				p = abstract_cast<FootClass*>(p->NextObject), ++index)
			{
				if (p->UniqueID == srcUnitId)
				{
					return index;
				}
			}
		}
		return hint;
	}

	int& ChannelAutoCastTimerRef(SkillRuntime& runtime, int channelIndex)
	{
		return runtime.Ch(channelIndex).AutoCastTimer;
	}

	SkillChannelSource GetChannelSource(const SkillRuntime& runtime, int channelIndex)
	{
		return channelIndex < runtime.InstanceCount()
			? runtime.Ch(channelIndex).Source
			: SkillChannelSource::Base;
	}

	Point2D ConvertPixelOffsetToLepton(const Point2D& pixel)
	{
		Point2D result{ 0, 0 };
		if (TacticalClass* tactical = TacticalClass::Instance)
		{
			using PixelToLeptonFn = Point2D*(__thiscall*)(
				TacticalClass*, Point2D*, const Point2D*);
			reinterpret_cast<PixelToLeptonFn>(0x6D2070)(tactical, &result, &pixel);
		}
		return result;
	}

	int GetBuildingOccupyRangeBonusCells(const BuildingClass* building)
	{
		if (!building || !building->Type)
		{
			return 0;
		}
		const int w = building->Type->GetFoundationWidth();
		const int h = building->Type->GetFoundationHeight(false);
		return std::max(0, std::min(w, h) / 2);
	}

	constexpr int64_t FixedScale = 1000;
	int64_t Quantize(double value)
	{
		return static_cast<int64_t>(std::llround(value * static_cast<double>(FixedScale)));
	}

	uint64_t IntegerSqrt(uint64_t value)
	{
		if (value < 2)
		{
			return value;
		}
		uint64_t x = value;
		uint64_t y = (x + 1) / 2;
		while (y < x)
		{
			x = y;
			y = (x + value / x) / 2;
		}
		return x;
	}

	bool HasAny(const std::vector<std::string>& required, const std::vector<std::string>& owned)
	{
		for (const auto& name : required)
		{
			if (ContainsName(owned, name))
			{
				return true;
			}
		}
		return false;
	}

	bool AllPresent(const std::vector<std::string>& required, const std::vector<std::string>& owned)
	{
		for (const auto& name : required)
		{
			if (!ContainsName(owned, name))
			{
				return false;
			}
		}
		return true;
	}

	bool NonePresent(const std::vector<std::string>& required, const std::vector<std::string>& owned)
	{
		for (const auto& name : required)
		{
			if (ContainsName(owned, name))
			{
				return false;
			}
		}
		return true;
	}

	void SetupSkillFakeTarget(int index, int burst, BulletClass*& pBullet, AbstractClass*& pTarget)
	{
		(void)index;
		(void)burst;
		if (ObjectClass* pObj = abstract_cast<ObjectClass*>(pTarget))
		{
			if (BulletStatus* status = GetStatus<BulletExt, BulletStatus>(pBullet))
			{
				status->SetFakeTarget(pObj);
			}
		}
	}

	ObjectClass* MakeSkillFakeTarget(CoordStruct location, HouseClass* pOwner)
	{
		OverlayTypeClass* pOverlayType = OverlayTypeClass::Array.get()->GetItem(0);
		if (!pOverlayType)
		{
			return nullptr;
		}

		ObjectClass* pFakeTarget = pOverlayType->CreateObject(pOwner);
		if (!pFakeTarget)
		{
			return nullptr;
		}

		pFakeTarget->SetLocation(location);
		pFakeTarget->InLimbo = false;
		pFakeTarget->IsVisible = false;
		return pFakeTarget;
	}
}

void SkillStatus::EnsureBusinessInitialized()
{
	if (this->BusinessInitialized)
	{
		return;
	}
	// Do not latch the flag before the owning techno is bound: a later call
	// with pTechno set must still be able to build the base runtimes.
	if (!this->pTechno)
	{
		return;
	}
	this->BusinessInitialized = true;
	InitTechnoAmmoAndReload(this->pTechno);
	SkillUIManager::IndexLiveUnit(this->pTechno);
	this->RebuildRuntimes();
	if (this->pTechno && this->IsUiRelevantUnit())
	{
		SkillUIManager::RegisterGlobalUnit(this->pTechno);
	}
	if (this->pTechno && this->pTechno->Owner)
	{
		SkillUIManager::NotifyHouseInventoryChanged(this->pTechno->Owner);
	}
	this->RefreshComponentActivity();
}

#include <unordered_map>
#include <unordered_set>

namespace
{
	std::unordered_map<const TechnoClass*, SkillStatus*> g_SkillStatusByTechno{};
	std::unordered_map<const TechnoClass*, SkillStatus*> g_ActiveActionStatus{};

	bool TechnoHasTypeCommandSets(const TechnoClass* unit)
	{
		if (!unit || !unit->GetTechnoType())
		{
			return false;
		}
		TechnoTypeExt::TypeData* typeData =
			GetTypeData<TechnoTypeExt, TechnoTypeExt::TypeData>(unit->GetTechnoType());
		return typeData && !typeData->CommandSets.empty();
	}
}

SkillStatus* SkillStatus::From(const TechnoClass* unit)
{
	if (!unit)
	{
		return nullptr;
	}
	const auto it = g_SkillStatusByTechno.find(unit);
	return it != g_SkillStatusByTechno.end() ? it->second : nullptr;
}

int SkillStatus::TryGetSHPBodyFrame(TechnoClass* unit)
{
	if (!unit || g_ActiveActionStatus.empty())
	{
		return -1;
	}
	const auto it = g_ActiveActionStatus.find(unit);
	return it != g_ActiveActionStatus.end() ? it->second->GetSHPBodyFrame(unit) : -1;
}

int SkillStatus::TryGetInfantryActionFrame(InfantryClass* infantry)
{
	if (!infantry || g_ActiveActionStatus.empty())
	{
		return -1;
	}
	const auto it = g_ActiveActionStatus.find(infantry);
	return it != g_ActiveActionStatus.end() ? it->second->GetInfantryActionFrame(infantry) : -1;
}

bool SkillStatus::IsUiRelevantUnit() const
{
	return !this->Runtimes.empty()
		|| !this->GrantedCommandSets.empty()
		|| TechnoHasTypeCommandSets(const_cast<SkillStatus*>(this)->pTechno);
}

void SkillStatus::RefreshComponentActivity()
{
	const bool active = !this->Runtimes.empty()
		|| !this->GrantedCommandSets.empty()
		|| !this->FactoryDoors.empty()
		|| !this->FactoryPendingSpawns.empty()
		|| !this->FactoryRuntimes.empty()
		|| this->ActionActive
		|| this->ActionOneShot;
	if (active)
	{
		this->Activate();
	}
	else
	{
		this->Deactivate();
	}
}

void SkillStatus::Awake()
{
	this->InvalidateWorkCache();
	static bool counterSubscribed = false;
	if (!counterSubscribed)
	{
		counterSubscribed = true;
		CounterChange::Subscribe(&SkillStatus::OnCounterChanged);
	}
	if (this->pTechno)
	{
		g_SkillStatusByTechno[this->pTechno] = this;
	}
	this->LastLimbo = this->pTechno ? this->pTechno->InLimbo : false;
}

void SkillStatus::ProcessRuntimeRemaining(bool advanceAutoCastTimers)
{
	auto tickChannel = [&](uint64_t skillId, const SkillTypeData* data,
		bool multiInstanceNoMaxCharges, bool autoCastEnabled,
		int& cooldown, int& chargeCount, int& rechargeTimer, int& autoCastTimer)
	{
		if (cooldown > 0)
		{
			--cooldown;
			if (cooldown == 0)
			{
				this->ReportUiChange(skillId,
					multiInstanceNoMaxCharges
						? SkillUiChangeKind::ChargeGain
						: SkillUiChangeKind::CooldownExpire,
					1, 0, "remaining");
			}
		}

		if (data->MaxCharges > 0)
		{
			if (chargeCount >= data->MaxCharges)
			{
				rechargeTimer = 0;
			}
			else if (data->ChargeTime > 0)
			{
				if (rechargeTimer > 0)
				{
					--rechargeTimer;
				}
				if (rechargeTimer <= 0)
				{
					const int oldValue = chargeCount;
					++chargeCount;
					rechargeTimer = chargeCount < data->MaxCharges
						? data->ChargeTime : 0;
					this->ReportUiChange(skillId, SkillUiChangeKind::ChargeGain,
						oldValue, chargeCount, "remaining");
				}
			}
			else
			{
				rechargeTimer = 0;
			}
		}

		if (advanceAutoCastTimers)
		{
#ifdef _DEBUG
			if (cooldown > 0 || autoCastEnabled
				|| (data->MaxCharges > 0 && data->ChargeTime > 0
					&& chargeCount < data->MaxCharges))
			{
				++SkillPerf::StatusUpdateTicks;
			}
#endif
			if (autoCastEnabled && autoCastTimer > 0)
			{
				--autoCastTimer;
			}
		}
	};

	for (auto& [skillId, runtime] : this->Runtimes)
	{
		SkillTypeData* data = runtime.Data ? runtime.Data : SkillTypeRegistry::Get(skillId);
		if (!data)
		{
			continue;
		}
		const bool multiInstanceNoMaxCharges = !runtime.ExtraChannels.empty()
			&& data->MaxCharges <= 0 && !IsProductionSkill(data);

		tickChannel(skillId, data, multiInstanceNoMaxCharges, runtime.AutoCastEnabled,
			runtime.Cooldown, runtime.ChargeCount, runtime.RechargeTimer,
			runtime.AutoCastTimer);
		for (SkillRuntimeChannel& extra : runtime.ExtraChannels)
		{
			tickChannel(skillId, data, multiInstanceNoMaxCharges, runtime.AutoCastEnabled,
				extra.Cooldown, extra.ChargeCount, extra.RechargeTimer,
				extra.AutoCastTimer);
		}
	}
}

void SkillStatus::RefreshLimboTimerWatcher()
{
	if (!this->pTechno)
	{
		return;
	}
	bool wantWatch = false;
	if (this->pTechno->InLimbo)
	{
		for (const auto& [skillId, runtime] : this->Runtimes)
		{
			const SkillTypeData* data = runtime.Data
				? runtime.Data : SkillTypeRegistry::Get(skillId);
			if (RuntimeHasTimerWork(runtime, data))
			{
				wantWatch = true;
				break;
			}
		}
	}
	if (wantWatch != this->IsLimboWatched)
	{
		this->IsLimboWatched = wantWatch;
		if (wantWatch)
		{
			SkillUiReport::LimboTimerWatchers.insert(this->pTechno->UniqueID);
		}
		else
		{
			SkillUiReport::LimboTimerWatchers.erase(this->pTechno->UniqueID);
		}
	}
}

bool SkillStatus::HasPendingWork() const
{
	if (this->WorkCacheValid)
	{
		return this->WorkCache;
	}
	this->WorkCache = this->ScanPendingWork();
	this->WorkCacheValid = true;
	return this->WorkCache;
}

void SkillStatus::InvalidateWorkCache() const
{
	this->WorkCacheValid = false;
}

bool SkillStatus::ScanPendingWork() const
{
	TechnoClass* ownerTechno = const_cast<SkillStatus*>(this)->pTechno;
	if (this->ActionActive || this->ActionOneShot
		|| this->Pending.Active
		|| !this->CastQueue.empty() || this->AutoCastEnabledCount > 0
		|| (ownerTechno && ownerTechno->Target != nullptr && this->HasAnyOccupantSkillChannel()))
	{
		return true;
	}
	for (const auto& [skillId, runtime] : this->Runtimes)
	{
		const SkillTypeData* data = runtime.Data
			? runtime.Data : SkillTypeRegistry::Get(skillId);
		if (RuntimeHasTimerWork(runtime, data))
		{
			return true;
		}
	}
	for (const auto& [skillId, prod] : this->Productions)
	{
		if (prod.ProducingActive
			|| prod.State == SkillProductionState::OnHoldNoFunds
			|| prod.PendingPlace)
		{
			return true;
		}
	}
	for (const auto& [queueName, queue] : this->ProductionQueues)
	{
		if (!queue.empty() && !this->IsProductionQueueHeld(queueName))
		{
			return true;
		}
	}
	return false;
}

void SkillStatus::OnUnInit()
{
	if (this->_extData && this->pTechno)
	{
		g_ActiveActionStatus.erase(this->pTechno);
		auto it = g_SkillStatusByTechno.find(this->pTechno);
		if (it != g_SkillStatusByTechno.end() && it->second == this)
		{
			g_SkillStatusByTechno.erase(it);
		}
	}
	// Object removal is owned by SkillUIManager::OnObjectUnInit, the single
	// object-lifecycle entry. RemoveUnit is idempotent for late notifications.
	TechnoScript::OnUnInit();
}

void SkillStatus::OnUpdate()
{
	this->EnsureBusinessInitialized();
	if (this->MembersDirty)
	{
		this->ReconcileContainerMembers();
	}
#ifdef _DEBUG
	++SkillPerf::StatusUpdateCalls;
#endif

	// Units without any granted skill have no cooldown, charge, production,
	// pending cast, or UI report to tick. Skip the entire frame body.
	if (!this->HasAnySkill())
	{
		return;
	}

	if (this->pTechno)
	{
		const bool limbo = this->pTechno->InLimbo;
		if (limbo != this->LastLimbo)
		{
			const bool oldLimbo = this->LastLimbo;
			this->LastLimbo = limbo;
			SkillUIManager::EnqueueSkillUiEvent(
				SkillUiEventType::UnitLimboChanged, this->pTechno,
				nullptr, nullptr, oldLimbo ? 1 : 0, limbo ? 1 : 0);
			SkillUIManager::NotifySelectionChanged();
		}
	}
	if (this->pTechno && this->Reported)
	{
		const int ammo = this->pTechno->Ammo;
		if (this->LastKnownAmmo == -2)
		{
			this->LastKnownAmmo = ammo;
		}
		else if (this->LastKnownAmmo != ammo)
		{
			const int oldAmmo = this->LastKnownAmmo;
			this->LastKnownAmmo = ammo;
			SkillStatus::OnAmmoChanged(this->pTechno, oldAmmo, ammo);
		}
	}
#ifdef _DEBUG
	const auto perfStart = std::chrono::steady_clock::now();
	auto perfFinish = [&]()
	{
		SkillPerf::StatusUpdateUs += static_cast<uint64_t>(
			std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - perfStart).count());
	};
#else
	auto perfFinish = []() {};
#endif
	if (this->pTechno && this->pTechno->InLimbo)
	{
		this->RefreshLimboTimerWatcher();
		perfFinish();
		return;
	}
	this->UpdateFactoryRuntime();

	if (!this->HasPendingWork())
	{
		if (this->IsLimboWatched)
		{
			this->RefreshLimboTimerWatcher();
		}
		perfFinish();
		return;
	}
	this->InvalidateWorkCache();
	this->HoldInfantryFacing();
	this->ProcessRuntimeRemaining(true);
	if (this->ActionActive)
	{
		++this->ActionElapsed;
	}

	if (this->Pending.Active && this->IsChanneling(this->Pending.SkillId))
	{
		this->LockChannel();
	}

	if (this->ActionOneShot)
	{
		if (--this->ActionOneShotTimer <= 0)
		{
			this->StopActionAnim();
		}
	}

	ProcessNext();
	UpdateProductions();
	ProcessPendingCast();
	ProcessAutoCast();
	this->RefreshLimboTimerWatcher();

	perfFinish();
}

SkillRuntime SkillStatus::MakeRuntime(const SkillTypeData* data, int order) const
{
	SkillRuntime runtime{};
	if (!data)
	{
		return runtime;
	}
	runtime.SkillId = data->Id;
	runtime.Data = const_cast<SkillTypeData*>(data);
	runtime.Order = order;
	runtime.Cooldown = std::max(0, data->InitialCooldown);
	TechnoClass* techno = const_cast<SkillStatus*>(this)->pTechno;
	const bool aiAutoCast = data->AutoCastForAI
		&& techno && techno->Owner
		&& !techno->Owner->IsControlledByHuman();
	runtime.AutoCastEnabled = aiAutoCast
		|| (data->AutoCast && data->AutoCastDefaultEnabled);
	if (runtime.AutoCastEnabled && techno && data->AutoCastInterval > 1)
	{
		runtime.AutoCastTimer = static_cast<int>(
			techno->UniqueID % static_cast<DWORD>(data->AutoCastInterval));
	}
	if (data->MaxCharges > 0)
	{
		runtime.ChargeCount = std::clamp(data->InitialCharges, 0, data->MaxCharges);
		runtime.RechargeTimer = runtime.ChargeCount < data->MaxCharges
			? data->ChargeTime : 0;
	}
	return runtime;
}

SkillRuntime* SkillStatus::EnsureRuntime(const SkillTypeData* data)
{
	if (!data)
	{
		return nullptr;
	}
	auto it = this->Runtimes.find(data->Id);
	if (it != this->Runtimes.end())
	{
		return &it->second;
	}
	auto inserted = this->Runtimes.emplace(
		data->Id, this->MakeRuntime(data, static_cast<int>(this->Runtimes.size())));
	if (inserted.second && inserted.first->second.AutoCastEnabled)
	{
		++this->AutoCastEnabledCount;
	}
	return &inserted.first->second;
}

SkillRuntimeChannel SkillStatus::MakeExtraChannel(const SkillTypeData* data,
	SkillChannelSource source, DWORD sourceUnitId,
	const std::string& sourceEffectId, int slotHint, int staggerIndex) const
{
	SkillRuntimeChannel channel{};
	channel.Source = source;
	channel.SourceUnitId = sourceUnitId;
	channel.SourceEffectId = sourceEffectId;
	channel.SlotHint = slotHint;
	if (!data)
	{
		return channel;
	}
	channel.Cooldown = std::max(0, data->InitialCooldown);
	TechnoClass* techno = const_cast<SkillStatus*>(this)->pTechno;
	if (data->AutoCastInterval > 1)
	{
		const DWORD baseSeed = sourceUnitId != 0
			? sourceUnitId
			: (techno ? techno->UniqueID : 0u);
		channel.AutoCastTimer = static_cast<int>(
			(baseSeed + static_cast<DWORD>(std::max(0, staggerIndex)) * 5u)
			% static_cast<DWORD>(data->AutoCastInterval));
	}
	if (data->MaxCharges > 0)
	{
		channel.ChargeCount = std::clamp(data->InitialCharges, 0, data->MaxCharges);
		channel.RechargeTimer = channel.ChargeCount < data->MaxCharges
			? data->ChargeTime : 0;
	}
	return channel;
}

int SkillStatus::GetEffectiveMaxCharges(const SkillTypeData* data,
	const SkillRuntime& runtime) const
{
	if (!data || IsProductionSkill(data))
	{
		return data ? std::max(0, data->MaxCharges) : 0;
	}
	const int instances = runtime.InstanceCount();
	if (data->MaxCharges > 0)
	{
		return instances * data->MaxCharges;
	}
	return instances > 1 ? instances : 0;
}

int SkillStatus::GetEffectiveChargeCount(const SkillTypeData* data,
	const SkillRuntime& runtime) const
{
	if (!data)
	{
		return 0;
	}
	if (data->MaxCharges > 0)
	{
		int total = std::max(0, runtime.ChargeCount);
		for (const SkillRuntimeChannel& extra : runtime.ExtraChannels)
		{
			total += std::max(0, extra.ChargeCount);
		}
		return total;
	}
	if (!runtime.ExtraChannels.empty() && !IsProductionSkill(data))
	{
		int ready = runtime.Cooldown <= 0 ? 1 : 0;
		for (const SkillRuntimeChannel& extra : runtime.ExtraChannels)
		{
			if (extra.Cooldown <= 0)
			{
				++ready;
			}
		}
		return ready;
	}
	return runtime.ChargeCount;
}

void SkillStatus::GetEffectiveClockState(const SkillTypeData* data,
	const SkillRuntime& runtime, int& outBlockingCooldown,
	int& outRechargeRemain, int& outRechargeDuration) const
{
	outBlockingCooldown = 0;
	outRechargeRemain = 0;
	outRechargeDuration = 0;
	if (!data || IsProductionSkill(data))
	{
		outBlockingCooldown = runtime.Cooldown;
		return;
	}

	if (data->MaxCharges > 0)
	{
		outRechargeDuration = std::max(1, data->ChargeTime);
		int soonestRecharge = 0;
		auto inspectChargeChannel = [&](int cooldown, int charges, int recharge)
		{
			if (charges < data->MaxCharges && recharge > 0)
			{
				soonestRecharge = (soonestRecharge <= 0)
					? recharge : std::min(soonestRecharge, recharge);
			}
			(void)cooldown;
		};
		inspectChargeChannel(runtime.Cooldown, runtime.ChargeCount, runtime.RechargeTimer);
		for (const SkillRuntimeChannel& extra : runtime.ExtraChannels)
		{
			inspectChargeChannel(extra.Cooldown, extra.ChargeCount, extra.RechargeTimer);
		}
		outRechargeRemain = soonestRecharge;

		if (this->FindReadyChannelIndex(data, runtime) < 0)
		{
			int minBlock = 0;
			auto inspectBlock = [&](int cooldown, int charges)
			{
				if (charges > 0 && cooldown > 0)
				{
					minBlock = (minBlock <= 0) ? cooldown : std::min(minBlock, cooldown);
				}
			};
			inspectBlock(runtime.Cooldown, runtime.ChargeCount);
			for (const SkillRuntimeChannel& extra : runtime.ExtraChannels)
			{
				inspectBlock(extra.Cooldown, extra.ChargeCount);
			}
			outBlockingCooldown = minBlock;
		}
		return;
	}

	if (!runtime.ExtraChannels.empty())
	{
		outRechargeDuration = std::max(1, data->Cooldown);
		int soonestCooldown = 0;
		if (runtime.Cooldown > 0)
		{
			soonestCooldown = runtime.Cooldown;
		}
		for (const SkillRuntimeChannel& extra : runtime.ExtraChannels)
		{
			if (extra.Cooldown > 0)
			{
				soonestCooldown = (soonestCooldown <= 0)
					? extra.Cooldown : std::min(soonestCooldown, extra.Cooldown);
			}
		}
		outRechargeRemain = soonestCooldown;
		outBlockingCooldown = 0;
		return;
	}

	outBlockingCooldown = runtime.Cooldown;
}

int SkillStatus::FindReadyChannelIndex(const SkillTypeData* data,
	const SkillRuntime& runtime) const
{
	if (!data)
	{
		return -1;
	}
	for (int i = 0; i < runtime.InstanceCount(); ++i)
	{
		if (ChannelReady(data, runtime.Ch(i)))
		{
			return i;
		}
	}
	return -1;
}

int SkillStatus::ReservedCharges(uint64_t skillId) const
{
	int count = 0;
	for (const QueuedCast& queued : this->CastQueue)
	{
		if (queued.SkillId == skillId)
		{
			count += std::max(1, queued.Remaining);
		}
	}
	return count;
}

int SkillStatus::GetQueuedCastCount(uint64_t skillId) const
{
	int count = 0;
	for (const QueuedCast& queued : this->CastQueue)
	{
		if (skillId == 0 || queued.SkillId == skillId)
		{
			count += std::max(1, queued.Remaining);
		}
	}
	return count;
}

int SkillStatus::GetQueueCapacity(const SkillTypeData* data) const
{
	if (!data)
	{
		return 0;
	}
	return std::max(0, General::Data()->QueueLimit);
}

bool SkillStatus::CanEnqueueCast(const SkillTypeData* data)
{
	if (!data || !data->Queueable || !this->pTechno
		|| !this->pTechno->IsAlive || this->pTechno->InLimbo
		|| IsProductionSkill(data) || !this->HasSkill(data->Id))
	{
		return false;
	}
	const int capacity = this->GetQueueCapacity(data);
	if (capacity <= 0)
	{
		return false;
	}
	this->EnsureRuntime(data);
	if (!this->CanCast(data->Id))
	{
		return false;
	}
	const bool hasSpace = this->GetQueuedCastCount() < capacity;
	const bool canReplace = std::any_of(this->CastQueue.begin(), this->CastQueue.end(),
		[&](const QueuedCast& queued) { return queued.SkillId == data->Id; });
	return hasSpace || canReplace;
}

bool SkillStatus::EnqueueCast(uint64_t skillId, uint8_t kind, CellStruct cell,
	TargetClass target, bool autoCast, CastQueueSource source)
{
	const SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!data || !data->Queueable || !this->pTechno)
	{
		return false;
	}
	if (!this->CanEnqueueCast(data))
	{
		return false;
	}
	const int capacity = this->GetQueueCapacity(data);
	if (capacity <= 0)
	{
		return false;
	}
	this->EnsureRuntime(data);
	QueuedCast queued{};
	queued.SkillId = skillId;
	queued.Kind = kind;
	queued.Cell = cell;
	queued.Target = target;
	queued.AutoCast = autoCast;
	queued.Source = source;
	queued.TargetMode = data->NextTarget;
	queued.Delay = 0;
	queued.Remaining = 1;

	const bool hasSpace = this->GetQueuedCastCount() < capacity;
	if (hasSpace)
	{
		this->CastQueue.push_back(queued);
		this->CastQueueCursors[data->Id] = 0;
		this->InvalidateWorkCache();
		return true;
	}

	std::vector<size_t> matching{};
	for (size_t i = 0; i < this->CastQueue.size(); ++i)
	{
		if (this->CastQueue[i].SkillId == data->Id)
		{
			matching.push_back(i);
		}
	}
	if (matching.empty())
	{
		return false;
	}

	int& cursor = this->CastQueueCursors[data->Id];
	const size_t slot = matching[static_cast<size_t>(cursor) % matching.size()];
	this->CastQueue[slot] = queued;
	cursor = static_cast<int>((static_cast<size_t>(cursor) + 1) % matching.size());
	this->InvalidateWorkCache();
	return true;
}

void SkillStatus::QueueNext(const SkillTypeData* data, uint8_t targetKind,
	CellStruct cell, TargetClass target)
{
	if (!data || data->NextSkill.empty() || !this->pTechno)
	{
		return;
	}

	const uint64_t nextId = data->GetNextSkillId();
	SkillTypeData* next = SkillTypeRegistry::Get(nextId);
	if (!next)
	{
		return;
	}

	const int limit = General::Data()->QueueLimit;
	const int available = limit - this->GetQueuedCastCount();
	if (available <= 0)
	{
		return;
	}

	QueuedCast queued{};
	queued.SkillId = nextId;
	queued.Kind = targetKind;
	queued.Cell = cell;
	queued.Target = target;
	queued.AutoCast = true;
	queued.Source = CastQueueSource::Next;
	queued.TargetMode = data->NextTarget;
	queued.Delay = std::max(0, data->NextDelay);
	queued.Remaining = std::min(std::max(1, data->NextCount), available);
	this->CastQueue.push_back(queued);
	this->InvalidateWorkCache();
}

void SkillStatus::ProcessNext()
{
	if (this->CastQueue.empty() || this->Pending.Active)
	{
		return;
	}

	QueuedCast& front = this->CastQueue.front();
	if (front.Delay > 0)
	{
		--front.Delay;
		return;
	}

	SkillTypeData* next = SkillTypeRegistry::Get(front.SkillId);
	if (!next || !this->pTechno)
	{
		this->CastQueue.pop_front();
		return;
	}

	if (front.Kind == 2)
	{
		ObjectClass* target = front.Target.As_Object();
		if (!target || !target->IsAlive || target->InLimbo)
		{
			this->ClearEngineTarget(true);
			this->CastQueue.pop_front();
			return;
		}
	}

	this->EnsureRuntime(next);

	if (IsProductionSkill(next))
	{
		const uint64_t skillId = front.SkillId;
		this->CastQueue.pop_front();
		if (!this->HasProductionOrder(skillId) && this->GetProductionReadyCount(skillId) == 0)
		{
			this->StartProduction(skillId);
		}
		return;
	}

	if (!this->CanCast(front.SkillId))
	{
		if (next->MaxCharges > 0)
		{
			auto runtime = this->Runtimes.find(front.SkillId);
			if (runtime != this->Runtimes.end() && runtime->second.ChargeCount <= 0)
			{
				this->CastQueue.clear();
				this->InvalidateWorkCache();
			}
		}
		return;
	}

	QueuedCast queued = front;
	const uint64_t admissionBefore = this->CastAdmissionSerial;
	bool admitted = false;

	if (next->Type == SkillType::Self)
	{
		this->RequestCast(queued.SkillId, 0,
			CellClass::Coord2Cell(this->pTechno->GetCoords()),
			TargetClass(this->pTechno), queued.AutoCast);
	}

	else if (next->Type == SkillType::Target)
	{
		if (queued.TargetMode == SkillNextTarget::Self)
		{
			this->RequestCast(queued.SkillId, 2,
				CellClass::Coord2Cell(this->pTechno->GetCoords()),
				TargetClass(this->pTechno), queued.AutoCast);
		}
		else if (queued.TargetMode == SkillNextTarget::Retarget && queued.Source == CastQueueSource::Next)
		{
			SkillRuntime* nextRuntime = this->GetRuntime(queued.SkillId);
			if (nextRuntime && nextRuntime->AutoCastEnabled)
			{
				nextRuntime->AutoCastTimer = 0;
				admitted = true;
			}
			else
			{
				// Simulation pops deterministically on all peers; local UI opens
				// targeting only as a view side-effect on the owning client.
				admitted = true;
				if (this->pTechno->IsOwnedByCurrentPlayer)
				{
					std::vector<TechnoClass*> casters{ this->pTechno };
					SkillUIManager::RequestPlayerTargeting(
						queued.SkillId, next->AllowGround ? 3 : 2, casters);
				}
			}
		}
		else if (queued.Kind != 0)
		{
			this->RequestCast(queued.SkillId, queued.Kind, queued.Cell, queued.Target, queued.AutoCast);
		}
	}

	if (this->CastAdmissionSerial != admissionBefore || this->Pending.Active)
	{
		admitted = true;
	}
	if (admitted)
	{
		this->CastQueue.erase(this->CastQueue.begin());
		if (queued.Remaining > 1)
		{
			QueuedCast remaining = queued;
			--remaining.Remaining;
			this->CastQueue.push_front(remaining);
		}
	}
	else
	{
		this->CastQueue.clear();
		this->InvalidateWorkCache();
	}
}

void SkillStatus::ProcessAutoCast()
{
	if (!this->pTechno)
	{
		return;
	}

	BuildingClass* const asBuilding = abstract_cast<BuildingClass*>(this->pTechno);
	const bool hasManualBuildingAttack = asBuilding
		&& asBuilding->Occupants.Count > 0
		&& asBuilding->Target != nullptr
		&& asBuilding->CurrentMission == Mission::Attack
		&& this->HasAnyOccupantSkillChannel();
	if (this->AutoCastEnabledCount <= 0 && !hasManualBuildingAttack)
	{
		return;
	}

	const CoordStruct myPos = asBuilding
		? asBuilding->GetCenterCoords() : this->pTechno->GetCoords();
	const CellStruct myCell = CellClass::Coord2Cell(myPos);
	TechnoClass* const focusedTarget = abstract_cast<TechnoClass*>(this->pTechno->Target);

	std::vector<uint64_t> autoCastSkillIds{};
	autoCastSkillIds.reserve(this->Runtimes.size());
	for (const auto& entry : this->Runtimes)
	{
		autoCastSkillIds.push_back(entry.first);
	}

	// Casting can synchronously grant/revoke skills (AE SkillEffect) and rebuild
	// ExtraChannels, so iterate a snapshot and re-validate after every cast.
	for (const uint64_t skillId : autoCastSkillIds)
	{
		auto runtimeIt = this->Runtimes.find(skillId);
		if (runtimeIt == this->Runtimes.end())
		{
			continue;
		}
		SkillRuntime& runtime = runtimeIt->second;
		SkillTypeData* data = runtime.Data
			? runtime.Data : SkillTypeRegistry::Get(skillId);
		if (!data)
		{
			continue;
		}
		const bool runtimeHasOccupantChannel = asBuilding && (
			runtime.Source == SkillChannelSource::Occupant
			|| std::any_of(runtime.ExtraChannels.begin(), runtime.ExtraChannels.end(),
				[](const SkillRuntimeChannel& ch) { return ch.Source == SkillChannelSource::Occupant; }));
		if (!runtime.AutoCastEnabled && !(hasManualBuildingAttack && runtimeHasOccupantChannel))
		{
			continue;
		}

		if (IsProductionSkill(data))
		{
			if (this->Pending.Active)
			{
				continue;
			}
			if (runtime.AutoCastTimer <= 0)
			{
				runtime.AutoCastTimer = std::max(1, data->AutoCastInterval);
				if (!this->HasProductionOrder(skillId)
					&& this->GetProductionOrderCount(skillId) == 0
					&& this->GetProductionReadyCount(skillId) == 0
					&& !this->IsProductionQueueBusy(data->QueueName)
					&& !this->IsProductionQueueHeld(data->QueueName))
				{
					this->AddProductionOrder(skillId, false);
				}
			}
			continue;
		}

		const bool isInstantNonBlocking =
			data->Windup.Duration <= 0
			&& !data->Channel.Infinite && data->Channel.Duration <= 0
			&& data->Cast.Duration <= 0
			&& (data->Type == SkillType::Self
				|| (asBuilding && !this->pTechno->HasTurret())
				|| data->GetAimSettings().Weapon.OmniFire);

		const int channelCount = runtime.InstanceCount();
		if (this->Pending.Active && (!isInstantNonBlocking || channelCount <= 1))
		{
			if (!asBuilding || !isInstantNonBlocking)
			{
				continue;
			}
		}

		const SkillAvailability availability = this->EvaluateAvailabilityRaw(data);
		if (availability != SkillAvailability::Available
			|| !this->CheckPreconditions(data))
		{
			continue;
		}

		for (int chIdx = 0; chIdx < runtime.InstanceCount(); ++chIdx)
		{
			const bool isOccupantChannel = asBuilding
				&& GetChannelSource(runtime, chIdx) == SkillChannelSource::Occupant;
			const bool manualAttackForChannel = hasManualBuildingAttack && isOccupantChannel;
			if (!runtime.AutoCastEnabled && !manualAttackForChannel)
			{
				continue;
			}

			const int chCooldown = runtime.Ch(chIdx).Cooldown;
			int& chTimer = runtime.Ch(chIdx).AutoCastTimer;
			const int chCharges = runtime.Ch(chIdx).ChargeCount;

			if (!manualAttackForChannel)
			{
				if (chTimer > 0)
				{
					continue;
				}
				chTimer = std::max(1, data->AutoCastInterval);
			}

			if (chCooldown > 0 || (data->MaxCharges > 0 && chCharges <= 0)
				|| !this->CanPay(data))
			{
				continue;
			}

			if (this->Pending.Active && !isInstantNonBlocking)
			{
				return;
			}

			// Direct manual attack command on garrisoned building (`MISSION_ATTACK` + `TarCom`):
			// supports enemy units, Ctrl force-fire on allies/neutrals/trees, and Ctrl ground cells!
			if (manualAttackForChannel && data->Type == SkillType::Target
				&& CanOccupantSkillEngageTarget(asBuilding, data, asBuilding->Target, true, true))
			{
				AbstractClass* manualTarget = asBuilding->Target;
				const CoordStruct manualCoords = manualTarget->GetCoords();
				const CellStruct manualCell = CellClass::Coord2Cell(manualCoords);
				const uint8_t manualKind = abstract_cast<ObjectClass*>(manualTarget) ? 2 : 1;
				{
					SkillCastContextScope castScope(this->Ctx, SkillCastContext{
						chIdx, GetChannelSlotHint(runtime, chIdx, this->pTechno), true });
					this->ExecuteCast(skillId, manualKind, manualCell, TargetClass(manualTarget), true);
				}
				if (this->GetRuntime(skillId) != &runtime)
				{
					break;
				}
				if (chIdx < runtime.InstanceCount())
				{
					ChannelAutoCastTimerRef(runtime, chIdx) = std::max(1, data->AutoCastInterval);
				}
				if (this->Pending.Active && !isInstantNonBlocking)
				{
					return;
				}
				continue;
			}
			if (!runtime.AutoCastEnabled)
			{
				continue;
			}

			if (data->Type == SkillType::Self)
			{
				{
					SkillCastContextScope castScope(this->Ctx, SkillCastContext{
						chIdx, GetChannelSlotHint(runtime, chIdx, this->pTechno), false });
					this->ExecuteCast(skillId, 0, myCell, TargetClass(), true);
				}
				if (this->GetRuntime(skillId) != &runtime)
				{
					break;
				}
				if (this->Pending.Active && !isInstantNonBlocking)
				{
					return;
				}
				continue;
			}

			if (!data->HasBuildingEffect() && !data->AllowAir && !data->AllowGroundTarget)
			{
				break;
			}

			if (data->GlobalRange)
			{
				break;
			}

			const bool aiAutoCast = data->AutoCastForAI
				&& this->pTechno && this->pTechno->Owner
				&& !this->pTechno->Owner->IsControlledByHuman();
			int range = aiAutoCast ? data->Range
				: (data->AutoCastRange != 0 ? data->AutoCastRange : data->Range);
			if (range == 0)
			{
				break;
			}
			if (range > 0 && asBuilding
				&& GetChannelSource(runtime, chIdx) == SkillChannelSource::Occupant)
			{
				range += GetBuildingOccupyRangeBonusCells(asBuilding);
			}

			TechnoClass* bestTarget = nullptr;
			long long bestDistance = 0;
			const bool unlimitedRange = range < 0;
			const long long maxRange = static_cast<long long>(range) * 256;
			const long long minRange = static_cast<long long>(data->MinRange) * 256;
			const bool autoCastMarks = data->AutoCastTargetFilter.HasMarks();
			const bool targetMarks = data->Type == SkillType::Target
				&& data->TargetFilter.HasMarks();
			const bool shareMarks = autoCastMarks && targetMarks;
			std::vector<std::string> marksBuffer{};
			auto considerTarget = [&](TechnoClass* target)
			{
				if (!target || target == this->pTechno || !target->IsAlive || target->InLimbo)
				{
					return;
				}

				if (data->HasBuildingEffect())
				{
					if (!abstract_cast<BuildingClass*>(target))
					{
						return;
					}
				}
				else
				{
					const bool airborne = target->IsInAir();
					if ((airborne && !data->AllowAir) || (!airborne && !data->AllowGroundTarget))
					{
						return;
					}
				}

				if (!data->AutoCastTargetFilter.CanAffectHouse(this->pTechno->Owner, target->Owner)
					|| !data->AutoCastTargetFilter.CanAffectType(target))
				{
					return;
				}
				const CoordStruct targetPos = target->GetCoords();
				const long long dx = static_cast<long long>(targetPos.X) - myPos.X;
				const long long dy = static_cast<long long>(targetPos.Y) - myPos.Y;
				const long long distance = dx * dx + dy * dy;
				if (!unlimitedRange && distance > maxRange * maxRange)
				{
					return;
				}
				if (data->MinRange > 0 && distance < minRange * minRange)
				{
					return;
				}
				if (bestTarget && distance >= bestDistance)
				{
					return;
				}
				if (autoCastMarks)
				{
					marksBuffer.clear();
					if (AttachEffect* targetAE = GetAEManager<TechnoExt>(target))
					{
						targetAE->GetMarks(marksBuffer);
					}
					if (!data->AutoCastTargetFilter.OnMark(marksBuffer))
					{
						return;
					}
				}
				if (data->Type == SkillType::Target
					&& !this->IsValidTargetWithMarks(skillId, target,
						shareMarks ? &marksBuffer : nullptr))
				{
					return;
				}

				if (!bestTarget || distance < bestDistance)
				{
					bestTarget = target;
					bestDistance = distance;
				}
			};

			if (focusedTarget)
			{
				considerTarget(focusedTarget);
			}

			if (!bestTarget)
			{
				if (unlimitedRange)
				{
					if (TechnoClass::Array)
					{
						for (int i = 0; i < TechnoClass::Array->Count; ++i)
						{
							considerTarget(TechnoClass::Array->GetItem(i));
						}
					}
				}
				else
				{
					for (CellSpreadEnumerator it(static_cast<size_t>(range)); it; ++it)
					{
						CellStruct cell = myCell;
						cell.X = static_cast<short>(myCell.X + (*it).X);
						cell.Y = static_cast<short>(myCell.Y + (*it).Y);
						CellClass* pCell = MapClass::Instance->TryGetCellAt(cell);
						if (!pCell)
						{
							continue;
						}

						for (ObjectClass* object = pCell->FirstObject; object; object = object->NextObject)
						{
							considerTarget(abstract_cast<TechnoClass*>(object));
						}
					}
				}
			}

			if (bestTarget)
			{
				const CellStruct targetCell = CellClass::Coord2Cell(bestTarget->GetCoords());
				{
					SkillCastContextScope castScope(this->Ctx, SkillCastContext{
						chIdx, GetChannelSlotHint(runtime, chIdx, this->pTechno), false });
					if (isInstantNonBlocking && (channelCount > 1 || asBuilding))
					{
						this->ExecuteCast(skillId, 2, targetCell, TargetClass(bestTarget), true);
					}
					else
					{
						this->RequestCast(skillId, 2, targetCell, TargetClass(bestTarget), true);
					}
				}
				if (this->GetRuntime(skillId) != &runtime)
				{
					break;
				}
				if (this->Pending.Active && !isInstantNonBlocking)
				{
					return;
				}
			}
		}
	}
}
void SkillStatus::OnPut(CoordStruct* pCoords, DirType faceDir)
{
	const bool wasLimbo = this->LastLimbo;
	this->EnsureBusinessInitialized();
	if (this->pTechno)
	{
		this->LastLimbo = false;
		this->RefreshLimboTimerWatcher();
		SkillUIManager::IndexLiveUnit(this->pTechno);
		if (this->IsUiRelevantUnit())
		{
			SkillUIManager::RegisterGlobalUnit(this->pTechno);
			SkillUIManager::EnqueueSkillUiEvent(
				SkillUiEventType::UnitLimboChanged, this->pTechno,
				nullptr, nullptr, wasLimbo ? 1 : 0, 0);
		}
	}
	TechnoScript::OnPut(pCoords, faceDir);
}

void SkillStatus::OnRemove()
{
	if (this->pTechno)
	{
		SkillUiReport::MoneyWatchers.erase(this->pTechno->UniqueID);
		const bool wasLimbo = this->LastLimbo;
		this->LastLimbo = true;
		this->RefreshLimboTimerWatcher();
		if (this->IsUiRelevantUnit())
		{
			SkillUIManager::EnqueueSkillUiEvent(
				SkillUiEventType::UnitLimboChanged, this->pTechno,
				nullptr, nullptr, wasLimbo ? 1 : 0, 1);
		}
	}
	TechnoScript::OnRemove();
}

namespace
{
	bool IsLiveAnim(AnimClass* pAnim)
	{
		if (!pAnim || !AnimClass::Array)
		{
			return false;
		}
		for (int i = 0; i < AnimClass::Array->Count; ++i)
		{
			if (AnimClass::Array->Items[i] == pAnim)
			{
				return true;
			}
		}
		return false;
	}

	CellClass* ResolveFactoryRallyCell(BuildingClass* factory)
	{
		if (!factory)
		{
			return nullptr;
		}
		AbstractClass* focus = factory->Focus;
		CellClass* rallyCell = abstract_cast<CellClass*>(focus);
		if (!rallyCell && focus)
		{
			rallyCell = MapClass::Instance->TryGetCellAt(focus->GetCoords());
		}
		return rallyCell;
	}

	void ApplyFactoryAnimOwner(AnimClass* pAnim, BuildingClass* factory, CellClass* pCell)
	{
		if (!pAnim || !factory)
		{
			return;
		}
		pAnim->SetOwnerObject(factory);
		if (factory->Owner)
		{
			const int colorIndex = std::clamp(factory->Owner->ColorSchemeIndex, 0, 15);
			ColorScheme* scheme = ColorScheme::Array->Items[colorIndex];
			if (scheme && scheme->LightConvert)
			{
				pAnim->LightConvert = scheme->LightConvert;
				pAnim->LightConvertIndex = colorIndex;
			}
		}
		if (pCell)
		{
			pAnim->TintColor = std::clamp(
				static_cast<int>(pCell->Intensity_Normal), 0, 2000);
		}
	}

	void CreateCellAnim(BuildingClass* factory, CellClass* pCell,
		const std::string& animName)
	{
		if (!pCell || animName.empty())
		{
			return;
		}
		AnimTypeClass* animType = AnimTypeClass::Find(animName.c_str());
		if (!animType)
		{
			return;
		}
		AnimClass* pAnim = GameCreate<AnimClass>(animType,
			pCell->GetCoordsWithBridge(), 0, 1, 0x600, 0);
		ApplyFactoryAnimOwner(pAnim, factory, pCell);
	}

	void CreateRallyPointAnim(BuildingClass* factory, CellClass* rallyCell,
		const std::string& animName)
	{
		CreateCellAnim(factory, rallyCell, animName);
	}

	AnimClass* CreateFactoryDoorAnim(BuildingClass* factory, const FactoryAnimData& animData)
	{
		if (!factory || !animData.IsValid())
		{
			return nullptr;
		}
		const std::string& animName = (!factory->IsGreenHP() && !animData.AnimDamaged.empty())
			? animData.AnimDamaged : animData.Anim;
		AnimTypeClass* animType = AnimTypeClass::Find(animName.c_str());
		if (!animType)
		{
			return nullptr;
		}
		AnimClass* pAnim = GameCreate<AnimClass>(animType,
			factory->GetRenderCoords(), 0, 1, 0x600, animData.ZAdjust);
		if (pAnim)
		{
			pAnim->IsBuildingAnim = true;
			pAnim->ZAdjust = animData.ZAdjust;
			pAnim->YSortAdjust = animData.YSort;
			ApplyFactoryAnimOwner(pAnim, factory, factory->GetCell());
		}
		return pAnim;
	}

	void StopFactoryDoorAnims(SkillStatus::FactoryDoorRuntime& runtime)
	{
		if (IsLiveAnim(runtime.UnderAnim))
		{
			runtime.UnderAnim->UnInit();
		}
		runtime.UnderAnim = nullptr;
		if (IsLiveAnim(runtime.OverAnim))
		{
			runtime.OverAnim->UnInit();
		}
		runtime.OverAnim = nullptr;
	}


	TechnoClass* FindTechnoById(DWORD id)
	{
		return SkillUIManager::FindUnitById(id);
	}

	BuildingClass* FindBuildingById(DWORD id)
	{
		return abstract_cast<BuildingClass*>(SkillUIManager::FindUnitById(id));
	}

	void MarkFactoryDirty(BuildingClass* factory)
	{
		if (!factory || !factory->Type || !TacticalClass::Instance)
		{
			return;
		}
		RectangleStruct bounds{ -64, -96, 128, 128 };
		if (SHPStruct* image = factory->Type->GetImage())
		{
			bounds = image->GetFrameBounds(0);
		}
		const Point2D pos = TacticalClass::Instance->CoordsToClient(factory->GetRenderCoords());
		const RectangleStruct area{ pos.X + bounds.X, pos.Y + bounds.Y,
			bounds.Width, bounds.Height };
		TacticalClass::Instance->RegisterDirtyArea(area, false);
	}
}

void SkillStatus::Clean()
{
	// Clean runs from ComponentPool::Acquire before _extData is attached.
	// pTechno is a property that dereferences _extData, so it must be guarded.
	if (this->_extData && this->pTechno)
	{
		SkillUiReport::LimboTimerWatchers.erase(this->pTechno->UniqueID);
		g_ActiveActionStatus.erase(this->pTechno);
		auto it = g_SkillStatusByTechno.find(this->pTechno);
		if (it != g_SkillStatusByTechno.end() && it->second == this)
		{
			g_SkillStatusByTechno.erase(it);
		}
	}
	this->IsLimboWatched = false;
	this->Activate();
	this->InvalidateWorkCache();
	TechnoScript::Clean();
	this->CancelPendingCast(false);

	this->Runtimes.clear();
	this->RuntimesInitialized = false;
	this->BusinessInitialized = false;
	this->GrantedCommandSets.clear();
	this->SkillEffectStacks.clear();
	this->CommandSetEffectStacks.clear();
	this->NextEffectStackSequence = 1;
	for (auto& [factoryId, runtime] : this->FactoryDoors)
	{
		if (BuildingClass* pFactory = FindBuildingById(factoryId))
		{
			if (AnimClass* pIdle = pFactory->GetAnim(BuildingAnimSlot::Idle))
			{
				pIdle->Invisible = false;
			}
		}
		StopFactoryDoorAnims(runtime);
	}
	this->FactoryDoors.clear();
	this->FactoryRuntimes.clear();
	this->FactoryPendingSpawns.clear();
	this->Productions.clear();
	this->ProductionQueues.clear();
	this->Pending = {};
	this->PendingReadyProduction = 0;

	this->CastQueue.clear();
	this->CastQueueCursors.clear();

	this->ActionElapsed = 0;
	this->ActionStartFrame = 0;
	this->ActionFramesPerFacing = 0;
	this->ActionFacings = 0;
	this->ActionCountFrames = 0;
	this->ActionFacingMultiplier = 0;
	this->ActionFrameRate = 1;
	this->ActionActive = false;
	this->ActionSHP = false;
	this->ActionLoop = false;
	this->ActionOneShot = false;
	this->ActionOneShotTimer = 0;
	this->ActionLoopTimer = 0;
	this->ActionLoopInterval = 0;

	this->LastKnownAmmo = -2;
	this->Reported = false;
	this->AutoCastEnabledCount = 0;
	this->LastLimbo = false;
	this->Ctx = {};
}

void SkillStatus::RebuildRuntimes()
{
	this->InvalidateWorkCache();
	if (this->RuntimesInitialized)
	{
		return;
	}

	if (!this->pTechno || !this->pTechno->GetTechnoType())
	{
		return;
	}

	TechnoTypeExt::TypeData* typeData = GetTypeData<TechnoTypeExt, TechnoTypeExt::TypeData>(this->pTechno->GetTechnoType());
	if (!typeData)
	{
		return;
	}
	this->RuntimesInitialized = true;

	int order = 0;
	int slotSeq = 0;
	for (const auto& id : typeData->Skills)
	{
		// Auto-registration: the first reference to a section loads and caches it.
		SkillTypeData* data = SkillTypeRegistry::GetOrRegister(id);
		if (!data)
		{
			continue;
		}

		const int slotHint = slotSeq++;
		auto existing = this->Runtimes.find(data->Id);
		if (existing == this->Runtimes.end())
		{
			SkillRuntime created = this->MakeRuntime(data, order++);
			created.Source = SkillChannelSource::Base;
			created.SlotHint = slotHint;
			this->Runtimes[data->Id] = std::move(created);
		}
		else
		{
			existing->second.ExtraChannels.push_back(this->MakeExtraChannel(
				data, SkillChannelSource::Base, 0, {}, slotHint,
				existing->second.InstanceCount()));
		}
	}
	this->AutoCastEnabledCount = 0;
	for (const auto& [skillId, runtime] : this->Runtimes)
	{
		if (runtime.AutoCastEnabled)
		{
			++this->AutoCastEnabledCount;
		}
	}
	this->UpdateCostWatchers();
	this->RefreshLimboTimerWatcher();
	this->RefreshComponentActivity();
}

void SkillStatus::CollectSavedSkillSections(std::vector<std::string>& outSections) const
{
	outSections.clear();
	auto addId = [&](uint64_t id)
	{
		if (!id)
		{
			return;
		}
		if (const SkillTypeData* data = SkillTypeRegistry::Get(id))
		{
			if (!data->ID.empty()
				&& std::find(outSections.begin(), outSections.end(), data->ID) == outSections.end())
			{
				outSections.push_back(data->ID);
			}
			if (!data->NextSkill.empty()
				&& std::find(outSections.begin(), outSections.end(), data->NextSkill) == outSections.end())
			{
				outSections.push_back(data->NextSkill);
			}
		}
	};

	if (TechnoClass* techno = const_cast<SkillStatus*>(this)->pTechno)
	{
		if (TechnoTypeExt::TypeData* typeData =
			GetTypeData<TechnoTypeExt, TechnoTypeExt::TypeData>(techno->GetTechnoType()))
		{
			for (const std::string& sec : typeData->Skills)
			{
				if (!sec.empty()
					&& std::find(outSections.begin(), outSections.end(), sec) == outSections.end())
				{
					outSections.push_back(sec);
				}
			}
		}
	}
	for (const auto& [skillId, runtime] : this->Runtimes)
	{
		(void)runtime;
		addId(skillId);
	}
	for (const auto& [skillId, prod] : this->Productions)
	{
		addId(skillId);
		addId(prod.ReadyNextSkill);
	}
	for (const auto& [skillId, stack] : this->SkillEffectStacks)
	{
		(void)stack;
		addId(skillId);
	}
	addId(this->Pending.SkillId);
	addId(this->PendingReadyProduction);
	for (const QueuedCast& queued : this->CastQueue)
	{
		addId(queued.SkillId);
	}
	for (const FactoryPendingSpawn& spawn : this->FactoryPendingSpawns)
	{
		addId(spawn.SkillId);
	}
	for (const auto& [unitId, factoryRuntime] : this->FactoryRuntimes)
	{
		(void)unitId;
		addId(factoryRuntime.SkillId);
	}
}

void SkillStatus::RegisterSavedDefinitions(const std::vector<std::string>& skillSections)
{
	for (const std::string& section : skillSections)
	{
		if (!section.empty())
		{
			SkillTypeRegistry::GetOrRegister(section);
		}
	}
}

void SkillStatus::RebindAfterLoad()
{
	this->InvalidateWorkCache();
	if (this->pTechno)
	{
		g_SkillStatusByTechno[this->pTechno] = this;
		if (this->ActionActive)
		{
			g_ActiveActionStatus[this->pTechno] = this;
		}
		else
		{
			g_ActiveActionStatus.erase(this->pTechno);
		}
		SkillUIManager::IndexLiveUnit(this->pTechno);
		if (TechnoTypeExt::TypeData* typeData =
			GetTypeData<TechnoTypeExt, TechnoTypeExt::TypeData>(this->pTechno->GetTechnoType()))
		{
			for (const std::string& skillName : typeData->Skills)
			{
				SkillTypeRegistry::GetOrRegister(skillName);
			}
			for (const std::string& setName : typeData->CommandSets)
			{
				CommandSetRegistry::GetOrRegister(setName);
			}
		}
	}
	for (const std::string& setName : this->GrantedCommandSets)
	{
		CommandSetRegistry::GetOrRegister(setName);
	}
	for (const auto& [setName, stack] : this->CommandSetEffectStacks)
	{
		(void)stack;
		CommandSetRegistry::GetOrRegister(setName);
	}
	// RuntimesInitialized / BusinessInitialized are serialized: a unit saved
	// before its first business init must still build its base skills on load.
	// Container channels are re-derived from the real member lists on first update.
	this->MembersDirty = true;
	this->AutoCastEnabledCount = 0;
	for (auto& [skillId, runtime] : this->Runtimes)
	{
		runtime.Data = SkillTypeRegistry::Get(skillId);
		if (runtime.Data && !runtime.Data->NextSkill.empty())
		{
			SkillTypeRegistry::GetOrRegister(runtime.Data->NextSkill);
		}
		if (runtime.AutoCastEnabled)
		{
			++this->AutoCastEnabledCount;
		}
	}
	this->UpdateCostWatchers();
	this->RefreshLimboTimerWatcher();
	this->RefreshComponentActivity();
}

SkillProductionState SkillStatus::GetProductionState(uint64_t skillId) const
{
	auto it = this->Productions.find(skillId);
	if (it == this->Productions.end())
	{
		return SkillProductionState::Idle;
	}
	if (it->second.ReadyCount > 0)
	{
		return SkillProductionState::Ready;
	}
	if (it->second.State == SkillProductionState::OnHoldManual
		|| it->second.State == SkillProductionState::OnHoldNoFunds)
	{
		return it->second.State;
	}
	return it->second.ProducingActive
		? SkillProductionState::Producing : SkillProductionState::Idle;
}

int SkillStatus::GetProductionReadyCount(uint64_t skillId) const
{
	auto it = this->Productions.find(skillId);
	return it == this->Productions.end() ? 0 : it->second.ReadyCount;
}

bool SkillStatus::CanExecuteReadyNext(uint64_t nextSkillId) const
{
	bool linked = false;
	for (const auto& [productionId, prod] : this->Productions)
	{
		if (prod.ReadyNextSkill == nextSkillId)
		{
			linked = true;
			if (prod.ReadyCount > 0)
			{
				return true;
			}
		}
	}
	return !linked;
}

int SkillStatus::GetReadyNextCount(uint64_t nextSkillId) const
{
	int count = 0;
	for (const auto& [productionId, prod] : this->Productions)
	{
		if (prod.ReadyNextSkill == nextSkillId)
		{
			count += prod.ReadyCount;
		}
	}
	return count;
}
bool SkillStatus::HasReadyNext(uint64_t nextSkillId) const
{
	for (const auto& [productionId, prod] : this->Productions)
	{
		if (prod.ReadyNextSkill == nextSkillId && prod.ReadyCount > 0)
		{
			return true;
		}
	}
	return false;
}
bool SkillStatus::IsReadyNextBlocked(uint64_t nextSkillId) const
{
	bool referenced = false;
	for (const auto& [productionId, prod] : this->Productions)
	{
		if (prod.ReadyNextSkill != nextSkillId)
		{
			continue;
		}
		referenced = true;
		if (prod.ReadyCount > 0)
		{
			return false;
		}
	}
	return referenced;
}
bool SkillStatus::IsProductionNoFunds(uint64_t skillId) const
{
	auto it = this->Productions.find(skillId);
	return it != this->Productions.end()
		&& it->second.State == SkillProductionState::OnHoldNoFunds;
}

bool SkillStatus::IsProductionPendingPlace(uint64_t skillId) const
{
	auto it = this->Productions.find(skillId);
	return it != this->Productions.end() && it->second.PendingPlace;
}

bool SkillStatus::HasProductionOrder(uint64_t skillId) const
{
	auto it = this->Productions.find(skillId);
	if (it == this->Productions.end())
	{
		return false;
	}
	return it->second.ProducingActive
		|| it->second.State == SkillProductionState::Producing
		|| it->second.State == SkillProductionState::OnHoldManual
		|| it->second.State == SkillProductionState::OnHoldNoFunds;
}
bool SkillStatus::IsProductionHeld(uint64_t skillId) const
{
	auto it = this->Productions.find(skillId);
	return it != this->Productions.end()
		&& it->second.State == SkillProductionState::OnHoldManual;
}
bool SkillStatus::IsProductionActive(uint64_t skillId) const
{
	auto it = this->Productions.find(skillId);
	return it != this->Productions.end() && it->second.ProducingActive;
}
bool SkillStatus::IsProductionQueueBusy(const std::string& queueName) const
{
	for (const auto& [skillId, prod] : this->Productions)
	{
		if (!prod.ProducingActive)
		{
			continue;
		}
		SkillTypeData* data = SkillTypeRegistry::Get(skillId);
		if (data && data->QueueName == queueName)
		{
			return true;
		}
	}
	return false;
}
bool SkillStatus::IsProductionQueueHeld(const std::string& queueName) const
{
	for (const auto& [skillId, prod] : this->Productions)
	{
		SkillTypeData* data = SkillTypeRegistry::Get(skillId);
		if (data && data->QueueName == queueName
			&& prod.State == SkillProductionState::OnHoldManual)
		{
			return true;
		}
	}
	return false;
}
void SkillStatus::StartNextInQueue(const std::string& queueName)
{
	if (this->IsProductionQueueBusy(queueName) || this->IsProductionQueueHeld(queueName))
	{
		return;
	}

	auto it = this->ProductionQueues.find(queueName);
	if (it == this->ProductionQueues.end())
	{
		return;
	}
	while (!it->second.empty())
	{
		const uint64_t nextProduction = it->second.front();
		it->second.pop_front();
		SkillTypeData* nextData = SkillTypeRegistry::Get(nextProduction);
		if (!nextData
			|| this->EvaluateAvailability(nextData) != SkillAvailability::Available
			|| !this->CheckPreconditions(nextData))
		{
			this->ReportUiChange(nextProduction, SkillUiChangeKind::QueueChange,
				1, 0, "queue-skip");
			continue;
		}
		this->StartProduction(nextProduction);
		if (this->HasProductionOrder(nextProduction))
		{
			break;
		}
	}
}
int SkillStatus::GetProductionOrderCount(uint64_t skillId) const
{
	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!data)
	{
		return 0;
	}
	auto it = this->ProductionQueues.find(data->QueueName);
	if (it == this->ProductionQueues.end())
	{
		return 0;
	}
	int count = 0;
	for (uint64_t queued : it->second)
	{
		if (queued == skillId)
		{
			++count;
		}
	}
	return count;
}
int SkillStatus::GetProductionQueueRemainingTime(const std::string& queueName) const
{
	int remaining = 0;
	for (const auto& [skillId, prod] : this->Productions)
	{
		const SkillTypeData* data = SkillTypeRegistry::Get(skillId);
		if (!data || data->QueueName != queueName || !prod.ProducingActive)
		{
			continue;
		}
		const int duration = prod.TotalSteps > 0
			? prod.TotalSteps : this->GetProductionDuration(skillId);
		remaining += std::max(0, duration - prod.Progress);
	}
	auto it = this->ProductionQueues.find(queueName);
	if (it == this->ProductionQueues.end())
	{
		return remaining;
	}
	for (uint64_t queued : it->second)
	{
		remaining += std::max(0, this->GetProductionDuration(queued));
	}
	return remaining;
}

static int ComputeProductionTotalSteps(const SkillTypeData* data, HouseClass* owner);

bool SkillStatus::HasPausedProduction(const std::string& queueName) const
{
	for (const auto& [skillId, prod] : this->Productions)
	{
		const SkillTypeData* data = SkillTypeRegistry::Get(skillId);
		if (data && data->QueueName == queueName
			&& (prod.State == SkillProductionState::OnHoldManual
				|| prod.State == SkillProductionState::OnHoldNoFunds))
		{
			return true;
		}
	}
	return false;
}

int SkillStatus::GetProductionProgress(uint64_t skillId) const
{
	auto it = this->Productions.find(skillId);
	return it == this->Productions.end() ? 0 : it->second.Progress;
}

int SkillStatus::GetProductionDuration(uint64_t skillId) const
{
	auto it = this->Productions.find(skillId);
	if (it != this->Productions.end() && it->second.TotalSteps > 0
		&& it->second.State != SkillProductionState::Idle)
	{
		return it->second.TotalSteps;
	}
	const SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	return ComputeProductionTotalSteps(data, nullptr);
}

void SkillStatus::PlayFailFeedback(const SkillTypeData* data)
{
	if (!data)
	{
		return;
	}
	if (!data->FailEva.empty())
	{
		VoxClass::Play(data->FailEva.c_str());
		return;
	}
	if (data->FailSound.empty())
	{
		return;
	}
	const int index = VocClass::FindIndex(data->FailSound.c_str());
	if (index >= 0)
	{
		VocClass::PlayGlobal(index, 0x2000, 1.0f);
	}
}

void SkillStatus::PlayEVA(const char* name)
{
	if (this->pTechno && this->pTechno->Owner
		&& this->pTechno->IsOwnedByCurrentPlayer)
	{
		VoxClass::Play(name);
	}
}
static int GetGlobalBuildingBuildTime(BuildingTypeClass* type, HouseClass* owner)
{
	(void)owner;
	if (!type)
	{
		return 0;
	}

	// Do not call into HouseClass::CalcProductionSpeed here; that method walks
	// live virtual production state and crashed when called outside the normal
	// factory update. Use the global build-time/speed rules instead.
	const double buildTime = RulesClass::Instance->Normal.BuildTime;
	const double buildSpeed = RulesClass::Instance->BuildSpeed;
	// Quantize both config doubles before any multiply/compare. BuildSpeed is
	// game minutes per 1000 credits; the result is a frame count.
	const int64_t buildTimeFixed = Quantize(buildTime);
	const int64_t buildSpeedFixed = Quantize(buildSpeed);
	const int64_t numerator = static_cast<int64_t>(type->Cost)
		* buildTimeFixed * buildSpeedFixed * 900;
	const int64_t denominator = 1000LL
		* static_cast<int64_t>(FixedScale) * static_cast<int64_t>(FixedScale);
	const int frames = static_cast<int>((numerator + denominator / 2) / denominator);


	return std::max(1, frames);
}

static int ComputeProductionTotalSteps(const SkillTypeData* data, HouseClass* owner)
{
	if (!data)
	{
		return 0;
	}
	int totalSteps = data->ProductionDuration;
	if (data->ProductionDurationGlobal)
	{
		if (!data->GlobalBuildTimeTypeResolved)
		{
			data->GlobalBuildTimeTypeResolved = true;
			BuildingTypeClass* outputType = nullptr;
			const std::string& directType = ResolveProductionBuildingType(data);
			if (!directType.empty())
			{
				outputType = BuildingTypeClass::Find(directType.c_str());
			}
			if (!outputType && !data->NextSkill.empty())
			{
				const SkillTypeData* next = SkillTypeRegistry::Get(data->GetNextSkillId());
				const std::string& nextType = ResolveProductionBuildingType(next);
				if (!nextType.empty())
				{
					outputType = BuildingTypeClass::Find(nextType.c_str());
				}
			}
			data->CachedGlobalBuildTimeType = outputType;
		}
		totalSteps = GetGlobalBuildingBuildTime(data->CachedGlobalBuildTimeType, owner);
	}
	if (data->ProductionBuildTimeMultiplier > 0.0f)
	{
		const int64_t multiplierFixed = Quantize(
			static_cast<double>(data->ProductionBuildTimeMultiplier));
		if (multiplierFixed > 0)
		{
			totalSteps = static_cast<int>(
				(static_cast<int64_t>(totalSteps) * multiplierFixed
					+ FixedScale / 2) / FixedScale);
		}
	}
	return std::max(1, totalSteps);
}

void SkillStatus::ApplyDeferredProductionGrants(const SkillTypeData* data)
{
	if (!data || !this->pTechno)
	{
		return;
	}
	const int moneyCost = this->ResolveMoneyCost(data);
	if (moneyCost < 0 && this->pTechno->Owner)
	{
		this->pTechno->Owner->TransactMoney(-moneyCost);
		this->ReportUiChange(data->Id, SkillUiChangeKind::CostGrant,
			0, -moneyCost, "prod-grant-money");
	}
	if (data->CostHealth < 0)
	{
		const int oldHealth = this->pTechno->Health;
		int newHealth = oldHealth - data->CostHealth;
		if (TechnoTypeClass* type = this->pTechno->GetTechnoType())
		{
			if (newHealth > type->Strength)
			{
				newHealth = type->Strength;
			}
		}
		this->pTechno->Health = newHealth;
		if (oldHealth != newHealth)
		{
			SkillStatus::OnHealthChanged(this->pTechno, oldHealth, newHealth);
		}
		this->ReportUiChange(data->Id, SkillUiChangeKind::CostGrant,
			0, -data->CostHealth, "prod-grant-health");
	}
}

void SkillStatus::StartProduction(uint64_t skillId)
{
	this->EnsureBusinessInitialized();
	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!data || !IsProductionSkill(data) || !this->pTechno)
	{
		return;
	}

	auto& prod = this->Productions[skillId];
	if (prod.State != SkillProductionState::Idle
		&& prod.State != SkillProductionState::Ready)
	{
		return;
	}

	if (!this->CheckPreconditions(data))
	{
		return;
	}

	if (!this->CanPay(data, false))
	{
		return;
	}

	const int resolvedCost = this->ResolveMoneyCost(data);
	prod.Mode = data->ProductionMode;
	prod.Payment = data->ProductionPayment;
	prod.TotalSteps = ComputeProductionTotalSteps(data, this->pTechno->Owner);
	prod.TotalCost = std::max(0, resolvedCost);
	prod.Progress = 0;
	prod.Paid = 0;
	prod.Balance = prod.TotalCost;
	prod.NonMoneyPaid = false;

	if (prod.Payment == SkillProductionPayment::Upfront)
	{
		if (!this->CanPay(data, true) || !this->Pay(data, true, false))
		{
			if (prod.TotalCost > 0 && this->Pay(data, false, false))
			{
				prod.NonMoneyPaid = true;
				prod.State = SkillProductionState::OnHoldNoFunds;
				prod.ProducingActive = false;
				this->ReportUiChange(skillId, SkillUiChangeKind::ProductionSuspend,
					1, 0, "upfront-no-funds", false);
			}
			return;
		}
		prod.Paid = prod.TotalCost;
		prod.Balance = 0;
		prod.NonMoneyPaid = true;
	}
	else
	{
		if (!this->Pay(data, false, false))
		{
			return;
		}
		prod.NonMoneyPaid = true;
	}

	prod.State = SkillProductionState::Producing;
	prod.ProducingActive = true;
	this->ReportUiChange(skillId, SkillUiChangeKind::ProductionStart,
		0, 1, "start-production", false);
}

void SkillStatus::AddProductionOrder(uint64_t skillId, bool announce)
{
	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!data)
	{
		return;
	}

	const bool firstOrder = this->GetProductionOrderCount(skillId) == 0
		&& !this->IsProductionActive(skillId)
		&& this->GetProductionReadyCount(skillId) == 0;

	if (this->EvaluateAvailability(data) != SkillAvailability::Available)
	{
		if (announce)
		{
		}
		return;
	}

	if (data->MaxCharges > 0)
	{
		SkillRuntime* runtime = this->GetRuntime(skillId);
		const int outstanding = this->GetProductionReadyCount(skillId)
			+ this->GetProductionOrderCount(skillId)
			+ (this->IsProductionActive(skillId) ? 1 : 0);

		if (!runtime || runtime->ChargeCount <= 0
			|| outstanding >= runtime->ChargeCount)
		{
			if (announce)
			{
			}
			return;
		}
	}

		auto& queue = this->ProductionQueues[data->QueueName];
	if (!queue.empty() || this->IsProductionQueueBusy(data->QueueName)
		|| this->IsProductionQueueHeld(data->QueueName))
	{
		queue.push_back(skillId);
		this->ReportUiChange(skillId, SkillUiChangeKind::QueueChange,
			0, 1, "queue-active");

		return;
	}
auto it = this->Productions.find(skillId);
	if (it == this->Productions.end())
	{
		this->StartProduction(skillId);
		if (firstOrder && this->IsProductionActive(skillId))
		{
			this->PlayEVA("EVA_Building");
		}
		return;
	}

	if (it->second.State == SkillProductionState::Idle
		|| (it->second.State == SkillProductionState::Ready && !it->second.ProducingActive))
	{
		this->StartProduction(skillId);
		if (firstOrder && this->IsProductionActive(skillId))
		{
			this->PlayEVA("EVA_Building");
		}
		return;
	}

	this->ProductionQueues[data->QueueName].push_back(skillId);
	this->ReportUiChange(skillId, SkillUiChangeKind::QueueChange,
		0, 1, "queue");

}
void SkillStatus::SuspendProduction(uint64_t skillId, bool manual)
{
	auto it = this->Productions.find(skillId);
	if (it == this->Productions.end())
	{
		return;
	}
	auto& prod = it->second;
	if (prod.State == SkillProductionState::Producing || prod.ProducingActive)
	{
		prod.ProducingActive = false;
		prod.State = manual ? SkillProductionState::OnHoldManual
			: SkillProductionState::OnHoldNoFunds;
		this->ReportUiChange(skillId, SkillUiChangeKind::ProductionSuspend,
			1, 0, "suspend-production");
		if (manual)
		{
			this->PlayEVA("EVA_OnHold");
		}
	}
	else if (manual && prod.State == SkillProductionState::OnHoldNoFunds)
	{
		prod.State = SkillProductionState::OnHoldManual;
	}
}

void SkillStatus::ResumeProduction(uint64_t skillId)
{
	auto it = this->Productions.find(skillId);
	if (it == this->Productions.end())
	{
		return;
	}
	if (it->second.State == SkillProductionState::OnHoldManual
		|| it->second.State == SkillProductionState::OnHoldNoFunds)
	{
		it->second.State = SkillProductionState::Producing;
		it->second.ProducingActive = true;
		this->ReportUiChange(skillId, SkillUiChangeKind::ProductionResume,
			0, 1, "resume-production");
	}
}

void SkillStatus::CancelQueuedProduction(uint64_t skillId)
{
	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!data)
	{
		return;
	}
	auto queueIt = this->ProductionQueues.find(data->QueueName);
	if (queueIt == this->ProductionQueues.end())
	{
		return;
	}
	auto queued = std::find(queueIt->second.rbegin(), queueIt->second.rend(), skillId);
	if (queued == queueIt->second.rend())
	{
		return;
	}
	queueIt->second.erase(std::next(queued).base());

	this->PlayEVA("EVA_Canceled");
	this->ReportUiChange(skillId, SkillUiChangeKind::QueueChange,
		1, 0, "cancel-queued");
	if (!this->IsProductionQueueBusy(data->QueueName))
	{
		this->StartNextInQueue(data->QueueName);
	}
}

void SkillStatus::CancelProductionOrder(uint64_t skillId)
{
	auto it = this->Productions.find(skillId);
	if (it == this->Productions.end() || !this->HasProductionOrder(skillId))
	{
		return;
	}
	auto& prod = it->second;
	if (prod.Paid > 0 && this->pTechno && this->pTechno->Owner)
	{
		this->pTechno->Owner->GiveMoney(prod.Paid);
	}
	prod.State = prod.ReadyCount > 0
		? SkillProductionState::Ready : SkillProductionState::Idle;
	prod.Progress = 0;
	prod.Paid = 0;
	prod.Balance = prod.TotalCost;
	prod.ProducingActive = false;
	this->PlayEVA("EVA_Canceled");
	this->ReportUiChange(skillId, SkillUiChangeKind::ProductionCancel,
		1, 0, "cancel-order");
}

void SkillStatus::CancelProductionReady(uint64_t skillId)
{
	auto it = this->Productions.find(skillId);
	if (it == this->Productions.end() || it->second.ReadyCount <= 0)
	{
		return;
	}
	auto& prod = it->second;
	const int oldReady = prod.ReadyCount;
	--prod.ReadyCount;
	this->ReportUiChange(skillId, SkillUiChangeKind::ProductionCancel,
		oldReady, prod.ReadyCount, "cancel-ready");
	if (prod.TotalCost > 0 && this->pTechno && this->pTechno->Owner)
	{
		this->pTechno->Owner->GiveMoney(prod.TotalCost);
	}
	if (prod.ReadyCount <= 0)
	{
		if (prod.State == SkillProductionState::Ready)
		{
			prod.State = SkillProductionState::Idle;
		}
	}
	this->PlayEVA("EVA_Canceled");
}
bool SkillStatus::RequestPlaceProduction(uint64_t skillId, const CellStruct& cell)
{
	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	auto it = this->Productions.find(skillId);
	if (!data || it == this->Productions.end()
		|| it->second.ReadyCount <= 0)
	{
		return false;
	}
	if (!this->CanCastByDesignators(skillId, cell, true))
	{
		return false;
	}

	if (data->Range <= 0
		|| this->IsInRangeForSkill(data, cell, data->Range, data->MinRange))
	{
		it->second.PendingPlace = false;
		return this->PlaceProductionAt(skillId, cell);
	}

	if (!abstract_cast<FootClass*>(this->pTechno))
	{
		it->second.PendingPlace = false;
		it->second.PendingPlaceCell = {};

		return false;
	}
	it->second.PendingPlaceCell = cell;
	it->second.PendingPlace = true;
	this->MoveToRange(cell, data->Range);

	return false;
}
uint64_t SkillStatus::TakeReadyNextSkill(uint64_t productionSkillId)
{
	auto it = this->Productions.find(productionSkillId);
	if (it == this->Productions.end()
		|| it->second.ReadyCount <= 0
		|| it->second.ReadyNextSkill == 0)
	{
		return 0;
	}

	return it->second.ReadyNextSkill;
}

void SkillStatus::SetPendingReadyProduction(uint64_t productionSkillId)
{
	this->PendingReadyProduction = productionSkillId;
}

void SkillStatus::MarkReadyOwnerConsumed(uint64_t ownerProductionId, uint64_t nextSkillId)
{
	if (nextSkillId == 0 && ownerProductionId == 0)
	{
		return;
	}

	auto consume = [&](uint64_t productionId, ProductionRuntime& prod)
	{
		--prod.ReadyCount;
		this->ReportUiChange(productionId, SkillUiChangeKind::ProductionPlace,
			prod.ReadyCount + 1, prod.ReadyCount, "consume-ready");
		if (SkillTypeData* productionData = SkillTypeRegistry::Get(productionId))
		{
			this->ConsumeCharge(productionData, "consume-ready");
		}
		if (prod.ReadyCount <= 0 && !prod.ProducingActive)
		{
			prod.State = SkillProductionState::Idle;
		}
	};

	if (ownerProductionId != 0)
	{
		auto it = this->Productions.find(ownerProductionId);
		if (it != this->Productions.end() && it->second.ReadyCount > 0
			&& (nextSkillId == 0 || it->second.ReadyNextSkill == nextSkillId))
		{
			consume(ownerProductionId, it->second);
			return;
		}
	}

	for (auto& [productionId, prod] : this->Productions)
	{
		if (prod.ReadyCount > 0 && prod.ReadyNextSkill == nextSkillId)
		{
			consume(productionId, prod);
			return;
		}
	}
}

void SkillStatus::MarkReadyNextConsumed(uint64_t nextSkillId)
{
	const uint64_t owner = this->PendingReadyProduction;
	this->PendingReadyProduction = 0;
	this->MarkReadyOwnerConsumed(owner, nextSkillId);
}
bool SkillStatus::PlaceProductionAt(uint64_t skillId, const CellStruct& cell)
{
	auto it = this->Productions.find(skillId);
	if (it == this->Productions.end()
		|| it->second.ReadyCount <= 0
		|| !this->pTechno || !this->pTechno->Owner)
	{
		return false;
	}

	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!this->CanCastByDesignators(skillId, cell, true))
	{
		return false;
	}
	BuildingTypeClass* type = ResolveSkillPlacementBuildingType(data, this->pTechno);
	if (!type)
	{
		const std::string& buildingType = ResolveProductionBuildingType(data);
		type = buildingType.empty() ? nullptr : BuildingTypeClass::Find(buildingType.c_str());
	}
	if (!type)
	{
		return false;
	}

	const CellStruct placementCell = PlacementManager::GetBuildingAnchor(type, cell);

	// Use Kratos' own GiftBox building delivery path. TryPutTechno raises
	// Unsorted::ScenarioInit around Unlimbo and sets up the BuildingClass
	// construction mission exactly like a delivered building.
	CellClass* pCell = MapClass::Instance->TryGetCellAt(placementCell);
	if (!pCell)
	{
		CellStruct requested = placementCell;
		for (int radius = 0; radius <= 4 && !pCell; ++radius)
		{
			for (int dy = -radius; dy <= radius && !pCell; ++dy)
			{
				for (int dx = -radius; dx <= radius && !pCell; ++dx)
				{
					if (radius > 0 && std::abs(dx) != radius && std::abs(dy) != radius)
					{
						continue;
					}
					CellStruct candidate = placementCell + CellStruct{
						static_cast<short>(dx), static_cast<short>(dy) };
					pCell = MapClass::Instance->TryGetCellAt(candidate);
				}
			}
		}
	}
	if (!pCell)
	{

		return false;
	}


	const bool killOccupying = data->Cast.KillOccupying;
	FoundationPreview preview{};
	if (!PlacementManager::PreviewFoundation(
		type, pCell->GetCoordsWithBridge(), nullptr, preview,
		data->Cast.SpawnOnTerrains))
	{

		return false;
	}
	if (!preview.TerrainOrOverlayCells.empty()
		|| (!killOccupying && !preview.BuildingCells.empty()))
	{

		return false;
	}
	for (const CellStruct& footprintCell : preview.Cells)
	{
		if (!IsLandAllowed(data, footprintCell))
		{
			return false;
		}
	}

	// Actual placement is GiftBox PutBuilding; units are moved by ClearFoundation.
	CellStruct previewAnchor = pCell->MapCoords;
	bool deferred = false;
	TechnoClass* created = CreateAndPutTechno(
		type, this->pTechno->Owner, pCell->GetCoordsWithBridge(), pCell,
		false, killOccupying, nullptr, &deferred, &previewAnchor,
		false, data->Cast.PlacementWaitFrames);

	BuildingClass* building = abstract_cast<BuildingClass*>(created);
	if (!building)
	{
		return false;
	}

	if (!data->ProductionAttachEffects.empty())
	{
		if (AttachEffect* ae = GetAEManager<TechnoExt>(building))
		{
			ae->Attach(data->ProductionAttachEffects, {}, false,
				this->pTechno, this->pTechno->Owner, CoordStruct::Empty, -1, false, data->Id);
		}
	}

	if (deferred)
	{
		const bool callbackReady = PlacementManager::SetCallbacks(building,
			[this, skillId](BuildingClass*)
			{
				this->FinalizePlacedProduction(skillId);
			},
			[skillId](BuildingClass* failed)
			{
				if (failed && failed->InLimbo)
				{
					failed->UnInit();
				}
			}, this->pTechno);
		if (!callbackReady)
		{
			return false;
		}
		return true;
	}

	this->FinalizePlacedProduction(skillId);
	return true;
}

bool SkillStatus::StartFactoryProduction(uint64_t skillId, const SkillTypeData* data, ProductionRuntime& prod)
{
	auto fail = [&]() -> bool
	{
		prod.ProducingActive = false;
		prod.State = SkillProductionState::Idle;
		this->ReportUiChange(skillId, SkillUiChangeKind::QueueChange, 1, 0, "factory-failed");
		this->StartNextInQueue(data->QueueName);
		return false;
	};

	if (!data || !this->pTechno || !this->pTechno->Owner)
	{
		return fail();
	}
	BuildingClass* factory = abstract_cast<BuildingClass*>(this->pTechno);
	if (!factory || data->Factory.UnitType.empty())
	{
		return fail();
	}
	TechnoTypeClass* type = TechnoTypeClass::Find(data->Factory.UnitType.c_str());
	if (!type || type->WhatAmI() == AbstractType::BuildingType)
	{
		return fail();
	}

	const CellStruct spawn = factory->GetMapCoords() + data->Factory.SpawnCell;
	CellClass* spawnCell = MapClass::Instance->TryGetCellAt(spawn);
	if (!spawnCell)
	{
		return fail();
	}

	CreateCellAnim(factory, spawnCell, data->Factory.CreatePointAnim);

	if (data->Factory.SpawnInitialDelay > 0)
	{
		FactoryPendingSpawn pending{};
		pending.SkillId = skillId;
		pending.FactoryId = factory->UniqueID;
		pending.SpawnCell = spawn;
		pending.Delay = data->Factory.SpawnInitialDelay;
		this->FactoryPendingSpawns.push_back(pending);
		prod.ProducingActive = false;
		prod.State = SkillProductionState::Idle;
		this->StartNextInQueue(data->QueueName);
		return true;
	}

	if (!this->SpawnFactoryUnit(skillId, data, factory, spawnCell))
	{
		return fail();
	}

	prod.ProducingActive = false;
	prod.State = SkillProductionState::Idle;
	this->StartNextInQueue(data->QueueName);
	return true;
}

bool SkillStatus::SpawnFactoryUnit(uint64_t skillId, const SkillTypeData* data,
	BuildingClass* factory, CellClass* spawnCell)
{
	if (!data || !factory || !spawnCell)
	{
		return false;
	}
	TechnoTypeClass* type = TechnoTypeClass::Find(data->Factory.UnitType.c_str());
	if (!type || type->WhatAmI() == AbstractType::BuildingType)
	{
		return false;
	}

	CellClass* rallyCell = ResolveFactoryRallyCell(factory);
	const bool createAtRally = data->Factory.CreateAtRally && rallyCell;
	CellClass* placementCell = createAtRally ? rallyCell : spawnCell;

	CoordStruct spawnPos = placementCell->GetCoordsWithBridge();
	spawnPos.Z += data->Factory.SpawnHeight;

	TechnoClass* created = CreateAndPutTechno(type, factory->Owner,
		spawnPos, placementCell,
		true, false, nullptr, nullptr, nullptr, true, 0);
	FootClass* unit = abstract_cast<FootClass*>(created);
	if (!unit)
	{
		if (created)
		{
			created->UnInit();
		}
		return false;
	}

	if (data->Factory.SpawnFacing >= 0)
	{
		const DirStruct facing(static_cast<DirType>(
			static_cast<unsigned char>(data->Factory.SpawnFacing)));
		unit->PrimaryFacing.SetCurrent(facing);
		if (unit->HasTurret())
		{
			unit->SecondaryFacing.SetCurrent(facing);
		}
	}

	if (!data->Factory.AttachEffects.empty())
	{
		if (AttachEffect* ae = GetAEManager<TechnoExt>(unit))
		{
			ae->Attach(data->Factory.AttachEffects, {}, false,
				factory, factory->Owner, CoordStruct::Empty, -1, false, data->Id);
		}
	}

	if (createAtRally)
	{
		unit->SetFocus(factory->Focus);

		this->TriggerFactoryDoor(factory, skillId, data);
		CreateRallyPointAnim(factory, rallyCell, data->Factory.RallyPointAnim);
		this->InvalidateWorkCache();
		this->PlayEVA("EVA_UnitReady");
		Debug::Log("[FactoryProduction] spawn-at-rally this=%p skill=%llu unit=%s factory=%s\n",
			this, static_cast<unsigned long long>(skillId), type->ID, factory->Type->ID);
		return true;
	}

	CoordStruct exitCoords = unit->GetCoords() + data->Factory.ExitFLH;
	const bool onBridge = unit->OnBridge;
	unit->UpdatePlacement(PlacementType::Remove);
	unit->OnBridge = onBridge;
	unit->SetDestination(nullptr, false);
	unit->StopMoving();

	SkillFactoryDoor door = data->Factory.Door;
	if (door == SkillFactoryDoor::Auto)
	{
		door = type->JumpJet ? SkillFactoryDoor::Air : SkillFactoryDoor::Ground;
	}

	FactoryRuntime runtime{};
	runtime.SkillId = skillId;
	runtime.UnitId = unit->UniqueID;
	runtime.FactoryId = factory->UniqueID;
	runtime.Elapsed = 0;
	runtime.MoveTime = std::max(0, data->Factory.MoveTime);
	runtime.MoveToExit = data->Factory.MoveToExit;
	runtime.StartCoords = unit->GetCoords();
	runtime.TargetCoords = exitCoords;
	runtime.ArcHeight = data->Factory.ArcHeight;
	runtime.ArcPeakPercent = data->Factory.ArcPeakPercent / 100.0;
	if (runtime.ArcPeakPercent <= 0.0 || runtime.ArcPeakPercent >= 1.0)
	{
		runtime.ArcPeakPercent = 0.5;
	}
	runtime.Active = true;
	this->FactoryRuntimes[runtime.UnitId] = runtime;

	this->TriggerFactoryDoor(factory, skillId, data);
	this->InvalidateWorkCache();
	this->PlayEVA("EVA_UnitReady");
	Debug::Log("[FactoryProduction] spawn this=%p skill=%llu unit=%s factory=%s move=%d door=%d\n",
		this,
		static_cast<unsigned long long>(skillId), type->ID, factory->Type->ID,
		std::max(0, data->Factory.MoveTime), static_cast<int>(door));
	return true;
}

void SkillStatus::UpdateFactoryPendingSpawns()
{
	for (auto it = this->FactoryPendingSpawns.begin(); it != this->FactoryPendingSpawns.end();)
	{
		FactoryPendingSpawn& pending = *it;
		++pending.Elapsed;
		if (pending.Elapsed < pending.Delay)
		{
			++it;
			continue;
		}

		const SkillTypeData* data = SkillTypeRegistry::Get(pending.SkillId);
		BuildingClass* factory = FindBuildingById(pending.FactoryId);
		if (data && factory && factory->IsAlive && !factory->InLimbo)
		{
			CellClass* spawnCell = MapClass::Instance->TryGetCellAt(pending.SpawnCell);
			if (spawnCell)
			{
				this->SpawnFactoryUnit(pending.SkillId, data, factory, spawnCell);
			}
		}
		it = this->FactoryPendingSpawns.erase(it);
		this->InvalidateWorkCache();
	}
}

void SkillStatus::UpdateFactoryUnitRuntimes()
{
	for (auto it = this->FactoryRuntimes.begin(); it != this->FactoryRuntimes.end();)
	{
		FactoryRuntime& runtime = it->second;
		FootClass* unit = abstract_cast<FootClass*>(
			FindTechnoById(runtime.UnitId));
		BuildingClass* factory = FindBuildingById(runtime.FactoryId);
		if (!unit || !factory || !unit->IsAlive || unit->InLimbo
			|| !factory->IsAlive || factory->InLimbo)
		{
			if (factory)
			{
				factory->MarkForRedraw();
				MarkFactoryDirty(factory);
			}
			it = this->FactoryRuntimes.erase(it);
			this->InvalidateWorkCache();
			continue;
		}

		++runtime.Elapsed;
		const int duration = std::max(1, runtime.MoveTime);
		const int step = std::min(runtime.Elapsed, duration);
		const double t = static_cast<double>(step) / duration;
		const bool onBridge = unit->OnBridge;

		if (runtime.MoveToExit)
		{
			CoordStruct pos = runtime.StartCoords;
			pos.X += static_cast<int>((runtime.TargetCoords.X - runtime.StartCoords.X) * t);
			pos.Y += static_cast<int>((runtime.TargetCoords.Y - runtime.StartCoords.Y) * t);
			pos.Z += static_cast<int>((runtime.TargetCoords.Z - runtime.StartCoords.Z) * t);
			pos.Z += static_cast<int>(VectorEffect::CalcArcOffsetAt(
				runtime.ArcHeight, runtime.ArcPeakPercent, t));
			unit->SetLocation(pos);
			unit->OnBridge = onBridge;

			if (step < duration)
			{
				++it;
				continue;
			}

			unit->SetLocation(runtime.TargetCoords);
			unit->OnBridge = onBridge;
		}
		else if (step < duration)
		{
			++it;
			continue;
		}

		unit->UpdatePlacement(PlacementType::Put);

		AbstractClass* focus = factory->Focus;
		CellClass* rallyCell = abstract_cast<CellClass*>(focus);
		if (!rallyCell && focus)
		{
			rallyCell = MapClass::Instance->TryGetCellAt(focus->GetCoords());
		}
		if (rallyCell)
		{
			unit->SetFocus(focus);
			unit->SetDestination(rallyCell, true);
			unit->QueueMission(Mission::Move, true);
		}
		if (const SkillTypeData* skillData = SkillTypeRegistry::Get(runtime.SkillId))
		{
			CreateRallyPointAnim(factory, rallyCell, skillData->Factory.RallyPointAnim);
		}

		factory->MarkForRedraw();
		MarkFactoryDirty(factory);
		it = this->FactoryRuntimes.erase(it);
		this->InvalidateWorkCache();
	}
}

void SkillStatus::StopFactoryProduction(uint64_t skillId)
{
	bool changed = false;
	for (auto it = this->FactoryRuntimes.begin(); it != this->FactoryRuntimes.end();)
	{
		if (it->second.SkillId != skillId)
		{
			++it;
			continue;
		}
		if (BuildingClass* factory = FindBuildingById(it->second.FactoryId))
		{
			factory->MarkForRedraw();
			MarkFactoryDirty(factory);
		}
		it = this->FactoryRuntimes.erase(it);
		changed = true;
	}
	if (changed)
	{
		this->InvalidateWorkCache();
	}
}

void SkillStatus::TriggerFactoryDoor(BuildingClass* factory, uint64_t skillId,
	const SkillTypeData* data)
{
	if (!factory || !data)
	{
		return;
	}

	FactoryDoorRuntime oldRuntime{};
	bool hadExisting = false;
	const DWORD factoryId = factory->UniqueID;
	auto existing = this->FactoryDoors.find(factoryId);
	if (existing != this->FactoryDoors.end())
	{
		oldRuntime = existing->second;
		hadExisting = true;
	}

	FactoryDoorRuntime runtime{};
	runtime.FactoryId = factoryId;
	runtime.SkillId = skillId;
	runtime.Elapsed = 0;
	runtime.Duration = std::max(1, data->Factory.DoorTime);
	runtime.Active = true;
	const SkillFactoryDoor door = data->Factory.Door == SkillFactoryDoor::Air
		? SkillFactoryDoor::Air : SkillFactoryDoor::Ground;
	if (door == SkillFactoryDoor::Air)
	{
		runtime.UnderAnim = CreateFactoryDoorAnim(factory, data->Factory.AirUnder);
		runtime.OverAnim = CreateFactoryDoorAnim(factory, data->Factory.AirOver);
	}
	else
	{
		runtime.UnderAnim = CreateFactoryDoorAnim(factory, data->Factory.GroundUnder);
		runtime.OverAnim = CreateFactoryDoorAnim(factory, data->Factory.GroundOver);
	}
	this->FactoryDoors[factoryId] = runtime;
	this->InvalidateWorkCache();
	this->RefreshComponentActivity();
	if (hadExisting)
	{
		StopFactoryDoorAnims(oldRuntime);
	}
	if (data->Factory.HideIdleAnim)
	{
		if (AnimClass* pIdle = factory->GetAnim(BuildingAnimSlot::Idle))
		{
			pIdle->Invisible = true;
		}
	}
	MarkFactoryDirty(factory);
}

void SkillStatus::UpdateFactoryDoors()
{
	for (auto it = this->FactoryDoors.begin(); it != this->FactoryDoors.end();)
	{
		FactoryDoorRuntime& runtime = it->second;
		BuildingClass* factory = FindBuildingById(runtime.FactoryId);
		if (!factory || !factory->IsAlive || factory->InLimbo || !runtime.Active)
		{
			StopFactoryDoorAnims(runtime);
			it = this->FactoryDoors.erase(it);
			this->InvalidateWorkCache();
			continue;
		}

		++runtime.Elapsed;
		if (runtime.Elapsed >= runtime.Duration)
		{
			StopFactoryDoorAnims(runtime);
			if (AnimClass* pIdle = factory->GetAnim(BuildingAnimSlot::Idle))
			{
				pIdle->Invisible = false;
			}
			factory->MarkForRedraw();
			MarkFactoryDirty(factory);
			it = this->FactoryDoors.erase(it);
			this->InvalidateWorkCache();
			continue;
		}
		MarkFactoryDirty(factory);
		++it;
	}
}

bool SkillStatus::ShouldHideFactoryPart(TechnoClass* building, bool bib) const
{
	if (!building)
	{
		return false;
	}
	auto it = this->FactoryDoors.find(building->UniqueID);
	if (it == this->FactoryDoors.end() || !it->second.Active)
	{
		return false;
	}
	const SkillTypeData* data = SkillTypeRegistry::Get(it->second.SkillId);
	if (data && (bib ? data->Factory.HideBib : data->Factory.HideBody))
	{
		return true;
	}
	return false;
}

void SkillStatus::FinalizePlacedProduction(uint64_t skillId)
{
	auto it = this->Productions.find(skillId);
	if (it == this->Productions.end() || it->second.ReadyCount <= 0)
	{
		return;
	}
	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!data)
	{
		return;
	}
	--it->second.ReadyCount;
	if (data->MaxCharges > 0)
	{
		this->ConsumeCharge(data, "place-production");
	}
	if (it->second.ReadyCount > 0)
	{
		it->second.State = SkillProductionState::Ready;
	}
	else
	{
		it->second.ReadyNextSkill = 0;
		it->second.State = SkillProductionState::Idle;
	}
	it->second.Progress = 0;
	it->second.Paid = 0;
	it->second.Balance = it->second.TotalCost;
	this->ReportUiChange(skillId, SkillUiChangeKind::ProductionPlace,
		it->second.ReadyCount + 1, it->second.ReadyCount, "place");
}

void SkillStatus::UpdateFactoryRuntime()
{
	if (!this->FactoryDoors.empty())
	{
		this->UpdateFactoryDoors();
	}
	if (!this->FactoryPendingSpawns.empty())
	{
		this->UpdateFactoryPendingSpawns();
	}
	if (!this->FactoryRuntimes.empty())
	{
		this->UpdateFactoryUnitRuntimes();
	}
}

void SkillStatus::UpdateProductions()
{
	if (!this->pTechno)
	{
		return;
	}
	for (auto& [skillId, prod] : this->Productions)
	{
		SkillTypeData* data = SkillTypeRegistry::Get(skillId);
		if (!data)
		{
			continue;
		}

		if (prod.PendingPlace)
		{
			if (this->IsInRangeForSkill(data, prod.PendingPlaceCell, data->Range, data->MinRange))
			{
				prod.PendingPlace = false;
				this->PlaceProductionAt(skillId, prod.PendingPlaceCell);
			}
			continue;
		}


		if (prod.State == SkillProductionState::OnHoldNoFunds)
		{
			if (prod.Payment == SkillProductionPayment::Upfront)
			{
				const int need = std::max(0, prod.TotalCost - prod.Paid);
				if (need <= 0
					|| (this->pTechno->Owner && this->pTechno->Owner->CanTransactMoney(-need)))
				{
					if (need > 0 && this->pTechno->Owner)
					{
						this->pTechno->Owner->TransactMoney(-need);
					}
					prod.Paid += need;
					prod.Balance = 0;
					prod.State = SkillProductionState::Producing;
					prod.ProducingActive = true;
					this->ReportUiChange(skillId, SkillUiChangeKind::ProductionResume,
						0, 1, "auto-resume");
				}
			}
			else if (prod.Payment == SkillProductionPayment::PerStep && prod.TotalSteps > 0)
			{
				const int base = prod.TotalCost / prod.TotalSteps;
				const int rem = prod.TotalCost % prod.TotalSteps;
				const int step = base + (prod.Progress < rem ? 1 : 0);
				if (step <= 0 || (this->pTechno->Owner && this->pTechno->Owner->CanTransactMoney(-step)))
				{
					prod.State = SkillProductionState::Producing;
					prod.ProducingActive = true;
					this->ReportUiChange(skillId, SkillUiChangeKind::ProductionResume,
						0, 1, "auto-resume");
				}
			}
			continue;
		}

		if (!prod.ProducingActive)
		{
			continue;
		}

		if (prod.Payment == SkillProductionPayment::PerStep && prod.TotalSteps > 0)
		{
			const int base = prod.TotalCost / prod.TotalSteps;
			const int rem = prod.TotalCost % prod.TotalSteps;
			const int step = base + (prod.Progress < rem ? 1 : 0);
			if (step > 0)
			{
				if (!this->pTechno->Owner
					|| !this->pTechno->Owner->CanTransactMoney(-step))
				{
					prod.ProducingActive = false;
					prod.State = SkillProductionState::OnHoldNoFunds;
					this->ReportUiChange(skillId, SkillUiChangeKind::ProductionSuspend,
						1, 0, "no-funds");
					continue;
				}
				this->pTechno->Owner->TransactMoney(-step);
				prod.Paid += step;
				prod.Balance -= step;
			}
		}

		++prod.Progress;
		if (prod.Progress < prod.TotalSteps)
		{
			continue;
		}

		this->ApplyDeferredProductionGrants(data);

		if (data->Type == SkillType::Factory)
		{
			prod.ProducingActive = false;
			prod.State = SkillProductionState::Idle;
			prod.Progress = 0;
			prod.Paid = 0;
			prod.Balance = prod.TotalCost;
			this->StartFactoryProduction(skillId, data, prod);
			continue;
		}

		if (!data->NextSkill.empty())
		{
			const uint64_t nextId = data->GetNextSkillId();
			SkillTypeData* next = SkillTypeRegistry::Get(nextId);
			if (next && data->NextMode == SkillNextMode::Ready)
			{
				this->EnsureRuntime(next);
				prod.ProducingActive = false;
				prod.State = SkillProductionState::Ready;
				prod.ReadyNextSkill = nextId;
				const int oldReady = prod.ReadyCount;
				++prod.ReadyCount;
				this->ReportUiChange(skillId, SkillUiChangeKind::ProductionReady,
					oldReady, prod.ReadyCount, "ready");
							this->PlayEVA("EVA_ConstructionComplete");

								this->StartNextInQueue(data->QueueName);
				continue;
			}

			prod.ProducingActive = false;
			prod.State = SkillProductionState::Idle;
			this->PlayEVA("EVA_ConstructionComplete");
			// Production is only a gate; it must not lend its own auto-cast
			// state to the following skill. The next skill's own runtime
			// decides its targeting mode in ProcessNext.
			this->QueueNext(data, 0,
				CellClass::Coord2Cell(this->pTechno->GetCoords()),
				TargetClass(this->pTechno));

						this->StartNextInQueue(data->QueueName);
			continue;
		}
		if (prod.Mode == SkillProductionMode::Building)
		{
			prod.ProducingActive = false;
			prod.State = SkillProductionState::Ready;
			const int oldReady = prod.ReadyCount;
			++prod.ReadyCount;
			this->ReportUiChange(skillId, SkillUiChangeKind::ProductionReady,
				oldReady, prod.ReadyCount, "building-ready");
			this->PlayEVA("EVA_ConstructionComplete");
			this->StartNextInQueue(data->QueueName);
		}
		else
		{
			prod.ProducingActive = false;
			prod.State = SkillProductionState::Idle;
			this->ReportUiChange(skillId, SkillUiChangeKind::QueueChange,
				1, 0, "effect-complete");
			this->PlayEVA("EVA_ConstructionComplete");
			this->StartCast(data, 0,
				CellClass::Coord2Cell(this->pTechno->GetCoords()),
				TargetClass(this->pTechno), false);

			this->StartNextInQueue(data->QueueName);
		}
	}
}
bool SkillStatus::HasSkill(uint64_t skillId) const
{
	return this->Runtimes.find(skillId) != this->Runtimes.end();
}

bool SkillStatus::HasAnySkill() const
{
	return !this->Runtimes.empty();
}

void SkillStatus::ReportUiChange(uint64_t skillId, SkillUiChangeKind kind,
	int oldValue, int newValue, const char* source, bool structural)
{
	this->InvalidateWorkCache();
	const bool subscribed =
		SkillUIManager::ShouldReport(this->pTechno, skillId);
	const bool selected =
		std::find(SkillUIManager::Instance.SelectedUnits.begin(),
			SkillUIManager::Instance.SelectedUnits.end(), UnitKey(this->pTechno))
			!= SkillUIManager::Instance.SelectedUnits.end();
	if (!subscribed && !selected)
	{
		// No local panel and no global subscription: nothing to report.
		// Structural events may still need to rebuild the global carrier index.
		if (structural)
		{
			SkillUIManager::Instance.RefreshGlobalForUnit(this->pTechno);
		}
		return;
	}
	if (structural)
	{
		SkillUIManager::Instance.RefreshGlobalForUnit(this->pTechno);
	}
	SkillUIManager::EnqueueReport(this->pTechno, skillId,
		oldValue, newValue, structural, source, kind);
}

void SkillStatus::RefreshCostAffordability(bool checkMoney, bool checkCounter,
	bool checkHealth, bool checkAmmo, const std::string& mark,
	int availableMoney, const char* source)
{
	if (!this->pTechno
		|| !SkillUIManager::IsUnitReported(this->pTechno))
	{
		return;
	}
	if (availableMoney < 0 && this->pTechno->Owner)
	{
		availableMoney = this->pTechno->Owner->Available_Money();
	}
	for (auto& [skillId, runtime] : this->Runtimes)
	{
		if (!SkillUIManager::ShouldReport(this->pTechno, skillId))
		{
			continue;
		}
		SkillTypeData* data = runtime.Data
			? runtime.Data : SkillTypeRegistry::Get(skillId);
		if (!data)
		{
			continue;
		}
		bool relevant = false;
		if (checkMoney && data->CostMoney > 0)
		{
			relevant = true;
		}
		if (checkHealth && data->CostHealth > 0)
		{
			relevant = true;
		}
		if (checkAmmo && data->CostAmmo > 0)
		{
			relevant = true;
		}
		if (checkCounter)
		{
			bool usesMark = data->CostCounter == mark;
			for (const std::string& candidate : data->CostCounterMarks)
			{
				usesMark = usesMark || candidate == mark;
			}
			relevant = relevant || usesMark;
		}
		if (!relevant)
		{
			continue;
		}
		const int affordable = this->CanPay(data, true, availableMoney) ? 1 : 0;
		if (runtime.LastCostAffordable < 0)
		{
			runtime.LastCostAffordable = affordable;
			continue;
		}
		if (runtime.LastCostAffordable != affordable)
		{
			this->ReportUiChange(skillId, SkillUiChangeKind::CostChange,
				runtime.LastCostAffordable, affordable, source);
			runtime.LastCostAffordable = affordable;
		}
	}
}

void SkillStatus::CheckCostReports(int availableMoney)
{
	this->RefreshCostAffordability(true, false, true, true, std::string(),
		availableMoney, "cost");
}

void SkillStatus::OnCounterChanged(TechnoClass* unit, const std::string& mark,
	double oldValue, double newValue)
{

	if (!unit || mark.empty())
	{
		return;
	}
	SkillStatus* status = SkillStatus::From(unit);
	if (status)
	{
		status->RefreshCostAffordability(true, true, false, false, mark, -1, "counter");
	}
}

void SkillStatus::OnLogicUpdate(EventSystem* sender, Event e, void* args)
{
	(void)sender;
	(void)e;
	if (args != EventArgsLate)
	{
		return;
	}
	if (SkillUiReport::LimboTimerWatchers.empty())
	{
		return;
	}
	std::vector<DWORD> watchedIds(
		SkillUiReport::LimboTimerWatchers.begin(),
		SkillUiReport::LimboTimerWatchers.end());
	for (DWORD id : watchedIds)
	{
		TechnoClass* unit = SkillUIManager::FindUnitById(id);
		if (!unit || !unit->InLimbo)
		{
			SkillUiReport::LimboTimerWatchers.erase(id);
			if (SkillStatus* status = SkillStatus::From(unit))
			{
				status->IsLimboWatched = false;
			}
			continue;
		}
		if (SkillStatus* status = SkillStatus::From(unit))
		{
			status->ProcessRuntimeRemaining();
			status->RefreshLimboTimerWatcher();
		}
		else
		{
			SkillUiReport::LimboTimerWatchers.erase(id);
		}
	}
}

void SkillStatus::ClearReportCaches()
{
	SkillUiReport::MoneyWatchers.clear();
	SkillUiReport::LimboTimerWatchers.clear();
	g_SkillStatusByTechno.clear();
	g_ActiveActionStatus.clear();
}

void SkillStatus::OnObjectRemoved(TechnoClass* unit)
{
	if (!unit)
	{
		return;
	}
	if (unit->Owner)
	{
		SkillUIManager::NotifyHouseInventoryChanged(unit->Owner);
	}
	SkillUiReport::MoneyWatchers.erase(unit->UniqueID);
	SkillUiReport::LimboTimerWatchers.erase(unit->UniqueID);
	g_ActiveActionStatus.erase(unit);
	g_SkillStatusByTechno.erase(unit);
}

void SkillStatus::OnHealthChanged(TechnoClass* unit, int oldValue, int newValue)
{
	if (!unit || oldValue == newValue)
	{
		return;
	}
	SkillStatus* status = SkillStatus::From(unit);
	if (status && status->Reported)
	{
		status->RefreshCostAffordability(true, false, true, false, std::string(), -1, "health");
	}
}

void SkillStatus::OnAmmoChanged(TechnoClass* unit, int oldValue, int newValue)
{
	if (!unit || oldValue == newValue)
	{
		return;
	}
	SkillStatus* status = SkillStatus::From(unit);
	if (status && status->Reported)
	{
		status->LastKnownAmmo = newValue;
		status->RefreshCostAffordability(true, false, false, true, std::string(), -1, "ammo");
	}
}

void SkillStatus::OnMoneyChanged(HouseClass* house, int oldValue, int newValue)
{
	if (!house || oldValue == newValue || SkillUiReport::MoneyWatchers.empty()
		|| !TechnoClass::Array)
	{
		return;
	}
	for (DWORD watcherId : SkillUiReport::MoneyWatchers)
	{
		TechnoClass* unit = FindTechnoById(watcherId);
		if (!unit || unit->Owner != house)
		{
			continue;
		}
		TechnoExt::ExtData* ext = TechnoExt::ExtMap.Find(unit);
		SkillStatus* status = ext ? ext->GetScript<SkillStatus>() : nullptr;
		if (status)
		{
			status->CheckCostReports(newValue);
		}
	}
}

void SkillStatus::UpdateCostWatchers()
{
	bool needsMoney = false;
	this->Reported = SkillUIManager::IsUnitReported(this->pTechno);
	if (this->Reported)
	{
		for (const auto& [skillId, runtime] : this->Runtimes)
		{
			if (!SkillUIManager::ShouldReport(this->pTechno, skillId))
			{
				continue;
			}
			const SkillTypeData* data = runtime.Data
				? runtime.Data : SkillTypeRegistry::Get(skillId);
			if (data && data->CostMoney > 0)
			{
				needsMoney = true;
				break;
			}
		}
	}
	if (needsMoney)
	{
		SkillUiReport::MoneyWatchers.insert(this->pTechno->UniqueID);
	}
	else
	{
		SkillUiReport::MoneyWatchers.erase(this->pTechno->UniqueID);
	}
}

bool SkillStatus::GrantSkill(const std::string& skill)
{
	this->EnsureBusinessInitialized();
	SkillTypeData* data = SkillTypeRegistry::GetOrRegister(skill);
	if (!data)
	{
		return false;
	}
	if (this->Runtimes.find(data->Id) == this->Runtimes.end())
	{
		SkillRuntime runtime = this->MakeRuntime(
			data, static_cast<int>(this->Runtimes.size()));
		this->Runtimes[data->Id] = runtime;
		if (runtime.AutoCastEnabled)
		{
			++this->AutoCastEnabledCount;
		}
		this->RefreshComponentActivity();
		if (this->pTechno)
		{
			SkillUIManager::RegisterGlobalUnit(this->pTechno);
		}
		this->ReportUiChange(data->Id, SkillUiChangeKind::SkillGrant,
			0, 1, "grant-skill", true);
	}
	this->UpdateCostWatchers();
	this->RefreshLimboTimerWatcher();
	return true;
}

bool SkillStatus::GrantCommandSet(const std::string& commandSet)
{
	if (commandSet.empty())
	{
		return false;
	}
	this->EnsureBusinessInitialized();
	CommandSetRegistry::GetOrRegister(commandSet);
	if (std::find(this->GrantedCommandSets.begin(), this->GrantedCommandSets.end(), commandSet)
		== this->GrantedCommandSets.end())
	{
		this->GrantedCommandSets.push_back(commandSet);
		this->RefreshComponentActivity();
		if (this->pTechno)
		{
			SkillUIManager::RegisterGlobalUnit(this->pTechno);
		}
		this->ReportUiChange(0, SkillUiChangeKind::RequirementChange,
			0, 1, "grant-command-set", true);
		SkillUIManager::NotifyUnitAvailabilityChanged(this->pTechno,
			SkillAvailabilityChangeReason::CommandSet);
	}
	return true;
}

bool SkillStatus::RevokeCommandSet(const std::string& commandSet)
{
	const auto it = std::find(this->GrantedCommandSets.begin(), this->GrantedCommandSets.end(), commandSet);
	if (it == this->GrantedCommandSets.end())
	{
		return false;
	}
	this->GrantedCommandSets.erase(it);
	this->RefreshComponentActivity();
	this->ReportUiChange(0, SkillUiChangeKind::RequirementChange,
		1, 0, "revoke-command-set", true);
	SkillUIManager::NotifyUnitAvailabilityChanged(this->pTechno,
		SkillAvailabilityChangeReason::CommandSet);
	return true;
}

bool SkillStatus::RevokeSkill(uint64_t skillId)
{
	this->EnsureBusinessInitialized();
	auto runtimeIt = this->Runtimes.find(skillId);
	const bool existed = runtimeIt != this->Runtimes.end();
	if (existed && runtimeIt->second.AutoCastEnabled
		&& this->AutoCastEnabledCount > 0)
	{
		--this->AutoCastEnabledCount;
	}
	if (existed)
	{
		this->Runtimes.erase(runtimeIt);
	}
	this->Productions.erase(skillId);
	for (auto it = this->ProductionQueues.begin(); it != this->ProductionQueues.end();)
	{
		auto& queue = it->second;
		queue.erase(std::remove(queue.begin(), queue.end(), skillId), queue.end());
		it = queue.empty() ? this->ProductionQueues.erase(it) : std::next(it);
	}
	if (this->Pending.Active && this->Pending.SkillId == skillId)
	{
		this->CancelPendingCast();
	}
	if (existed)
	{
		this->ReportUiChange(skillId, SkillUiChangeKind::SkillRevoke,
			1, 0, "revoke-skill", true);
	}
	this->UpdateCostWatchers();
	this->RefreshLimboTimerWatcher();
	this->RefreshComponentActivity();
	return existed;
}

bool SkillStatus::RestoreSkill(uint64_t skillId, const SkillRuntime& runtime)
{
	this->EnsureBusinessInitialized();
	auto old = this->Runtimes.find(skillId);
	if (old != this->Runtimes.end() && old->second.AutoCastEnabled
		&& this->AutoCastEnabledCount > 0)
	{
		--this->AutoCastEnabledCount;
	}
	this->Runtimes[skillId] = runtime;
	if (SkillRuntime* restored = this->GetRuntime(skillId))
	{
		restored->Data = SkillTypeRegistry::Get(skillId);
	}
	if (runtime.AutoCastEnabled)
	{
		++this->AutoCastEnabledCount;
	}
	this->RefreshComponentActivity();
	if (this->pTechno)
	{
		SkillUIManager::RegisterGlobalUnit(this->pTechno);
	}
	this->ReportUiChange(skillId, SkillUiChangeKind::SkillGrant,
		0, 1, "restore-skill", true);
	this->UpdateCostWatchers();
	this->RefreshLimboTimerWatcher();
	return true;
}

int SkillStatus::CountBaseSkillInstances(uint64_t skillId)
{
	if (!this->pTechno || !this->pTechno->GetTechnoType())
	{
		return 0;
	}
	TechnoTypeExt::TypeData* typeData =
		GetTypeData<TechnoTypeExt, TechnoTypeExt::TypeData>(this->pTechno->GetTechnoType());
	if (!typeData)
	{
		return 0;
	}
	int count = 0;
	for (const std::string& id : typeData->Skills)
	{
		if (SkillTypeRegistry::GetId(id) == skillId)
		{
			++count;
		}
	}
	return count;
}

bool SkillStatus::HasBaseSkill(uint64_t skillId)
{
	return this->CountBaseSkillInstances(skillId) > 0;
}

bool SkillStatus::AddSkillInstance(const std::string& skill,
	SkillChannelSource source, DWORD sourceUnitId,
	const std::string& sourceEffectId, int slotHint)
{
	this->EnsureBusinessInitialized();
	SkillTypeData* data = SkillTypeRegistry::GetOrRegister(skill);
	if (!data)
	{
		return false;
	}

	const int resolvedSlot = slotHint >= 0
		? slotHint : static_cast<int>(this->Runtimes.size());
	auto it = this->Runtimes.find(data->Id);
	if (it == this->Runtimes.end())
	{
		SkillRuntime runtime = this->MakeRuntime(
			data, static_cast<int>(this->Runtimes.size()));
		runtime.Source = source;
		runtime.SourceUnitId = sourceUnitId;
		runtime.SourceEffectId = sourceEffectId;
		runtime.SlotHint = resolvedSlot;
		if (sourceUnitId != 0 && data->AutoCastInterval > 1)
		{
			runtime.AutoCastTimer = static_cast<int>(
				sourceUnitId % static_cast<DWORD>(data->AutoCastInterval));
		}
		const bool autoOn = runtime.AutoCastEnabled;
		this->Runtimes[data->Id] = std::move(runtime);
		if (autoOn)
		{
			++this->AutoCastEnabledCount;
		}
		this->InvalidateWorkCache();
		this->RefreshComponentActivity();
		if (this->pTechno)
		{
			SkillUIManager::RegisterGlobalUnit(this->pTechno);
		}
		this->ReportUiChange(data->Id, SkillUiChangeKind::SkillGrant,
			0, 1, "add-skill-instance", true);
	}
	else
	{
		SkillRuntime& runtime = it->second;
		const int oldCount = runtime.InstanceCount();
		runtime.ExtraChannels.push_back(this->MakeExtraChannel(
			data, source, sourceUnitId, sourceEffectId,
			slotHint >= 0 ? slotHint : oldCount, oldCount));
		this->InvalidateWorkCache();
		this->RefreshComponentActivity();
		this->ReportUiChange(data->Id, SkillUiChangeKind::ChargeGain,
			oldCount, runtime.InstanceCount(), "stack-skill-instance", false);
	}
	this->UpdateCostWatchers();
	this->RefreshLimboTimerWatcher();
	return true;
}

bool SkillStatus::RemoveSkillInstancesBySourceUnit(DWORD sourceUnitId)
{
	if (!sourceUnitId || this->Runtimes.empty())
	{
		return false;
	}
	bool changed = false;
	std::vector<uint64_t> toRevoke{};
	std::vector<uint64_t> toRefresh{};
	for (auto& [skillId, runtime] : this->Runtimes)
	{
		const size_t beforeExtra = runtime.ExtraChannels.size();
		runtime.ExtraChannels.erase(
			std::remove_if(runtime.ExtraChannels.begin(), runtime.ExtraChannels.end(),
				[sourceUnitId](const SkillRuntimeChannel& ch)
				{
					return ch.SourceUnitId == sourceUnitId;
				}),
			runtime.ExtraChannels.end());
		bool touched = runtime.ExtraChannels.size() != beforeExtra;
		if (runtime.SourceUnitId == sourceUnitId)
		{
			touched = true;
			if (!runtime.ExtraChannels.empty())
			{
				const SkillRuntimeChannel promoted = runtime.ExtraChannels.front();
				runtime.ExtraChannels.erase(runtime.ExtraChannels.begin());
				runtime.Source = promoted.Source;
				runtime.SourceUnitId = promoted.SourceUnitId;
				runtime.SourceEffectId = promoted.SourceEffectId;
				runtime.SlotHint = promoted.SlotHint;
				runtime.Cooldown = promoted.Cooldown;
				runtime.ChargeCount = promoted.ChargeCount;
				runtime.RechargeTimer = promoted.RechargeTimer;
				runtime.AutoCastTimer = promoted.AutoCastTimer;
				toRefresh.push_back(skillId);
			}
			else
			{
				toRevoke.push_back(skillId);
			}
		}
		else if (touched)
		{
			toRefresh.push_back(skillId);
		}
		changed = changed || touched;
	}
	for (uint64_t skillId : toRevoke)
	{
		this->RevokeSkill(skillId);
	}
	for (uint64_t skillId : toRefresh)
	{
		this->ReportUiChange(skillId, SkillUiChangeKind::ChargeChange,
			1, 0, "remove-unit-skill-instance", false);
	}
	if (changed)
	{
		this->InvalidateWorkCache();
		this->UpdateCostWatchers();
		this->RefreshLimboTimerWatcher();
		this->RefreshComponentActivity();
	}
	return changed;
}

void SkillStatus::RemoveSkillInstancesByChannelSource(SkillChannelSource source)
{
	if (this->Runtimes.empty())
	{
		return;
	}
	std::vector<uint64_t> toRevoke{};
	std::vector<uint64_t> toRefresh{};
	bool changed = false;
	for (auto& [skillId, runtime] : this->Runtimes)
	{
		const size_t beforeExtra = runtime.ExtraChannels.size();
		runtime.ExtraChannels.erase(
			std::remove_if(runtime.ExtraChannels.begin(), runtime.ExtraChannels.end(),
				[source](const SkillRuntimeChannel& ch)
				{
					return ch.Source == source;
				}),
			runtime.ExtraChannels.end());
		bool touched = runtime.ExtraChannels.size() != beforeExtra;
		if (runtime.Source == source)
		{
			touched = true;
			if (!runtime.ExtraChannels.empty())
			{
				const SkillRuntimeChannel promoted = runtime.ExtraChannels.front();
				runtime.ExtraChannels.erase(runtime.ExtraChannels.begin());
				runtime.Source = promoted.Source;
				runtime.SourceUnitId = promoted.SourceUnitId;
				runtime.SourceEffectId = promoted.SourceEffectId;
				runtime.SlotHint = promoted.SlotHint;
				runtime.Cooldown = promoted.Cooldown;
				runtime.ChargeCount = promoted.ChargeCount;
				runtime.RechargeTimer = promoted.RechargeTimer;
				runtime.AutoCastTimer = promoted.AutoCastTimer;
				toRefresh.push_back(skillId);
			}
			else
			{
				toRevoke.push_back(skillId);
			}
		}
		else if (touched)
		{
			toRefresh.push_back(skillId);
		}
		changed = changed || touched;
	}
	for (uint64_t skillId : toRevoke)
	{
		this->RevokeSkill(skillId);
	}
	for (uint64_t skillId : toRefresh)
	{
		this->ReportUiChange(skillId, SkillUiChangeKind::ChargeChange,
			1, 0, "remove-source-skill-instance", false);
	}
	if (changed)
	{
		this->InvalidateWorkCache();
		this->UpdateCostWatchers();
		this->RefreshLimboTimerWatcher();
		this->RefreshComponentActivity();
	}
}

bool SkillStatus::OccupantSuppressesNativeFire(const BuildingClass* building,
	const InfantryClass* occupant)
{
	if (!building || !occupant || !occupant->UniqueID)
	{
		return false;
	}
	// Suppress native OccupyWeapon only when this occupant really owns a skill
	// channel on the building; an invalid Occupy.Skills list must not disarm it.
	const SkillStatus* status = SkillStatus::From(building);
	if (!status)
	{
		return false;
	}
	if (status->MembersDirty && occupant->Type)
	{
		// Channels are re-derived next update; until then trust the configuration so
		// a fresh garrison never gets one frame of native OccupyWeapon fire.
		if (const TechnoTypeExt::TypeData* td =
			GetTypeData<TechnoTypeExt, TechnoTypeExt::TypeData>(occupant->Type))
		{
			if (!td->OccupySkills.empty() || !td->OccupyEliteSkills.empty())
			{
				return true;
			}
		}
	}
	for (const auto& [skillId, runtime] : status->Runtimes)
	{
		(void)skillId;
		if (runtime.Source == SkillChannelSource::Occupant
			&& runtime.SourceUnitId == occupant->UniqueID)
		{
			return true;
		}
		for (const SkillRuntimeChannel& ch : runtime.ExtraChannels)
		{
			if (ch.Source == SkillChannelSource::Occupant
				&& ch.SourceUnitId == occupant->UniqueID)
			{
				return true;
			}
		}
	}
	return false;
}

bool SkillStatus::BuildingHasAnyNativeFireOccupant(const BuildingClass* building)
{
	if (!building)
	{
		return false;
	}
	for (int i = 0; i < building->Occupants.Count; ++i)
	{
		const InfantryClass* occ = building->Occupants.Items[i];
		if (occ && !OccupantSuppressesNativeFire(building, occ))
		{
			return true;
		}
	}
	return false;
}

void SkillStatus::SyncOccupantSkillInstances(BuildingClass* building)
{
	if (!building)
	{
		return;
	}
	this->EnsureBusinessInitialized();
	std::vector<std::pair<TechnoClass*, int>> members{};
	members.reserve(static_cast<size_t>(std::max(0, building->Occupants.Count)));
	for (int i = 0; i < building->Occupants.Count; ++i)
	{
		if (InfantryClass* occ = building->Occupants.Items[i])
		{
			members.emplace_back(occ, i);
		}
	}
	this->SyncContainerChannels(SkillChannelSource::Occupant, members);
}

void SkillStatus::SyncPassengerSkillInstances()
{
	if (!this->pTechno)
	{
		return;
	}
	this->EnsureBusinessInitialized();
	std::vector<std::pair<TechnoClass*, int>> members{};
	int index = 0;
	for (FootClass* p = this->pTechno->Passengers.FirstPassenger; p;
		p = abstract_cast<FootClass*>(p->NextObject))
	{
		members.emplace_back(p, index++);
	}
	this->SyncContainerChannels(SkillChannelSource::Passenger, members);
}

// Reconciles container-sourced channels with the real member list: drops channels
// of departed members, refreshes slot hints, and (re)builds any member whose
// configured skill set (elite-aware) differs from the channels it currently owns.
void SkillStatus::SyncContainerChannels(SkillChannelSource source,
	const std::vector<std::pair<TechnoClass*, int>>& members)
{
	std::unordered_map<DWORD, int> liveSlot{};
	liveSlot.reserve(members.size());
	for (const auto& [member, slot] : members)
	{
		if (member && member->UniqueID != 0)
		{
			liveSlot[member->UniqueID] = slot;
		}
	}

	std::unordered_map<DWORD, std::vector<uint64_t>> existing{};
	std::vector<DWORD> staleUnits{};
	auto visit = [&](DWORD unitId, uint64_t skillId, int& slotHint)
	{
		auto found = liveSlot.find(unitId);
		if (found == liveSlot.end())
		{
			if (std::find(staleUnits.begin(), staleUnits.end(), unitId) == staleUnits.end())
			{
				staleUnits.push_back(unitId);
			}
			return;
		}
		slotHint = found->second;
		existing[unitId].push_back(skillId);
	};
	for (auto& [skillId, runtime] : this->Runtimes)
	{
		if (runtime.Source == source && runtime.SourceUnitId != 0)
		{
			visit(runtime.SourceUnitId, skillId, runtime.SlotHint);
		}
		for (SkillRuntimeChannel& extra : runtime.ExtraChannels)
		{
			if (extra.Source == source && extra.SourceUnitId != 0)
			{
				visit(extra.SourceUnitId, skillId, extra.SlotHint);
			}
		}
	}
	for (DWORD staleId : staleUnits)
	{
		this->RemoveSkillInstancesBySourceUnit(staleId);
	}

	const bool occupant = source == SkillChannelSource::Occupant;
	for (const auto& [member, slot] : members)
	{
		if (!member || !member->UniqueID || !member->GetTechnoType())
		{
			continue;
		}
		TechnoTypeExt::TypeData* typeData =
			GetTypeData<TechnoTypeExt, TechnoTypeExt::TypeData>(member->GetTechnoType());
		if (!typeData)
		{
			continue;
		}
		const std::vector<std::string>& eliteList = occupant
			? typeData->OccupyEliteSkills : typeData->PassengerEliteSkills;
		const std::vector<std::string>& baseList = occupant
			? typeData->OccupySkills : typeData->PassengerSkills;
		const std::vector<std::string>& skills =
			(member->Veterancy.IsElite() && !eliteList.empty()) ? eliteList : baseList;

		std::vector<uint64_t> desired{};
		for (const std::string& name : skills)
		{
			if (SkillTypeData* d = SkillTypeRegistry::GetOrRegister(name))
			{
				desired.push_back(d->Id);
			}
		}
		std::vector<uint64_t> have{};
		if (auto it = existing.find(member->UniqueID); it != existing.end())
		{
			have = it->second;
		}
		std::sort(desired.begin(), desired.end());
		std::sort(have.begin(), have.end());
		if (desired == have)
		{
			continue;
		}
		if (!have.empty())
		{
			this->RemoveSkillInstancesBySourceUnit(member->UniqueID);
		}
		for (const std::string& name : skills)
		{
			this->AddSkillInstance(name, source, member->UniqueID, {}, slot);
		}
	}
}

void SkillStatus::SyncContainerMembers(TechnoClass* container)
{
	if (!container)
	{
		return;
	}
	SkillStatus* status = SkillStatus::From(container);
	if (!status)
	{
		return;
	}
	if (BuildingClass* building = abstract_cast<BuildingClass*>(container))
	{
		status->SyncOccupantSkillInstances(building);
	}
	status->SyncPassengerSkillInstances();
	SkillUIManager::NotifyContainerMembersChanged(container);
}

// Event-driven (no polling): called when a member's veterancy changes while it is
// carried; re-picks Passenger/Occupy Skills vs *EliteSkills on its container.
void SkillStatus::OnMemberVeterancyChanged(TechnoClass* member)
{
	if (!member)
	{
		return;
	}
	if (TechnoClass* transporter = member->Transporter)
	{
		SkillStatus::SyncContainerMembers(transporter);
		return;
	}
	InfantryClass* infantry = abstract_cast<InfantryClass*>(member);
	if (!infantry || !BuildingClass::Array)
	{
		return;
	}
	// Occupants have no back-pointer to their building; promotions are rare, so a
	// one-off scan here is cheaper than any per-frame bookkeeping.
	for (int b = 0; b < BuildingClass::Array->Count; ++b)
	{
		BuildingClass* building = BuildingClass::Array->GetItem(b);
		if (!building || building->Occupants.Count <= 0)
		{
			continue;
		}
		for (int i = 0; i < building->Occupants.Count; ++i)
		{
			if (building->Occupants.Items[i] == infantry)
			{
				SkillStatus::SyncContainerMembers(building);
				return;
			}
		}
	}
}

// (OnPassengerSkillAttach/Detach removed: ReconcileContainerMembers owns this.)

bool SkillStatus::HasAnyOccupantSkillChannel() const
{
	for (const auto& [skillId, runtime] : this->Runtimes)
	{
		(void)skillId;
		if (runtime.Source == SkillChannelSource::Occupant)
		{
			return true;
		}
		for (const SkillRuntimeChannel& ch : runtime.ExtraChannels)
		{
			if (ch.Source == SkillChannelSource::Occupant)
			{
				return true;
			}
		}
	}
	return false;
}

bool SkillStatus::BuildingHasAnyOccupantSkill(const BuildingClass* building)
{
	if (!building || building->Occupants.Count <= 0)
	{
		return false;
	}
	const SkillStatus* status = SkillStatus::From(building);
	return status && status->HasAnyOccupantSkillChannel();
}

bool SkillStatus::CanOccupantSkillEngageTarget(BuildingClass* building,
	const SkillTypeData* data, AbstractClass* target, bool checkRange, bool forceFire)
{
	if (!building || !building->Owner || !data || !target || data->Type != SkillType::Target)
	{
		return false;
	}
	SkillStatus* status = SkillStatus::From(building);
	if (!status)
	{
		return false;
	}

	CoordStruct targetPos{};
	if (ObjectClass* obj = abstract_cast<ObjectClass*>(target))
	{
		if (obj == building || !obj->IsAlive || obj->InLimbo)
		{
			return false;
		}
		if (const ObjectTypeClass* oType = obj->GetType())
		{
			if (oType->Immune)
			{
				return false;
			}
		}
		targetPos = obj->GetCoords();
		const CellStruct targetCell = CellClass::Coord2Cell(targetPos);
		if (!status->IsCellAllowed(data->Id, targetCell))
		{
			return false;
		}

		if (TechnoClass* techno = abstract_cast<TechnoClass*>(obj))
		{
			if (data->HasBuildingEffect() && !abstract_cast<BuildingClass*>(obj))
			{
				return false;
			}
			const bool airborne = techno->IsInAir();
			if (airborne && !data->AllowAir)
			{
				return false;
			}
			if (!airborne && !data->AllowGroundTarget && !(forceFire && data->AllowGround))
			{
				return false;
			}
			if (!forceFire && !status->IsValidTarget(data->Id, techno))
			{
				return false;
			}
		}
		else
		{
			// Non-Techno ObjectClass (trees / walls / overlays): valid on Ctrl force-fire or AllowGround
			if (!forceFire && !data->AllowGround)
			{
				return false;
			}
			if (data->HasBuildingEffect() || data->HasOwnerTransfer())
			{
				return false;
			}
		}
	}
	else if (CellClass* pCell = abstract_cast<CellClass*>(target))
	{
		if ((!forceFire && !data->AllowGround)
			|| (!data->AllowGround && !data->AllowGroundTarget))
		{
			return false;
		}
		if (data->HasBuildingEffect() || data->HasOwnerTransfer())
		{
			return false;
		}
		if (!status->IsCellAllowed(data->Id, pCell->MapCoords))
		{
			return false;
		}
		targetPos = pCell->GetCoordsWithBridge();
	}
	else
	{
		return false;
	}

	if (checkRange && !data->GlobalRange)
	{
		int rangeCells = data->Range != 0 ? data->Range : data->AutoCastRange;
		if (rangeCells == 0)
		{
			return false;
		}
		if (rangeCells > 0)
		{
			rangeCells += GetBuildingOccupyRangeBonusCells(building);
			const CoordStruct myPos = building->GetCenterCoords();
			const long long dx = static_cast<long long>(targetPos.X) - myPos.X;
			const long long dy = static_cast<long long>(targetPos.Y) - myPos.Y;
			const long long distSq = dx * dx + dy * dy;
			const long long maxLeptons = static_cast<long long>(rangeCells) * 256;
			if (distSq > maxLeptons * maxLeptons)
			{
				return false;
			}
			if (data->MinRange > 0)
			{
				const long long minLeptons = static_cast<long long>(data->MinRange) * 256;
				if (distSq < minLeptons * minLeptons)
				{
					return false;
				}
			}
		}
	}
	return true;
}

bool SkillStatus::CanAnyOccupantSkillEngage(BuildingClass* building,
	AbstractClass* target, bool checkRange, bool forceFire)
{
	if (!building || !target || !building->IsAlive || building->InLimbo
		|| building->Occupants.Count <= 0
		|| building->IsBeingDrained() || building->IsBeingWarpedOut()
		|| building->CurrentMission == Mission::Construction
		|| building->CurrentMission == Mission::Selling
		|| !building->IsPowerOnline())
	{
		return false;
	}
	SkillStatus* status = SkillStatus::From(building);
	if (!status)
	{
		return false;
	}

	for (const auto& [skillId, runtime] : status->Runtimes)
	{
		const bool hasOcc = runtime.Source == SkillChannelSource::Occupant
			|| std::any_of(runtime.ExtraChannels.begin(), runtime.ExtraChannels.end(),
				[](const SkillRuntimeChannel& ch) { return ch.Source == SkillChannelSource::Occupant; });
		if (!hasOcc)
		{
			continue;
		}
		const SkillTypeData* data = runtime.Data
			? runtime.Data : SkillTypeRegistry::Get(skillId);
		if (!data)
		{
			continue;
		}
		if (status->EvaluateAvailabilityRaw(data) != SkillAvailability::Available
			|| !status->CheckPreconditions(data))
		{
			continue;
		}
		if (CanOccupantSkillEngageTarget(building, data, target, checkRange, forceFire))
		{
			return true;
		}
	}
	return false;
}

FireError SkillStatus::EvaluateBuildingOccupantSkillCanFire(
	BuildingClass* building, AbstractClass* target, bool checkRange)
{
	if (!building || !target || !building->IsAlive || building->InLimbo
		|| building->Occupants.Count <= 0
		|| building->IsBeingDrained() || building->IsBeingWarpedOut()
		|| building->CurrentMission == Mission::Construction
		|| building->CurrentMission == Mission::Selling)
	{
		return FireError::ILLEGAL;
	}
	if (!building->IsPowerOnline())
	{
		return FireError::CANT;
	}
	if (ObjectClass* obj = abstract_cast<ObjectClass*>(target))
	{
		if (!obj->IsAlive || obj->InLimbo)
		{
			return FireError::ILLEGAL;
		}
	}
	const bool forceFire = (building->CurrentMission == Mission::Attack);
	if (CanAnyOccupantSkillEngage(building, target, checkRange, forceFire))
	{
		// Keep BuildingClass::Mission_Attack locked onto TarCom without firing
		// a normalized vanilla weapon; ProcessAutoCast fires ready occupant channels.
		return FireError::BUSY;
	}
	if (checkRange && CanAnyOccupantSkillEngage(building, target, false, forceFire))
	{
		return FireError::RANGE;
	}
	return FireError::ILLEGAL;
}

Action SkillStatus::EvaluateBuildingOccupantWhatActionObject(
	BuildingClass* building, ObjectClass* object, bool disallowForce, Action currentAction)
{
	if (!building || !object || object == building
		|| !building->IsOwnedByCurrentPlayer
		|| building->Occupants.Count <= 0
		|| !BuildingHasAnyOccupantSkill(building))
	{
		return currentAction;
	}
	if (currentAction == Action::Attack || currentAction == Action::Self_Deploy
		|| currentAction == Action::ToggleSelect
		|| currentAction == Action::Repair || currentAction == Action::Sell)
	{
		return currentAction;
	}

	const InputManagerClass* input = InputManagerClass::Instance;
	const bool shiftDown = !disallowForce && input && input->IsForceSelectKeyPressed();
	const bool altDown = !disallowForce && input && input->IsForceMoveKeyPressed();
	bool ctrlDown = !disallowForce && (
		(input && input->IsForceFireKeyPressed())
		|| ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0));
	if (shiftDown && !ctrlDown)
	{
		return currentAction;
	}
	if (altDown)
	{
		return currentAction;
	}

	bool isHostileTarget = false;
	if (TechnoClass* targetTechno = abstract_cast<TechnoClass*>(object))
	{
		const TechnoTypeClass* targetType = targetTechno->GetTechnoType();
		if (targetType && targetType->LegalTarget
			&& building->Owner && !building->Owner->IsAlliedWith(targetTechno->Owner))
		{
			const bool disguisedAsAlly = targetTechno->IsDisguisedAs(building->Owner)
				&& !(RulesClass::Instance && RulesClass::Instance->AttackCursorOnDisguise)
				&& !targetTechno->DisguiseBlinkTimer.HasTimeLeft();
			if (!disguisedAsAlly)
			{
				isHostileTarget = true;
			}
		}
	}

	if (!ctrlDown && !isHostileTarget)
	{
		return currentAction;
	}

	if (const ObjectTypeClass* oType = object->GetType())
	{
		if (oType->Immune)
		{
			return ctrlDown ? Action::NoMove : Action::None;
		}
	}

	if (CanAnyOccupantSkillEngage(building, object, true, ctrlDown))
	{
		return Action::Attack;
	}
	if (isHostileTarget || ctrlDown)
	{
		return Action::None;
	}
	return currentAction;
}

Action SkillStatus::EvaluateBuildingOccupantWhatActionCell(
	BuildingClass* building, const CellStruct& cell, bool disallowForce, Action currentAction)
{
	if (!building || !building->IsOwnedByCurrentPlayer
		|| building->Occupants.Count <= 0
		|| currentAction == Action::Attack
		|| !BuildingHasAnyOccupantSkill(building))
	{
		return currentAction;
	}

	const InputManagerClass* input = InputManagerClass::Instance;
	const bool shiftDown = !disallowForce && input && input->IsForceSelectKeyPressed();
	const bool altDown = !disallowForce && input && input->IsForceMoveKeyPressed();
	if (altDown)
	{
		return currentAction;
	}

	CellClass* pCell = MapClass::Instance->TryGetCellAt(cell);
	if (!pCell)
	{
		return currentAction;
	}

	const bool ctrlDown = !disallowForce && !shiftDown && (
		(input && input->IsForceFireKeyPressed())
		|| ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0));

	bool hostileWall = false;
	if (!ctrlDown && !shiftDown && pCell->OverlayTypeIndex >= 0 && building->Owner)
	{
		if (const OverlayTypeClass* ov = OverlayTypeClass::Array->GetItemOrDefault(pCell->OverlayTypeIndex))
		{
			if (ov->Wall && pCell->WallOwnerIndex >= 0)
			{
				HouseClass* wallHouse = HouseClass::Array->GetItemOrDefault(pCell->WallOwnerIndex);
				if (wallHouse && !building->Owner->IsAlliedWith(wallHouse))
				{
					hostileWall = true;
				}
			}
		}
	}

	if (!ctrlDown && !hostileWall)
	{
		return currentAction;
	}

	if (CanAnyOccupantSkillEngage(building, pCell, true, true))
	{
		return Action::Attack;
	}
	return currentAction;
}

namespace
{
	bool MemberHasConfiguredContainerSkills(TechnoClass* member, bool isOccupant)
	{
		if (!member || !member->GetTechnoType())
		{
			return false;
		}
		const TechnoTypeExt::TypeData* td =
			GetTypeData<TechnoTypeExt, TechnoTypeExt::TypeData>(member->GetTechnoType());
		if (!td)
		{
			return false;
		}
		return isOccupant
			? (!td->OccupySkills.empty() || !td->OccupyEliteSkills.empty())
			: (!td->PassengerSkills.empty() || !td->PassengerEliteSkills.empty());
	}

	void PlayLocalEjectFailFeedback(TechnoClass* container)
	{
		if (!container || !container->IsOwnedByCurrentPlayer || !RulesClass::Instance)
		{
			return;
		}
		if (RulesClass::Instance->ScoldSound >= 0)
		{
			VocClass::PlayGlobal(RulesClass::Instance->ScoldSound, 0x2000, 1.0f);
		}
	}

	struct DetachedCargoSnapshot
	{
		ObjectClass* Prev = nullptr;
		ObjectClass* Next = nullptr;
		bool WasTail = false;
	};

	void ClearEjectedPassengerTransportOrder(TechnoClass* container, FootClass* passenger, bool clearTarget)
	{
		if (!passenger)
		{
			return;
		}
		passenger->SendToEachLink(RadioCommand::NotifyUnlink);
		if (container && container->ContainsLink(passenger))
		{
			container->SendCommand(RadioCommand::NotifyUnlink, passenger);
		}
		passenger->SetFocus(nullptr);
		passenger->unknown_5A0 = nullptr;
		passenger->SetDestination(nullptr, true);
		passenger->LastDestination = nullptr;
		passenger->unknown_abstract_array_588.Clear();
		passenger->ClearSomeVector();
		if (clearTarget)
		{
			passenger->SetTarget(nullptr);
		}
	}

	bool DetachSpecificPassengerWithSnapshot(PassengersClass& cargo,
		FootClass* target, DetachedCargoSnapshot& outSnap)
	{
		outSnap = {};
		if (!target || !cargo.FirstPassenger)
		{
			return false;
		}
		ObjectClass* prev = nullptr;
		ObjectClass* cur = cargo.FirstPassenger;
		while (cur && cur != target)
		{
			prev = cur;
			cur = cur->NextObject;
		}
		if (cur != target)
		{
			return false;
		}
		outSnap.Prev = prev;
		outSnap.Next = target->NextObject;
		outSnap.WasTail = (target->NextObject == nullptr);
		if (prev)
		{
			prev->NextObject = target->NextObject;
		}
		else
		{
			cargo.FirstPassenger = abstract_cast<FootClass*>(target->NextObject);
		}
		target->NextObject = nullptr;
		if (cargo.NumPassengers > 0)
		{
			--cargo.NumPassengers;
		}
		return true;
	}

	void RestoreDetachedPassengerSnapshot(PassengersClass& cargo,
		FootClass* target, const DetachedCargoSnapshot& snap)
	{
		if (!target)
		{
			return;
		}
		target->Limbo();
		target->NextObject = snap.Next;
		if (snap.Prev)
		{
			snap.Prev->NextObject = target;
		}
		else
		{
			cargo.FirstPassenger = target;
		}
		++cargo.NumPassengers;
	}

	FootClass* FindTailGunnerPassenger(const PassengersClass& cargo)
	{
		ObjectClass* cur = cargo.FirstPassenger;
		FootClass* last = nullptr;
		while (cur)
		{
			if (FootClass* foot = abstract_cast<FootClass*>(cur))
			{
				last = foot;
			}
			cur = cur->NextObject;
		}
		return last;
	}

	void UpdateTransportGunnerAfterEject(TechnoClass* container,
		FootClass* ejected, bool wasTail)
	{
		FootClass* footTransport = abstract_cast<FootClass*>(container);
		TechnoTypeClass* cType = container ? container->GetTechnoType() : nullptr;
		if (!footTransport || !cType || !cType->Gunner)
		{
			return;
		}
		if (container->Passengers.NumPassengers <= 0 || !container->Passengers.FirstPassenger)
		{
			footTransport->RemoveGunner(ejected);
			return;
		}
		if (wasTail)
		{
			footTransport->RemoveGunner(ejected);
			if (FootClass* nextGunner = FindTailGunnerPassenger(container->Passengers))
			{
				footTransport->ReceiveGunner(nextGunner);
			}
		}
	}

	CellStruct OffsetByFacing8(const CellStruct& origin, int facing8)
	{
		static constexpr short kDx[8]{ 0, 1, 1, 1, 0, -1, -1, -1 };
		static constexpr short kDy[8]{ -1, -1, 0, 1, 1, 1, 0, -1 };
		const int f = ((facing8 % 8) + 8) % 8;
		return CellStruct{
			static_cast<short>(origin.X + kDx[f]),
			static_cast<short>(origin.Y + kDy[f]) };
	}
}

void SkillStatus::OnContainerPassengerAttached(TechnoClass* container, FootClass* passenger)
{
	if (!container || !passenger)
	{
		return;
	}
	// Hook fires before the list is mutated: only flag the container; the next
	// OnUpdate reconciles channels against the real passenger chain.
	if (MemberHasConfiguredContainerSkills(passenger, false))
	{
		SkillStatus::MarkContainerMembersDirty(container);
	}
}

void SkillStatus::OnContainerPassengerDetached(TechnoClass* container, FootClass* passenger)
{
	if (!container || !passenger)
	{
		return;
	}
	if (MemberHasConfiguredContainerSkills(passenger, false))
	{
		SkillStatus::MarkContainerMembersDirty(container);
	}
}

void SkillStatus::OnContainerOccupantEntering(BuildingClass* building, InfantryClass* occupant)
{
	if (!building || !occupant || !occupant->Type || !occupant->UniqueID)
	{
		return;
	}
	if (MemberHasConfiguredContainerSkills(occupant, true))
	{
		SkillStatus::MarkContainerMembersDirty(building);
	}
}

void SkillStatus::MarkContainerMembersDirty(TechnoClass* container)
{
	if (SkillStatus* status = SkillStatus::From(container))
	{
		status->MembersDirty = true;
		// Components without skills are deactivated (no OnUpdate); wake it so the
		// reconcile actually runs.
		status->Activate();
	}
}

// Single mutator for container-sourced channels: rebuild them from the real
// occupant list / passenger chain. Hooks only flag the container as dirty.
void SkillStatus::ReconcileContainerMembers()
{
	this->MembersDirty = false;
	if (!this->pTechno)
	{
		return;
	}
	if (BuildingClass* building = abstract_cast<BuildingClass*>(this->pTechno))
	{
		this->SyncOccupantSkillInstances(building);
	}
	this->SyncPassengerSkillInstances();
}

bool SkillStatus::EjectContainerMember(TechnoClass* container, TechnoClass* member, bool isOccupant)
{
	if (!container || !member || !container->IsAlive || container->InLimbo || !member->IsAlive)
	{
		return false;
	}

	if (isOccupant)
	{
		BuildingClass* building = abstract_cast<BuildingClass*>(container);
		InfantryClass* occupant = abstract_cast<InfantryClass*>(member);
		if (!building || !building->Type || !occupant)
		{
			return false;
		}
		int occIndex = -1;
		for (int i = 0; i < building->Occupants.Count; ++i)
		{
			if (building->Occupants.Items[i] == occupant)
			{
				occIndex = i;
				break;
			}
		}
		if (occIndex < 0)
		{
			return false;
		}

		const CellStruct baseCell = building->GetMapCoords();
		const int width = std::max(1, static_cast<int>(building->Type->GetFoundationWidth()));
		const int height = std::max(1, static_cast<int>(building->Type->GetFoundationHeight(false)));
		CellClass* exitCell = nullptr;
		auto tryPerimeterCell = [&](short x, short y) -> bool
		{
			CellClass* candidate = MapClass::Instance->TryGetCellAt(CellStruct{ x, y });
			if (!candidate)
			{
				return false;
			}
			if (occupant->IsCellOccupied(candidate, -1, -1, nullptr, true) == Move::OK)
			{
				exitCell = candidate;
				return true;
			}
			return false;
		};

		// Exact perimeter walk matching retail BuildingClass::EvacuateOccupants (0x457DE0)
		for (int y = baseCell.Y + height; y >= baseCell.Y && !exitCell; --y)
		{
			tryPerimeterCell(static_cast<short>(baseCell.X + width), static_cast<short>(y));
		}
		for (int x = baseCell.X + width - 1; x >= baseCell.X && !exitCell; --x)
		{
			tryPerimeterCell(static_cast<short>(x), static_cast<short>(baseCell.Y + height));
		}
		for (int x = baseCell.X - 1; x < baseCell.X + width && !exitCell; ++x)
		{
			tryPerimeterCell(static_cast<short>(x), static_cast<short>(baseCell.Y - 1));
		}
		for (int y = baseCell.Y - 1; y < baseCell.Y + height && !exitCell; ++y)
		{
			tryPerimeterCell(static_cast<short>(baseCell.X - 1), static_cast<short>(y));
		}

		if (!exitCell)
		{
			PlayLocalEjectFailFeedback(building);
			return false;
		}

		const CoordStruct spawnSpot = MapClass::PickInfantrySublocation(
			exitCell->GetCoordsWithBridge(), false);
		++Unsorted::ScenarioInit;
		const bool unlimboed = occupant->Unlimbo(spawnSpot, DirType::North);
		--Unsorted::ScenarioInit;
		if (!unlimboed)
		{
			occupant->Limbo();
			PlayLocalEjectFailFeedback(building);
			return false;
		}

		building->Occupants.RemoveItem(occIndex);
		if (occIndex < building->FiringOccupantIndex)
		{
			--building->FiringOccupantIndex;
		}
		if (building->FiringOccupantIndex >= building->Occupants.Count
			|| building->FiringOccupantIndex < 0)
		{
			building->FiringOccupantIndex = 0;
		}
		if (occupant->Owner && occupant->Owner->IsControlledByHuman())
		{
			occupant->ShouldGarrisonStructure = false;
			occupant->ShouldEnterOccupiable = false;
		}
		occupant->SetTarget(nullptr);
		occupant->Scatter(building->GetCenterCoords(), true, true);

		if (SkillStatus* bldStatus = SkillStatus::From(building))
		{
			bldStatus->SyncOccupantSkillInstances(building);
		}
		// Retail garrison state / civilian abandon check (0x458200) & cell threat update (0x70F6E0)
		if (CellClass* bldCell = building->GetCell())
		{
			building->UpdateThreatInCell(bldCell);
		}
		reinterpret_cast<void(__thiscall*)(BuildingClass*)>(0x458200)(building);
		building->UpdatePlacement(PlacementType::Redraw);
		SkillUIManager::NotifyContainerMembersChanged(building);
		return true;
	}

	// PassengersClass ejection (ground/naval stationary or moving, or airborne paradrop)
	FootClass* passenger = abstract_cast<FootClass*>(member);
	if (!passenger)
	{
		return false;
	}
	DetachedCargoSnapshot snapshot{};
	if (!DetachSpecificPassengerWithSnapshot(container->Passengers, passenger, snapshot))
	{
		return false;
	}

	TechnoTypeClass* containerType = container->GetTechnoType();
	const bool isAirborne = container->IsInAir() || container->GetHeight() > 0;
	if (isAirborne)
	{
		const CoordStruct dropCoord = container->GetCoords();
		if (!passenger->SpawnParachuted(dropCoord))
		{
			RestoreDetachedPassengerSnapshot(container->Passengers, passenger, snapshot);
			PlayLocalEjectFailFeedback(container);
			return false;
		}

		if (containerType && containerType->OpenTopped)
		{
			container->ExitedOpenTopped(passenger);
		}
		passenger->Transporter = nullptr;
		UpdateTransportGunnerAfterEject(container, passenger, snapshot.WasTail);
		if (containerType && containerType->LeaveTransportSound >= 0)
		{
			VocClass::PlayIndexAtPos(containerType->LeaveTransportSound, dropCoord);
		}
		ClearEjectedPassengerTransportOrder(container, passenger, true);
		passenger->ForceMission(Mission::Guard);
		passenger->QueueMission(Mission::Guard, false);
		SkillStatus::SyncContainerMembers(container);
		SkillUIManager::NotifyContainerMembersChanged(container);
		return true;
	}

	// Ground / naval ejection (works both stationary and while moving)
	const CellStruct centerCell = container->GetMapCoords();
	const int containerLevel = container->GetCellLevel();
	const int rearFacing8 = ((static_cast<int>(container->PrimaryFacing.Current().Raw) >> 13) + 4) & 7;
	CellClass* chosenNearCell = nullptr;
	CellClass* chosenMoveCell = nullptr;
	int chosenFacing8 = rearFacing8;

	for (int pass = 0; pass < 2 && !chosenNearCell; ++pass)
	{
		const bool preferFar = (pass == 0);
		for (int attempt = 0; attempt < 8; ++attempt)
		{
			const int facing8 = (rearFacing8 + attempt) & 7;
			const CellStruct nearCoords = OffsetByFacing8(centerCell, facing8);
			const CellStruct farCoords = OffsetByFacing8(nearCoords, facing8);
			CellClass* nearCell = MapClass::Instance->TryGetCellAt(nearCoords);
			if (!nearCell || nearCell->ContainsBridge())
			{
				continue;
			}
			const bool nearOk = passenger->IsCellOccupied(
				nearCell, facing8, containerLevel, nullptr, true) == Move::OK;
			if (!nearOk)
			{
				continue;
			}
			CellClass* farCell = MapClass::Instance->TryGetCellAt(farCoords);
			const bool farOk = farCell
				&& passenger->IsCellOccupied(farCell, facing8, containerLevel, nullptr, true) == Move::OK;
			if (preferFar && !farOk)
			{
				continue;
			}
			chosenNearCell = nearCell;
			chosenMoveCell = (preferFar && farCell) ? farCell : nearCell;
			chosenFacing8 = facing8;
			break;
		}
	}

	if (!chosenNearCell)
	{
		RestoreDetachedPassengerSnapshot(container->Passengers, passenger, snapshot);
		PlayLocalEjectFailFeedback(container);
		return false;
	}

	CoordStruct spawnPos = chosenNearCell->GetCoordsWithBridge();
	if (passenger->WhatAmI() == AbstractType::Infantry)
	{
		spawnPos = MapClass::PickInfantrySublocation(spawnPos, false);
	}
	const DirType exitDir = static_cast<DirType>((chosenFacing8 * 32) & 0xFF);
	++Unsorted::ScenarioInit;
	const bool placed = passenger->Unlimbo(spawnPos, exitDir);
	--Unsorted::ScenarioInit;
	if (!placed)
	{
		RestoreDetachedPassengerSnapshot(container->Passengers, passenger, snapshot);
		PlayLocalEjectFailFeedback(container);
		return false;
	}

	if (BuildingClass* absorbBld = abstract_cast<BuildingClass*>(container))
	{
		if (absorbBld->Type && absorbBld->Type->InfantryAbsorb)
		{
			if (InfantryClass* inf = abstract_cast<InfantryClass*>(passenger))
			{
				if (RulesClass::Instance && RulesClass::Instance->LeaveBioReactorSound >= 0)
				{
					VocClass::PlayIndexAtPos(
						RulesClass::Instance->LeaveBioReactorSound, absorbBld->GetCenterCoords());
				}
				if (inf->Owner && inf->Owner->IsControlledByHuman())
				{
					inf->ShouldEnterAbsorber = false;
				}
				inf->Absorbed = false;
			}
			if (absorbBld->Owner)
			{
				absorbBld->Owner->RecheckPower = true;
			}
		}
	}

	const bool clearEnemyOpenTopTarget = containerType
		&& containerType->OpenTopped
		&& container->Owner != passenger->Owner;
	if (containerType && containerType->OpenTopped)
	{
		container->ExitedOpenTopped(passenger);
	}
	passenger->Transporter = nullptr;
	UpdateTransportGunnerAfterEject(container, passenger, snapshot.WasTail);
	if (containerType && containerType->LeaveTransportSound >= 0)
	{
		VocClass::PlayIndexAtPos(containerType->LeaveTransportSound, container->GetCoords());
	}
	ClearEjectedPassengerTransportOrder(container, passenger, clearEnemyOpenTopTarget);
	passenger->ForceMission(Mission::Move);
	passenger->QueueMission(Mission::Move, false);
	passenger->SetDestination(chosenMoveCell ? chosenMoveCell : chosenNearCell, true);
	SkillStatus::SyncContainerMembers(container);
	SkillUIManager::NotifyContainerMembersChanged(container);
	return true;
}

bool SkillStatus::HasBaseCommandSet(const std::string& commandSet)
{
	if (!this->pTechno || !this->pTechno->GetTechnoType())
	{
		return false;
	}
	TechnoTypeExt::TypeData* typeData = GetTypeData<TechnoTypeExt, TechnoTypeExt::TypeData>(this->pTechno->GetTechnoType());
	if (!typeData)
	{
		return false;
	}
	for (const std::string& id : typeData->CommandSets)
	{
		if (uppercase(id) == uppercase(commandSet))
		{
			return true;
		}
	}
	return false;
}

void SkillStatus::RecomputeSkillEffectStack(uint64_t skillId)
{
	int expectedBase = this->CountBaseSkillInstances(skillId);
	std::vector<std::string> activeEffectGrants{};
	const auto stack = this->SkillEffectStacks.find(skillId);
	if (stack != this->SkillEffectStacks.end())
	{
		for (const SkillEffectStackEntry& entry : stack->second)
		{
			if (entry.Operation == SkillEffectStackOperation::Remove)
			{
				expectedBase = 0;
				activeEffectGrants.clear();
			}
			else
			{
				activeEffectGrants.push_back(entry.OwnerInstanceId);
			}
		}
	}

	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!data)
	{
		return;
	}

	SkillRuntime* runtime = this->GetRuntime(skillId);
	if (!runtime)
	{
		for (int i = 0; i < expectedBase; ++i)
		{
			this->AddSkillInstance(data->ID, SkillChannelSource::Base, 0, {}, i);
		}
		int slotIdx = expectedBase;
		for (const std::string& effectOwner : activeEffectGrants)
		{
			this->AddSkillInstance(data->ID, SkillChannelSource::Effect, 0, effectOwner, slotIdx++);
		}
		return;
	}

	std::vector<SkillRuntimeChannel> kept{};
	auto toChannel = [](const SkillRuntime& rt) -> SkillRuntimeChannel
	{
		SkillRuntimeChannel ch{};
		ch.Source = rt.Source;
		ch.SourceUnitId = rt.SourceUnitId;
		ch.SourceEffectId = rt.SourceEffectId;
		ch.SlotHint = rt.SlotHint;
		ch.Cooldown = rt.Cooldown;
		ch.ChargeCount = rt.ChargeCount;
		ch.RechargeTimer = rt.RechargeTimer;
		ch.AutoCastTimer = rt.AutoCastTimer;
		return ch;
	};
	std::vector<SkillRuntimeChannel> allChannels{};
	allChannels.reserve(static_cast<size_t>(runtime->InstanceCount()));
	allChannels.push_back(toChannel(*runtime));
	for (const SkillRuntimeChannel& extra : runtime->ExtraChannels)
	{
		allChannels.push_back(extra);
	}

	int keptBase = 0;
	std::vector<std::string> remainingEffects = activeEffectGrants;
	for (const SkillRuntimeChannel& ch : allChannels)
	{
		if (ch.Source == SkillChannelSource::Base)
		{
			if (keptBase < expectedBase)
			{
				kept.push_back(ch);
				++keptBase;
			}
		}
		else if (ch.Source == SkillChannelSource::Effect)
		{
			auto match = std::find(remainingEffects.begin(), remainingEffects.end(),
				ch.SourceEffectId);
			if (match != remainingEffects.end())
			{
				kept.push_back(ch);
				remainingEffects.erase(match);
			}
		}
		else
		{
			kept.push_back(ch);
		}
	}

	while (keptBase < expectedBase)
	{
		kept.push_back(this->MakeExtraChannel(
			data, SkillChannelSource::Base, 0, {},
			static_cast<int>(kept.size()), static_cast<int>(kept.size())));
		++keptBase;
	}
	for (const std::string& effectOwner : remainingEffects)
	{
		kept.push_back(this->MakeExtraChannel(
			data, SkillChannelSource::Effect, 0, effectOwner,
			static_cast<int>(kept.size()), static_cast<int>(kept.size())));
	}

	if (kept.empty())
	{
		this->RevokeSkill(skillId);
		return;
	}

	const int oldCount = runtime->InstanceCount();
	const SkillRuntimeChannel& first = kept.front();
	runtime->Source = first.Source;
	runtime->SourceUnitId = first.SourceUnitId;
	runtime->SourceEffectId = first.SourceEffectId;
	runtime->SlotHint = first.SlotHint;
	runtime->Cooldown = first.Cooldown;
	runtime->ChargeCount = first.ChargeCount;
	runtime->RechargeTimer = first.RechargeTimer;
	runtime->AutoCastTimer = first.AutoCastTimer;
	runtime->ExtraChannels.assign(kept.begin() + 1, kept.end());

	const int newCount = runtime->InstanceCount();
	if (newCount != oldCount)
	{
		this->InvalidateWorkCache();
		this->UpdateCostWatchers();
		this->RefreshLimboTimerWatcher();
		this->RefreshComponentActivity();
		this->ReportUiChange(skillId,
			newCount > oldCount ? SkillUiChangeKind::ChargeGain : SkillUiChangeKind::ChargeChange,
			oldCount, newCount, "recompute-skill-stack", false);
	}
}

void SkillStatus::RecomputeCommandSetEffectStack(const std::string& commandSet)
{
	const std::string key = uppercase(commandSet);
	const auto stack = this->CommandSetEffectStacks.find(key);
	const bool hasTemporaryGrant = stack != this->CommandSetEffectStacks.end()
		&& !stack->second.empty();
	const bool expectedDynamic = hasTemporaryGrant && !this->HasBaseCommandSet(commandSet);
	const bool currentDynamic = std::find(this->GrantedCommandSets.begin(),
		this->GrantedCommandSets.end(), commandSet) != this->GrantedCommandSets.end();
	if (expectedDynamic == currentDynamic)
	{
		return;
	}
	if (expectedDynamic)
	{
		this->GrantCommandSet(commandSet);
	}
	else
	{
		this->RevokeCommandSet(commandSet);
	}
}

void SkillStatus::PushSkillEffectGrant(const std::string& ownerInstanceId, uint64_t skillId, bool remove)
{
	if (ownerInstanceId.empty() || skillId == 0)
	{
		return;
	}
	this->EnsureBusinessInitialized();
	SkillEffectStackEntry entry{};
	entry.OwnerInstanceId = ownerInstanceId;
	entry.Sequence = this->NextEffectStackSequence++;
	entry.SkillId = skillId;
	entry.Operation = remove ? SkillEffectStackOperation::Remove : SkillEffectStackOperation::Grant;
	this->SkillEffectStacks[skillId].push_back(std::move(entry));
	this->RecomputeSkillEffectStack(skillId);
}

void SkillStatus::PushCommandSetEffectGrant(const std::string& ownerInstanceId, const std::string& commandSet)
{
	if (ownerInstanceId.empty() || commandSet.empty())
	{
		return;
	}
	this->EnsureBusinessInitialized();
	// The stack key is case-insensitive, but the command set ID passed to
	// Grant/Revoke must keep the INI section's original spelling.
	CommandSetData* data = CommandSetRegistry::GetOrRegister(commandSet);
	const std::string actual = data ? data->ID : commandSet;
	const std::string key = uppercase(actual);
	CommandSetEffectStackEntry entry{};
	entry.OwnerInstanceId = ownerInstanceId;
	entry.Sequence = this->NextEffectStackSequence++;
	entry.CommandSet = actual;
	this->CommandSetEffectStacks[key].push_back(std::move(entry));
	this->RecomputeCommandSetEffectStack(actual);
}

void SkillStatus::RemoveSkillEffectOperations(const std::string& ownerInstanceId)
{
	if (ownerInstanceId.empty())
	{
		return;
	}
	std::vector<uint64_t> affectedSkills{};
	for (auto it = this->SkillEffectStacks.begin(); it != this->SkillEffectStacks.end();)
	{
		auto& entries = it->second;
		const size_t oldSize = entries.size();
		entries.erase(std::remove_if(entries.begin(), entries.end(),
			[&](const SkillEffectStackEntry& entry)
			{
				return entry.OwnerInstanceId == ownerInstanceId;
			}), entries.end());
		if (entries.size() != oldSize)
		{
			affectedSkills.push_back(it->first);
		}
		it = entries.empty() ? this->SkillEffectStacks.erase(it) : std::next(it);
	}
	std::set<std::string> affectedCommandSets{};
	for (auto it = this->CommandSetEffectStacks.begin(); it != this->CommandSetEffectStacks.end();)
	{
		auto& entries = it->second;
		for (const CommandSetEffectStackEntry& entry : entries)
		{
			if (entry.OwnerInstanceId == ownerInstanceId && !entry.CommandSet.empty())
			{
				affectedCommandSets.insert(entry.CommandSet);
			}
		}
		entries.erase(std::remove_if(entries.begin(), entries.end(),
			[&](const CommandSetEffectStackEntry& entry)
			{
				return entry.OwnerInstanceId == ownerInstanceId;
			}), entries.end());
		it = entries.empty() ? this->CommandSetEffectStacks.erase(it) : std::next(it);
	}
	for (uint64_t skillId : affectedSkills)
	{
		this->RecomputeSkillEffectStack(skillId);
	}
	for (const std::string& commandSet : affectedCommandSets)
	{
		this->RecomputeCommandSetEffectStack(commandSet);
	}
}

void SkillStatus::SetSkillCooldown(uint64_t skillId, int cooldown)
{
	this->EnsureBusinessInitialized();
	SkillRuntime* runtime = this->GetRuntime(skillId);
	if (runtime)
	{
		const int oldValue = runtime->Cooldown;
		const int newValue = std::max(0, cooldown);
		runtime->Cooldown = newValue;
		for (SkillRuntimeChannel& extra : runtime->ExtraChannels)
		{
			extra.Cooldown = newValue;
		}
		if (oldValue != newValue)
		{
			const SkillUiChangeKind kind = newValue <= 0
				? SkillUiChangeKind::CooldownExpire
				: (oldValue <= 0 ? SkillUiChangeKind::CooldownStart
					: SkillUiChangeKind::CooldownChange);
			this->ReportUiChange(skillId, kind, oldValue, newValue, "set-cooldown");
		}
	}
	this->RefreshLimboTimerWatcher();
}

void SkillStatus::SetSkillCharges(uint64_t skillId, int charges)
{
	this->EnsureBusinessInitialized();
	SkillRuntime* runtime = this->GetRuntime(skillId);
	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (runtime && data)
	{
		const int maxCharges = std::max(0, data->MaxCharges);
		const int oldValue = this->GetEffectiveChargeCount(data, *runtime);
		const int newCharges = std::clamp(charges, 0, maxCharges);
		auto applyChannel = [&](int& channelCharges, int& channelRecharge)
		{
			channelCharges = newCharges;
			if (newCharges < maxCharges)
			{
				if (channelRecharge <= 0)
				{
					channelRecharge = data->ChargeTime;
				}
			}
			else
			{
				channelRecharge = 0;
			}
		};
		applyChannel(runtime->ChargeCount, runtime->RechargeTimer);
		for (SkillRuntimeChannel& extra : runtime->ExtraChannels)
		{
			applyChannel(extra.ChargeCount, extra.RechargeTimer);
		}
		const int newValue = this->GetEffectiveChargeCount(data, *runtime);
		if (oldValue != newValue)
		{
			this->ReportUiChange(skillId,
				newValue > oldValue ? SkillUiChangeKind::ChargeGain
					: SkillUiChangeKind::ChargeSpend,
				oldValue, newValue, "set-charges");
		}
	}
	this->RefreshLimboTimerWatcher();
}

const std::vector<std::string>& SkillStatus::GetGrantedCommandSets() const
{
	return this->GrantedCommandSets;
}

SkillRuntime* SkillStatus::GetRuntime(uint64_t skillId)
{
	auto it = this->Runtimes.find(skillId);
	return it == this->Runtimes.end() ? nullptr : &it->second;
}

const std::map<uint64_t, SkillRuntime>& SkillStatus::GetRuntimes() const
{
	return this->Runtimes;
}

AttachEffect* SkillStatus::GetAE()
{
	return GetAEManager<TechnoExt>(this->pTechno);
}

bool SkillStatus::CheckRequirements(const std::vector<std::string>& requireAE, const std::vector<std::string>& requireMark, SkillRequireMode mode)
{
	if (requireAE.empty() && requireMark.empty())
	{
		return true;
	}

	AttachEffect* ae = this->GetAE();
	if (!ae)
	{
		return false;
	}

	if (mode == SkillRequireMode::Any)
	{
		std::vector<std::string> names{};
		std::vector<std::string> marks{};
		ae->GetAENames(names);
		ae->GetMarks(marks);
		return HasAny(requireAE, names) || HasAny(requireMark, marks);
	}

	if (!requireAE.empty())
	{
		std::vector<std::string> names{};
		ae->GetAENames(names);
		if (!AllPresent(requireAE, names))
		{
			return false;
		}
	}

	if (!requireMark.empty())
	{
		std::vector<std::string> marks{};
		ae->GetMarks(marks);
		if (!AllPresent(requireMark, marks))
		{
			return false;
		}
	}

	return true;
}

bool SkillStatus::CheckPreconditions(const SkillTypeData* data)
{
	if (!data)
	{
		return false;
	}

	return this->CheckRequirements(data->RequireAE, data->RequireMark, data->RequireMode);
}

bool SkillStatus::CheckPrerequisites(
	const std::vector<std::vector<std::string>>& lists,
	const std::vector<std::string>& overrides,
	const std::vector<std::string>& negatives)
{
	if (!this->pTechno || !this->pTechno->Owner)
	{
		return false;
	}
	HouseClass* house = this->pTechno->Owner;
	if (lists.empty() && overrides.empty() && negatives.empty())
	{
		return true;
	}
	RulesClass* rules = RulesClass::Instance;
	if (!rules)
	{
		return false;
	}
	auto ownsSpecific = [&](BuildingTypeClass* type) -> bool
	{
		if (!type || !house)
		{
			return false;
		}
		if (type->PowersUpBuilding[0])
		{
			BuildingTypeClass* core = BuildingTypeClass::Find(type->PowersUpBuilding);
			if (!core || house->CountOwnedNow(core) <= 0)
			{
				return false;
			}
			for (BuildingClass* building : house->Buildings)
			{
				if (!building || building->Type != core)
				{
					continue;
				}
				for (BuildingTypeClass* upgrade : building->Upgrades)
				{
					if (upgrade == type)
					{
						return true;
					}
				}
			}
			return false;
		}
		return house->CountOwnedNow(type) > 0;
	};
	auto ownsGeneric = [&](int generic) -> bool
	{
		const TypeList<int>* types = nullptr;
		switch (generic)
		{
		case -1: types = &rules->PrerequisitePower; break;
		case -2: types = &rules->PrerequisiteFactory; break;
		case -3: types = &rules->PrerequisiteBarracks; break;
		case -4: types = &rules->PrerequisiteRadar; break;
		case -5: types = &rules->PrerequisiteTech; break;
		case -6: types = &rules->PrerequisiteProc; break;
		default: return false;
		}
		if (types)
		{
			for (int index : *types)
			{
				if (index >= 0 && index < BuildingTypeClass::Array->Count
					&& ownsSpecific(BuildingTypeClass::Array->Items[index]))
				{
					return true;
				}
			}
		}
		if (generic == -6 && rules->PrerequisiteProcAlternate
			&& house->CountOwnedNow(rules->PrerequisiteProcAlternate) > 0)
		{
			return true;
		}
		return false;
	};
	auto ownsName = [&](const std::string& name) -> bool
	{
		const std::string key = uppercase(name);
		if (BuildingTypeClass* type = BuildingTypeClass::Find(key.c_str()))
		{
			return ownsSpecific(type);
		}
		static const std::map<std::string, int> generics{
			{"POWER", -1}, {"FACTORY", -2}, {"BARRACKS", -3},
			{"RADAR", -4}, {"TECH", -5}, {"PROC", -6}};
		auto it = generics.find(key);
		return it != generics.end() && ownsGeneric(it->second);
	};
	auto ownsAny = [&](const std::vector<std::string>& items) -> bool
	{
		for (const std::string& item : items)
		{
			if (ownsName(item))
			{
				return true;
			}
		}
		return false;
	};

	// Same order as Ares: Negative forbids first, Override bypasses the lists.
	if (ownsAny(negatives))
	{
		return false;
	}
	if (ownsAny(overrides))
	{
		return true;
	}
	if (lists.empty())
	{
		return true;
	}
	for (const auto& list : lists)
	{
		bool all = true;
		for (const std::string& item : list)
		{
			if (!ownsName(item))
			{
				all = false;
				break;
			}
		}
		if (all)
		{
			return true;
		}
	}
	return false;
}

bool SkillStatus::CheckSkillPrerequisites(const SkillTypeData* data)
{
	if (!data)
	{
		return false;
	}
	if (!data->HasPrerequisites)
	{
		return true;
	}
	if (!this->pTechno || !this->pTechno->Owner)
	{
		return false;
	}
	HouseClass* house = this->pTechno->Owner;
	RulesClass* rules = RulesClass::Instance;
	if (!rules)
	{
		return false;
	}

	auto ownsSpecific = [&](BuildingTypeClass* type, BuildingTypeClass* coreHint) -> bool
	{
		if (!type)
		{
			return false;
		}
		if (type->PowersUpBuilding[0])
		{
			BuildingTypeClass* core = coreHint
				? coreHint : BuildingTypeClass::Find(type->PowersUpBuilding);
			if (!core || house->CountOwnedNow(core) <= 0)
			{
				return false;
			}
			for (BuildingClass* building : house->Buildings)
			{
				if (!building || building->Type != core)
				{
					continue;
				}
				for (BuildingTypeClass* upgrade : building->Upgrades)
				{
					if (upgrade == type)
					{
						return true;
					}
				}
			}
			return false;
		}
		return house->CountOwnedNow(type) > 0;
	};

	auto ownsGeneric = [&](int generic) -> bool
	{
		const TypeList<int>* types = nullptr;
		switch (generic)
		{
		case -1: types = &rules->PrerequisitePower; break;
		case -2: types = &rules->PrerequisiteFactory; break;
		case -3: types = &rules->PrerequisiteBarracks; break;
		case -4: types = &rules->PrerequisiteRadar; break;
		case -5: types = &rules->PrerequisiteTech; break;
		case -6: types = &rules->PrerequisiteProc; break;
		default: return false;
		}
		if (types)
		{
			for (int index : *types)
			{
				if (index >= 0 && index < BuildingTypeClass::Array->Count
					&& ownsSpecific(BuildingTypeClass::Array->Items[index], nullptr))
				{
					return true;
				}
			}
		}
		if (generic == -6 && rules->PrerequisiteProcAlternate
			&& house->CountOwnedNow(rules->PrerequisiteProcAlternate) > 0)
		{
			return true;
		}
		return false;
	};

	auto ownsParsed = [&](const SkillPrerequisiteItem& item) -> bool
	{
		if (!item.Resolved)
		{
			item.Resolved = true;
			item.Type = BuildingTypeClass::Find(item.UpperName.c_str());
			if (item.Type && item.Type->PowersUpBuilding[0])
			{
				item.CoreType = BuildingTypeClass::Find(item.Type->PowersUpBuilding);
			}
		}
		if (item.Type)
		{
			return ownsSpecific(item.Type, item.CoreType);
		}
		return item.Generic < 0 && ownsGeneric(item.Generic);
	};

	auto ownsAny = [&](const std::vector<SkillPrerequisiteItem>& items) -> bool
	{
		for (const SkillPrerequisiteItem& item : items)
		{
			if (ownsParsed(item))
			{
				return true;
			}
		}
		return false;
	};

	if (ownsAny(data->ParsedPrerequisiteNegatives))
	{
		return false;
	}
	if (ownsAny(data->ParsedPrerequisiteOverrides))
	{
		return true;
	}
	if (data->ParsedPrerequisiteLists.empty())
	{
		return true;
	}
	for (const auto& list : data->ParsedPrerequisiteLists)
	{
		if (list.empty())
		{
			return true;
		}
		bool all = true;
		for (const SkillPrerequisiteItem& item : list)
		{
			if (!ownsParsed(item))
			{
				all = false;
				break;
			}
		}
		if (all)
		{
			return true;
		}
	}
	return false;
}

int ResolveSkillMoneyCost(const SkillTypeData* data, HouseClass* owner)
{
	if (!data)
	{
		return 0;
	}
	if (!data->CostDynamic)
	{
		return data->CostMoney;
	}

	if (!data->DynamicCostTypeResolved)
	{
		data->DynamicCostTypeResolved = true;
		const SkillTypeData* output = data;
		std::string typeName = ResolveProductionBuildingType(output);
		if (typeName.empty() && !data->NextSkill.empty())
		{
			if (const SkillTypeData* next = SkillTypeRegistry::Get(data->GetNextSkillId()))
			{
				output = next;
				typeName = ResolveProductionBuildingType(output);
			}
		}
		data->CachedDynamicCostType = typeName.empty()
			? nullptr : TechnoTypeClass::Find(typeName.c_str());
	}

	TechnoTypeClass* type = data->CachedDynamicCostType;
	if (!type)
	{
		return data->CostMoney;
	}

	int cost = std::max(0, type->GetCost());
	if (owner)
	{
		switch (type->WhatAmI())
		{
		case AbstractType::Infantry:
			cost = static_cast<int>(std::lround(cost * owner->CostInfantryMult));
			break;
		case AbstractType::Unit:
			cost = static_cast<int>(std::lround(cost * owner->CostUnitsMult));
			break;
		case AbstractType::Aircraft:
			cost = static_cast<int>(std::lround(cost * owner->CostAircraftMult));
			break;
		case AbstractType::Building:
			cost = static_cast<int>(std::lround(cost * owner->CostBuildingsMult));
			break;
		default:
			break;
		}
	}
	return std::max(0, cost);
}

int SkillStatus::ResolveMoneyCost(const SkillTypeData* data)
{
	return ResolveSkillMoneyCost(data, this->pTechno ? this->pTechno->Owner : nullptr);
}

bool SkillStatus::CanPay(const SkillTypeData* data, bool includeMoney, int availableMoney)
{
	if (!data || !this->pTechno)
	{
		return false;
	}

	const int moneyCost = this->ResolveMoneyCost(data);
	if (includeMoney && moneyCost > 0)
	{
		if (availableMoney >= 0)
		{
			if (availableMoney < moneyCost)
			{
				return false;
			}
		}
		else
		{
			HouseClass* owner = this->pTechno->Owner;
			if (!owner || !owner->CanTransactMoney(-moneyCost))
			{
				return false;
			}
		}
	}

	if (data->CostHealth > 0 && this->pTechno->Health <= data->CostHealth)
	{
		return false;
	}

	if (data->CostAmmo > 0)
	{
		TechnoTypeClass* type = this->pTechno->GetTechnoType();
		if (!type || type->Ammo <= 0)
		{
			return false;
		}

		const int currentAmmo = this->pTechno->Ammo < 0
			? (type->InitialAmmo == -1 ? type->Ammo : std::clamp(type->InitialAmmo, 0, type->Ammo))
			: this->pTechno->Ammo;
		if (currentAmmo < data->CostAmmo)
		{
			return false;
		}
	}

	const auto& counterMarks = data->CostCounterMarks;
	if (!counterMarks.empty())
	{
		AttachEffect* ae = this->GetAE();
		if (!ae)
		{
			return false;
		}

		bool any = false;
		bool all = true;
		for (size_t i = 0; i < counterMarks.size(); ++i)
		{
			const std::string& mark = counterMarks[i];
			const int need = i < data->CostCounterAmounts.size()
				? data->CostCounterAmounts[i]
				: data->CostCounterAmounts.front();
			auto it = ae->Counters.find(mark);
			const double actual = it != ae->Counters.end() && it->second
				? it->second->CountNum : -1.0;
			const bool ok = Quantize(actual) >= static_cast<int64_t>(need) * FixedScale;

			any = any || ok;
			all = all && ok;
		}

		if (data->CostCounterOr ? !any : !all)
		{
			return false;
		}
	}

	return true;
}

bool SkillStatus::ConsumeCharge(const SkillTypeData* data, const char* source)
{
	if (!data || data->MaxCharges <= 0)
	{
		return false;
	}
	SkillRuntime* runtime = this->GetRuntime(data->Id);
	if (!runtime)
	{
		return false;
	}
	int* targetCharges = nullptr;
	int* targetRecharge = nullptr;
	if (runtime->ChargeCount > 0)
	{
		targetCharges = &runtime->ChargeCount;
		targetRecharge = &runtime->RechargeTimer;
	}
	else
	{
		for (SkillRuntimeChannel& extra : runtime->ExtraChannels)
		{
			if (extra.ChargeCount > 0)
			{
				targetCharges = &extra.ChargeCount;
				targetRecharge = &extra.RechargeTimer;
				break;
			}
		}
	}
	if (!targetCharges || !targetRecharge)
	{
		return false;
	}
	const int oldTotal = this->GetEffectiveChargeCount(data, *runtime);
	--(*targetCharges);
	if (*targetCharges >= data->MaxCharges)
	{
		*targetRecharge = 0;
	}
	else if (*targetRecharge <= 0)
	{
		*targetRecharge = data->ChargeTime;
	}
	this->ReportUiChange(data->Id, SkillUiChangeKind::ChargeSpend,
		oldTotal, this->GetEffectiveChargeCount(data, *runtime),
		source ? source : "consume-charge");
	return true;
}

bool SkillStatus::Pay(const SkillTypeData* data, bool includeMoney, bool allowNegativeGrants)
{
	if (!data || !this->pTechno)
	{
		return false;
	}

	SkillRuntime* runtime = this->GetRuntime(data->Id);
	if (!runtime)
	{
		return false;
	}

	if (!this->CanPay(data, includeMoney))
	{
		return false;
	}

	const bool isProd = IsProductionSkill(data);
	int chosenChannel = 0;
	if (!isProd)
	{
		if (this->Ctx.Channel >= 0
			&& this->Ctx.Channel < runtime->InstanceCount())
		{
			const int cIdx = this->Ctx.Channel;
			if (!ChannelReady(data, runtime->Ch(cIdx)))
			{
				return false;
			}
			chosenChannel = cIdx;
		}
		else
		{
			chosenChannel = this->FindReadyChannelIndex(data, *runtime);
			if (chosenChannel < 0)
			{
				return false;
			}
		}
	}
	else if (data->MaxCharges > 0 && this->GetEffectiveChargeCount(data, *runtime) <= 0)
	{
		return false;
	}

	const int moneyCost = this->ResolveMoneyCost(data);
	if (includeMoney && (moneyCost > 0 || (allowNegativeGrants && moneyCost < 0)))
	{
		HouseClass* owner = this->pTechno->Owner;
		if (!owner)
		{
			return false;
		}
		if (moneyCost > 0 && !owner->CanTransactMoney(-moneyCost))
		{
			return false;
		}
		owner->TransactMoney(-moneyCost);
		if (moneyCost < 0)
		{
			this->ReportUiChange(data->Id, SkillUiChangeKind::CostGrant,
				0, -moneyCost, "cost-grant-money");
		}
	}

	if (data->CostHealth > 0 || (allowNegativeGrants && data->CostHealth < 0))
	{
		const int oldHealth = this->pTechno->Health;
		int newHealth = oldHealth - data->CostHealth;
		TechnoTypeClass* type = this->pTechno->GetTechnoType();
		if (data->CostHealth < 0 && type && newHealth > type->Strength)
		{
			newHealth = type->Strength;
		}
		if (newHealth < 0)
		{
			newHealth = 0;
		}
		this->pTechno->Health = newHealth;
		if (oldHealth != newHealth)
		{
			SkillStatus::OnHealthChanged(this->pTechno, oldHealth, newHealth);
		}
		if (data->CostHealth < 0)
		{
			this->ReportUiChange(data->Id, SkillUiChangeKind::CostGrant,
				0, -data->CostHealth, "cost-grant-health");
		}
	}

	if (data->CostAmmo > 0)
	{
		InitTechnoAmmoAndReload(this->pTechno);
		SetTechnoAmmo(this->pTechno, this->pTechno->Ammo - data->CostAmmo);
	}

	const auto& payCounterMarks = data->CostCounterMarks;
	if (!payCounterMarks.empty())
	{
		AttachEffect* ae = this->GetAE();
		if (!ae)
		{
			return false;
		}

		bool paid = false;
		for (size_t i = 0; i < payCounterMarks.size(); ++i)
		{
			const std::string& mark = payCounterMarks[i];
			const int need = i < data->CostCounterAmounts.size()
				? data->CostCounterAmounts[i]
				: data->CostCounterAmounts.front();
			auto it = ae->Counters.find(mark);
			if (it == ae->Counters.end() || !it->second
				|| Quantize(it->second->CountNum)
					< static_cast<int64_t>(need) * FixedScale)
			{
				if (data->CostCounterOr)
				{
					continue;
				}
				return false;
			}

			it->second->ModifyCount(CounterAction::SUB, need);
			paid = true;
			if (data->CostCounterOr)
			{
				break;
			}
		}

		if (!paid)
		{
			return false;
		}
	}

	SkillRuntimeChannel& chosen = runtime->Ch(chosenChannel);
	int* chCooldownPtr = &chosen.Cooldown;
	int* chChargesPtr = &chosen.ChargeCount;
	int* chRechargePtr = &chosen.RechargeTimer;

	this->Ctx.Slot = GetChannelSlotHint(*runtime, chosenChannel, this->pTechno);
	if (this->Pending.Active && this->Pending.SkillId == data->Id)
	{
		this->Pending.Ctx.Slot = this->Ctx.Slot;
	}

	if (data->MaxCharges > 0 && !isProd)
	{
		if (*chChargesPtr <= 0)
		{
			return false;
		}
		const int oldTotal = this->GetEffectiveChargeCount(data, *runtime);
		--(*chChargesPtr);
		if (*chChargesPtr >= data->MaxCharges)
		{
			*chRechargePtr = 0;
		}
		else if (*chRechargePtr <= 0)
		{
			*chRechargePtr = data->ChargeTime;
		}
		this->ReportUiChange(data->Id, SkillUiChangeKind::ChargeSpend,
			oldTotal, this->GetEffectiveChargeCount(data, *runtime), "pay-charge");
	}

	const int oldEffectiveCharges = this->GetEffectiveChargeCount(data, *runtime);
	*chCooldownPtr = std::max(0, data->Cooldown);
	if (*chCooldownPtr > 0)
	{
		if (!runtime->ExtraChannels.empty() && data->MaxCharges <= 0 && !isProd)
		{
			this->ReportUiChange(data->Id, SkillUiChangeKind::ChargeSpend,
				oldEffectiveCharges, this->GetEffectiveChargeCount(data, *runtime),
				"pay-instance-cooldown");
		}
		else
		{
			this->ReportUiChange(data->Id, SkillUiChangeKind::CooldownStart,
				0, *chCooldownPtr, "pay-cooldown");
		}
	}
	if (data->CostHealth != 0 || data->CostAmmo > 0
		|| this->ResolveMoneyCost(data) != 0 || !payCounterMarks.empty())
	{
		this->ReportUiChange(data->Id, SkillUiChangeKind::CostChange,
			0, 0, "pay-cost");
	}
	return true;
}

SkillAvailability SkillStatus::EvaluateAvailabilityRaw(const SkillTypeData* data)
{
	if (!data || !this->pTechno || !this->pTechno->Owner)
	{
		return data ? data->DefaultAvailability : SkillAvailability::Available;
	}
	if (data->HasPrerequisites && !this->CheckSkillPrerequisites(data))
	{
		return SkillAvailability::Hide;
	}
	if (!data->HasAvailabilityConditions)
	{
		return data->DefaultAvailability;
	}

	HouseClass* house = this->pTechno->Owner;
	std::vector<std::string> names{};
	std::vector<std::string> marks{};
	if (data->UsesAttachEffectAvailability || data->UsesMarkAvailability)
	{
		if (AttachEffect* ae = this->GetAE())
		{
			if (data->UsesAttachEffectAvailability)
			{
				ae->GetAENames(names);
			}
			if (data->UsesMarkAvailability)
			{
				ae->GetMarks(marks);
			}
		}
	}

	const int rank = static_cast<int>(this->pTechno->Veterancy.GetRemainingLevel());
	HouseTech* houseTech = data->UsesTechAvailability ? HouseTech::Get(house) : nullptr;
	auto techStack = [&](const std::string& name) -> int
	{
		return houseTech ? houseTech->GetTechStack(name) : 0;
	};

	auto countOwned = [&](TechnoTypeClass* type) -> int
	{
		if (!type)
		{
			return 0;
		}
		switch (type->WhatAmI())
		{
		case AbstractType::BuildingType:
			return house->CountOwnedAndPresent(static_cast<BuildingTypeClass*>(type));
		case AbstractType::UnitType:
			return house->CountOwnedAndPresent(static_cast<UnitTypeClass*>(type));
		case AbstractType::InfantryType:
			return house->CountOwnedAndPresent(static_cast<InfantryTypeClass*>(type));
		case AbstractType::AircraftType:
			return house->CountOwnedAndPresent(static_cast<AircraftTypeClass*>(type));
		default:
			return 0;
		}
	};
	auto prereq = [&](const std::vector<TechnoTypeClass*>& types, bool wantPresent) -> bool
	{
		for (TechnoTypeClass* type : types)
		{
			int count = 0;
			if (type)
			{
				switch (type->WhatAmI())
				{
				case AbstractType::BuildingType:
					count = house->CountOwnedNow(static_cast<BuildingTypeClass*>(type));
					break;
				case AbstractType::UnitType:
					count = house->CountOwnedNow(static_cast<UnitTypeClass*>(type));
					break;
				case AbstractType::InfantryType:
					count = house->CountOwnedNow(static_cast<InfantryTypeClass*>(type));
					break;
				case AbstractType::AircraftType:
					count = house->CountOwnedNow(static_cast<AircraftTypeClass*>(type));
					break;
				default:
					break;
				}
			}
			const bool owned = count > 0;
			if (wantPresent != owned)
			{
				return false;
			}
		}
		return true;
	};

	auto matches = [&](const SkillAvailabilityConditions& cond) -> bool
	{
		if (cond.Empty())
		{
			return false;
		}
		if (cond.UsesInventory())
		{
			cond.EnsureTypesResolved();
		}
		bool result = false;
		if (!cond.WithTechs.empty())
		{
			bool all = true;
			for (size_t i = 0; i < cond.WithTechs.size(); ++i)
			{
				const int threshold = i < cond.WithTechStacks.size()
					? std::max(1, cond.WithTechStacks[i]) : 1;
				all = all && techStack(cond.WithTechs[i]) >= threshold;
			}
			result = result || all;
		}
		if (!cond.WithoutTechs.empty())
		{
			bool none = true;
			for (size_t i = 0; i < cond.WithoutTechs.size(); ++i)
			{
				const int threshold = i < cond.WithoutTechStacks.size()
					? std::max(1, cond.WithoutTechStacks[i]) : 1;
				none = none && techStack(cond.WithoutTechs[i]) < threshold;
			}
			result = result || none;
		}
		if (!cond.WithPrerequisites.empty()) result = result || prereq(cond.ResolvedWithPrerequisites, true);
		if (!cond.WithoutPrerequisites.empty()) result = result || prereq(cond.ResolvedWithoutPrerequisites, false);
				if (!cond.WithOwnedTypeCounts.empty())
		{
			bool all = true;
			for (const SkillOwnedTypeCount& req : cond.WithOwnedTypeCounts)
			{
				all = all && countOwned(req.Resolved) >= req.Minimum;
			}
			result = result || all;
		}
		if (!cond.WithoutOwnedTypeCounts.empty())
		{
			bool all = true;
			for (const SkillOwnedTypeCount& req : cond.WithoutOwnedTypeCounts)
			{
				all = all && countOwned(req.Resolved) < req.Minimum;
			}
			result = result || all;
		}
		if (!cond.WithAttachEffects.empty()) result = result || AllPresent(cond.WithAttachEffects, names);
		if (!cond.WithoutAttachEffects.empty()) result = result || NonePresent(cond.WithoutAttachEffects, names);
		if (!cond.WithMarks.empty()) result = result || AllPresent(cond.WithMarks, marks);
		if (!cond.WithoutMarks.empty()) result = result || NonePresent(cond.WithoutMarks, marks);
		if (cond.BelowVeteran && rank >= 0 && rank < static_cast<int>(Rank::Veteran)) result = true;
		if (cond.BelowElite && rank >= 0 && rank < static_cast<int>(Rank::Elite)) result = true;
		return result;
	};

	const bool hideMatch = matches(data->HideConditions);
	const bool disableMatch = matches(data->DisableConditions);
	const bool enableMatch = matches(data->EnableConditions);
	if (hideMatch)
	{
		return SkillAvailability::Hide;
	}
	if (disableMatch)
	{
		return SkillAvailability::Disable;
	}
	if (enableMatch)
	{
		return SkillAvailability::Available;
	}
	return data->DefaultAvailability;
}

SkillAvailability SkillStatus::EvaluateAvailability(const SkillTypeData* data)
{
	return this->EvaluateAvailabilityRaw(data);
}

bool SkillStatus::CanCastByDesignators(uint64_t skillId, const CellStruct& cell, bool force)
{
	const SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!data || !this->pTechno || !this->pTechno->Owner)
	{
		return false;
	}

	const bool needDesignator = data->HasDesignatorRange && data->DesignatorRange >= 0;
	const bool needInhibitor = data->HasInhibitorRange && data->InhibitorRange >= 0;
	const bool needAdjacent = data->HasAdjacentRange && data->AdjacentRange >= 0;
	if (!needDesignator && !needInhibitor && !needAdjacent)
	{
		return true;
	}

	const unsigned int designatorRange = needDesignator
		? static_cast<unsigned int>(data->DesignatorRange) : 0u;
	const unsigned int inhibitorRange = needInhibitor
		? static_cast<unsigned int>(data->InhibitorRange) : 0u;
	const int frame = static_cast<int>(Unsorted::CurrentFrame.get());
	if (this->LastDesignatorSkill == skillId
		&& this->LastDesignatorCell == cell
		&& ((!force && frame - this->LastDesignatorFrame < 15)
			|| this->LastDesignatorFrame == frame))
	{
		return this->LastDesignatorAllowed;
	}

	auto matchesType = [](const std::vector<std::string>& types, TechnoClass* unit)
	{
		if (!unit)
		{
			return false;
		}
		TechnoTypeClass* unitType = unit->GetTechnoType();
		if (!unitType)
		{
			return false;
		}
		const char* id = unitType->ID;
		for (const std::string& type : types)
		{
			if (std::strcmp(id, type.c_str()) == 0)
			{
				return true;
			}
		}
		return false;
	};

	auto validBase = [](TechnoClass* unit)
	{
		return unit && unit->IsAlive && unit->Health > 0
			&& !unit->InLimbo && !unit->Deactivated;
	};

	auto houseMatches = [&](TechnoClass* unit,
		const std::vector<SkillHouseFilter>& filters)
	{
		if (!unit || !unit->Owner)
		{
			return false;
		}
		HouseClass* owner = this->pTechno->Owner;
		HouseClass* target = unit->Owner;
		for (SkillHouseFilter filter : filters)
		{
			switch (filter)
			{
			case SkillHouseFilter::Owner:
				if (target == owner) return true;
				break;
			case SkillHouseFilter::Allies:
				if (owner->IsAlliedWith(target)) return true;
				break;
			case SkillHouseFilter::Team:
				if (target != owner && owner->IsAlliedWith(target)) return true;
				break;
			case SkillHouseFilter::Enemy:
				if (!owner->IsAlliedWith(target) && !target->IsNeutral()) return true;
				break;
			case SkillHouseFilter::Neutral:
				if (target->IsNeutral()) return true;
				break;
			}
		}
		return false;
	};

	auto cellHas = [&](int range, bool inhibitor)
	{
		for (CellSpreadEnumerator it(static_cast<size_t>(range)); it; ++it)
		{
			const CellStruct search = cell + *it;
			CellClass* pCell = MapClass::Instance->TryGetCellAt(search);
			if (!pCell)
			{
				continue;
			}
			for (NextObject object(pCell->GetContent()); object; ++object)
			{
				TechnoClass* unit = abstract_cast<TechnoClass*>(*object);
				if (!validBase(unit))
				{
					continue;
				}
				if (!inhibitor)
				{
					if (!houseMatches(unit, data->DesignatorHouses))
					{
						continue;
					}
					if (!data->AnyDesignator && !matchesType(data->Designators, unit))
					{
						continue;
					}
					return true;
				}
				if (!houseMatches(unit, data->InhibitorHouses))
				{
					continue;
				}
				if (BuildingClass* building = abstract_cast<BuildingClass*>(unit))
				{
					if (!building->IsPowerOnline())
					{
						continue;
					}
				}
				if (!data->AnyInhibitor && !matchesType(data->Inhibitors, unit))
				{
					continue;
				}
				return true;
			}
		}
		return false;
	};

	auto hasBaseNormal = [&]()
	{
		const int range = data->AdjacentRange;
		const int houseIndex = this->pTechno->Owner->ArrayIndex;
		const int minX = cell.X - range;
		const int maxX = cell.X + range;
		const int minY = cell.Y - range;
		const int maxY = cell.Y + range;
		for (const auto& [unit, eligible] : TechnoExt::BaseUnitArray)
		{
			if (CanBeBase(unit, eligible, houseIndex, minX, maxX, minY, maxY))
			{
				return true;
			}
		}
		if (CombatDamage::Data()->AllowStandAsBaseNormal)
		{
			for (const auto& [unit, eligible] : TechnoExt::BaseStandArray)
			{
				if (CanBeBase(unit, eligible, houseIndex, minX, maxX, minY, maxY))
				{
					return true;
				}
			}
		}
		return false;
	};

	bool allowed = true;
	if (needDesignator)
	{
		if (!data->AnyDesignator && data->Designators.empty())
		{
			allowed = false;
		}
		else
		{
			allowed = cellHas(static_cast<int>(designatorRange), false);
		}
	}
	if (allowed && needInhibitor)
	{
		if (!data->AnyInhibitor && data->Inhibitors.empty())
		{
			allowed = false;
		}
		else
		{
			allowed = !cellHas(static_cast<int>(inhibitorRange), true);
		}
	}
	if (allowed && needAdjacent)
	{
		allowed = hasBaseNormal();
	}

	this->LastDesignatorSkill = skillId;
	this->LastDesignatorCell = cell;
	this->LastDesignatorFrame = frame;
	this->LastDesignatorAllowed = allowed;
	return allowed;
}

bool SkillStatus::PollDesignators(uint64_t skillId, const CellStruct& cell)
{
	return this->CanCastByDesignators(skillId, cell, false);
}

bool SkillStatus::CanCast(uint64_t skillId)
{
	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!data)
	{
		return false;
	}
	return this->CanCast(skillId, this->EvaluateAvailabilityRaw(data));
}

bool SkillStatus::CanCast(uint64_t skillId, SkillAvailability availability)
{
	if (!this->pTechno || !this->pTechno->IsAlive || this->pTechno->InLimbo)
	{
		return false;
	}

	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!data)
	{
		return false;
	}

	if (IsProductionSkill(data) && this->GetProductionReadyCount(skillId) > 0)
	{
		return true;
	}
	if (availability != SkillAvailability::Available)
	{
		return false;
	}

	if (IsProductionSkill(data))
	{
		return this->CheckPreconditions(data) && this->CanPay(data);
	}

	auto it = this->Runtimes.find(skillId);
	if (it == this->Runtimes.end())
	{
		return false;
	}

	const SkillRuntime& runtime = it->second;
	if (!IsProductionSkill(data) && this->FindReadyChannelIndex(data, runtime) < 0)
	{
		return false;
	}
	return this->CheckPreconditions(data) && this->CanPay(data);
}

void SkillStatus::EvaluateUiVisibilityAndCast(const SkillTypeData* data,
	const SkillRuntime& runtime, bool& outVisible, bool& outCanCast)
{
	outVisible = false;
	outCanCast = false;
	if (!data || !this->pTechno || !this->pTechno->IsAlive || this->pTechno->InLimbo)
	{
		return;
	}
	const SkillAvailability availability = this->EvaluateAvailabilityRaw(data);
	if (availability == SkillAvailability::Hide)
	{
		return;
	}
	const bool preconditionsOk = this->CheckPreconditions(data);
	if (!preconditionsOk && data->OnFail == SkillOnFail::Hide)
	{
		return;
	}
	outVisible = true;
	const bool isProduction = IsProductionSkill(data);
	if (isProduction && this->GetProductionReadyCount(data->Id) > 0)
	{
		outCanCast = true;
		return;
	}
	if (!preconditionsOk || availability != SkillAvailability::Available)
	{
		return;
	}
	if (!isProduction && this->FindReadyChannelIndex(data, runtime) < 0)
	{
		return;
	}
	outCanCast = this->CanPay(data);
}

bool SkillStatus::IsVisible(uint64_t skillId)
{
	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!data || this->Runtimes.find(skillId) == this->Runtimes.end())
	{
		return false;
	}
	if (!this->CheckPreconditions(data) && data->OnFail == SkillOnFail::Hide)
	{
		return false;
	}
	return true;
}

bool SkillStatus::IsDisabled(uint64_t skillId)
{
	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!data)
	{
		return true;
	}
	if (!this->CheckPreconditions(data) && data->OnFail == SkillOnFail::Disable)
	{
		return true;
	}
	return !this->CanCast(skillId);
}

AbstractClass* SkillStatus::ResolveEffectTarget(const SkillTypeData* data, TargetClass target, CellStruct cell)
{
	if (!data || !this->pTechno)
	{
		return nullptr;
	}

	if (data->Type == SkillType::Target)
	{
		AbstractClass* pTarget = target.As_Object();
		if (!pTarget && (data->AllowGround || target.As_Cell() != nullptr))
		{
			pTarget = MapClass::Instance->GetCellAt(cell);
		}
		return pTarget;
	}

	return this->pTechno;
}

bool SkillStatus::ResolveAutoWeaponOrigin(const SkillEffectSettings& cfg,
	CoordStruct& outFireFLH, CoordStruct& outSourcePos) const
{
	outFireFLH = cfg.Weapon.FireFLH;
	outSourcePos = CoordStruct::Empty;
	TechnoClass* techno = const_cast<SkillStatus*>(this)->pTechno;
	if (cfg.Weapon.FireFLHSpecified || !techno)
	{
		return false;
	}

	const int slotIndex = std::max(0,
		(this->Pending.Active ? this->Pending.Ctx.Slot : this->Ctx.Slot));

	// 1. Occupy MuzzleFlash[0..9] on garrisonable / occupiable buildings
	if (BuildingClass* bld = abstract_cast<BuildingClass*>(techno))
	{
		if (BuildingTypeClass* bType = bld->Type)
		{
			if ((bType->CanBeOccupied || bType->MaxNumberOccupants > 0)
				&& bld->Occupants.Count > 0)
			{
				const int maxSlots = std::clamp(
					bType->MaxNumberOccupants > 0 ? bType->MaxNumberOccupants : 10,
					1, 10);
				const Point2D px = bType->MuzzleFlash[slotIndex % maxSlots];
				if (px.X != 0 || px.Y != 0 || bType->CanBeOccupied)
				{
					const Point2D lep = ConvertPixelOffsetToLepton(px);
					CoordStruct world = bld->GetRenderCoords();
					world.X += lep.X;
					world.Y += lep.Y;
					outFireFLH = CoordStruct::Empty;
					outSourcePos = world;
					return true;
				}
			}
		}
	}

	// 2. TechnoType AlternativeFLH[0..4] (AlternateFLH0..4)
	if (TechnoTypeClass* tType = techno->GetTechnoType())
	{
		if (slotIndex < 5 && !tType->AlternativeFLH[slotIndex].IsEmpty())
		{
			outFireFLH = tType->AlternativeFLH[slotIndex];
			return true;
		}
		CoordStruct validAlt[5]{};
		int validCount = 0;
		for (int i = 0; i < 5; ++i)
		{
			if (!tType->AlternativeFLH[i].IsEmpty())
			{
				validAlt[validCount++] = tType->AlternativeFLH[i];
			}
		}
		if (validCount > 0)
		{
			outFireFLH = validAlt[slotIndex % validCount];
			return true;
		}
	}

	// 3. Primary / Secondary weapon FLH (or building PrimaryFirePixelOffset)
	if (slotIndex % 2 == 1)
	{
		if (WeaponStruct* secondary = techno->GetWeapon(1))
		{
			if (secondary->WeaponType && !secondary->FLH.IsEmpty())
			{
				outFireFLH = secondary->FLH;
				return true;
			}
		}
	}
	if (WeaponStruct* primary = techno->GetWeapon(0))
	{
		if (!primary->FLH.IsEmpty())
		{
			outFireFLH = primary->FLH;
			return true;
		}
	}
	if (BuildingClass* bld = abstract_cast<BuildingClass*>(techno))
	{
		if (BuildingTypeClass* bType = bld->Type)
		{
			const Point2D px = bType->PrimaryFirePixelOffset;
			if ((px.X != 0xFFFF || px.Y != 0xFFFF) && (px.X != 0 || px.Y != 0))
			{
				const Point2D lep = ConvertPixelOffsetToLepton(px);
				CoordStruct world = bld->GetRenderCoords();
				world.X += lep.X;
				world.Y += lep.Y;
				outFireFLH = CoordStruct::Empty;
				outSourcePos = world;
				return true;
			}
		}
	}
	return false;
}

void SkillStatus::ApplyWeaponEffect(const SkillTypeData* data, WeaponTypeClass* weapon,
	TargetClass target, CellStruct cell, const SkillEffectSettings& settings)
{
	if (!data || !weapon || !this->pTechno)
	{
		return;
	}

	const SkillEffectSettings& cfg = settings;
	AbstractClass* pTarget = this->ResolveEffectTarget(data, target, cell);
	if (!pTarget)
	{
		return;
	}
	if (TechnoClass* targetTechno = abstract_cast<TechnoClass*>(pTarget);
		targetTechno && targetTechno != this->pTechno
		&& data->Type == SkillType::Target
		&& !this->IsManualForceFireActive()
		&& !this->IsValidTarget(data->Id, targetTechno))
	{
		return;
	}

	if (AttachFire* fire = FindOrAttachScript<TechnoExt, AttachFire>(this->pTechno))
	{
		AbstractClass* pFireTarget = pTarget;
		FireBulletToTarget callback = nullptr;
		bool canFire = true;
		CoordStruct sourcePos{};
		bool hasRecordedSource = false;
		CoordStruct fireBase{};

		if (data->UseRecordedPoint && this->ActiveRecordedPoint.Valid)
		{
			if (this->ActiveRecordedPoint.IsObject)
			{
				ObjectClass* sourceObject = abstract_cast<ObjectClass*>(
					this->ActiveRecordedPoint.Target.As_Object());
				if (!sourceObject || !sourceObject->IsAlive || sourceObject->InLimbo)
				{
					return;
				}
				fireBase = sourceObject->GetCoords();
			}
			else
			{
				CellClass* sourceCell = MapClass::Instance->TryGetCellAt(
					this->ActiveRecordedPoint.Cell);
				if (!sourceCell)
				{
					return;
				}
				fireBase = sourceCell->GetCoordsWithBridge();
			}
			hasRecordedSource = true;
			CoordStruct fireFLH = cfg.Weapon.FireFLH;
			if (!fireFLH.IsEmpty())
			{
				const DirStruct dir = Point2Dir(fireBase, pTarget->GetCoords());
				sourcePos = GetFLHAbsoluteCoords(fireBase, fireFLH, dir);
			}
			else
			{
				sourcePos = fireBase;
			}
		}

		if (cfg.Weapon.TargetType == SkillEffectTargetType::Self)
		{
			pFireTarget = this->pTechno;
		}
		else if (cfg.Weapon.FireToTarget)
		{
			pFireTarget = this->pTechno->Target;
			if (!pFireTarget)
			{

				canFire = false;
			}
		}
		else if (CoordStruct targetFLH = cfg.Weapon.TargetFLH; !targetFLH.IsEmpty())
		{
			const CoordStruct base = pTarget->GetCoords();
			const DirStruct dir = Point2Dir(
				hasRecordedSource ? fireBase : this->pTechno->GetCoords(), base);
			const CoordStruct targetPos = GetFLHAbsoluteCoords(base, targetFLH, dir);
			pFireTarget = MakeSkillFakeTarget(targetPos, this->pTechno->Owner);
			if (!pFireTarget)
			{
				canFire = false;
			}
			else
			{
				callback = SetupSkillFakeTarget;
			}
		}

		if (canFire && pFireTarget)
		{
			CoordStruct resolvedFireFLH = cfg.Weapon.FireFLH;
			if (!hasRecordedSource)
			{
				CoordStruct autoSourcePos = CoordStruct::Empty;
				this->ResolveAutoWeaponOrigin(cfg, resolvedFireFLH, autoSourcePos);
				if (!autoSourcePos.IsEmpty())
				{
					sourcePos = autoSourcePos;
				}
			}
			WeaponTypeExt::TypeData weaponData = *GetTypeData<WeaponTypeExt, WeaponTypeExt::TypeData>(weapon);
			fire->FireCustomWeapon(this->pTechno, pFireTarget, this->pTechno->Owner,
				weapon, weaponData, resolvedFireFLH,
				!cfg.Weapon.IsOnTurret, false, callback, sourcePos);
		}
	}
}


bool SkillStatus::CanSpawnAt(const SkillTypeData* data, const CellStruct& cell,
	bool previewTerrain)
{
	if (!data)
	{
		return true;
	}

	BuildingTypeClass* placementBuildingType =
		ResolveSkillPlacementBuildingType(data, this->pTechno);
	if (!placementBuildingType && data->SpawnType.empty())
	{
		return true;
	}

	TechnoTypeClass* type = placementBuildingType
		? static_cast<TechnoTypeClass*>(placementBuildingType)
		: TechnoTypeClass::Find(data->SpawnType.c_str());
	if (!type)
	{
		return false;
	}

	CellStruct placementCell = cell;
	CellClass* pCell = nullptr;
	if (type->WhatAmI() == AbstractType::BuildingType)
	{
		BuildingTypeClass* buildingType = static_cast<BuildingTypeClass*>(type);
		const FoundationTerrainMode terrainMode = previewTerrain
			? ResolveSkillPreviewTerrainMode(data)
			: data->Cast.SpawnOnTerrains;
		placementCell = PlacementManager::GetBuildingAnchor(buildingType, cell);
		pCell = MapClass::Instance->TryGetCellAt(placementCell);
		if (!pCell)
		{
			return false;
		}
		FoundationPreview preview{};
		if (!PlacementManager::PreviewFoundation(buildingType,
			pCell->GetCoordsWithBridge(), nullptr, preview,
			terrainMode))
		{
			return false;
		}
		for (const CellStruct& footprintCell : preview.Cells)
		{
			if (!IsLandAllowed(data, footprintCell))
			{
				return false;
			}
		}
		if (!preview.TerrainOrOverlayCells.empty()
			|| (!data->Cast.KillOccupying && !preview.BuildingCells.empty()))
		{
			return false;
		}
		return true;
	}

	return MapClass::Instance->TryGetCellAt(cell) != nullptr;
}
void SkillStatus::ApplySpawnType(const SkillTypeData* data, const std::string& spawnType,
	const std::vector<std::string>& attachEffects, CellStruct cell, bool consumeReady,
	Mission forceMission, bool killOccupying, FoundationTerrainMode terrainMode)
{

	if (!data || spawnType.empty() || !this->pTechno || !this->pTechno->Owner)
	{
		return;
	}

	if (this->IsReadyNextBlocked(data->Id))
	{
		return;
	}

	TechnoTypeClass* type = TechnoTypeClass::Find(spawnType.c_str());
	if (!type)
	{
		return;
	}

	CellStruct placementCell = cell;
	if (type->WhatAmI() == AbstractType::BuildingType)
	{
		placementCell = PlacementManager::GetBuildingAnchor(
			static_cast<BuildingTypeClass*>(type), cell);
	}

	CellClass* pCell = MapClass::Instance->TryGetCellAt(placementCell);
	if (!pCell)
	{
		return;
	}

	if (type->WhatAmI() == AbstractType::BuildingType)
	{
		FoundationPreview preview{};
		if (!PlacementManager::PreviewFoundation(
			static_cast<BuildingTypeClass*>(type),
			pCell->GetCoordsWithBridge(), nullptr, preview, terrainMode))
		{
			return;
		}
		for (const CellStruct& footprintCell : preview.Cells)
		{
			if (!IsLandAllowed(data, footprintCell))
			{
				return;
			}
		}
		if (!preview.TerrainOrOverlayCells.empty()
			|| (!killOccupying && !preview.BuildingCells.empty()))
		{

			return;
		}
	}

	bool deferred = false;
	TechnoClass* spawned = CreateAndPutTechno(
		type, this->pTechno->Owner, pCell->GetCoordsWithBridge(), pCell,
		false, killOccupying, nullptr, &deferred, &placementCell,
		false, data->Cast.PlacementWaitFrames);
	if (!spawned)
	{

		return;
	}

	if (forceMission != Mission::None
		&& !abstract_cast<BuildingClass*>(spawned))
	{
		spawned->QueueMission(forceMission, false);
	}

	if (!attachEffects.empty())
	{
		if (AttachEffect* ae = GetAEManager<TechnoExt>(spawned))
		{
			ae->Attach(attachEffects, {}, false,
				this->pTechno, this->pTechno->Owner, CoordStruct::Empty, -1, false, data->Id);
		}
	}

	if (deferred)
	{
		// Building delivery is queued; Ready ownership transfers only after
		// PlacementManager confirms the building was actually placed.
		if (consumeReady && !this->Pending.ReadyConsumed)
		{
			this->Pending.ReadyConsumed = true;
			const uint64_t nextSkillId = data->Id;
			const uint64_t readyOwner = this->PendingReadyProduction;
			this->PendingReadyProduction = 0;
			if (!PlacementManager::SetCallbacks(
				static_cast<BuildingClass*>(spawned),
				[this, readyOwner, nextSkillId](BuildingClass*)
				{
					this->MarkReadyOwnerConsumed(readyOwner, nextSkillId);
				},
				[](BuildingClass* failed)
				{
					if (failed && failed->InLimbo)
					{
						failed->UnInit();
					}
				}, this->pTechno))
			{
				// No queue entry: do not consume Ready without a placement.
			}
		}
		return;
	}

	if (consumeReady && !this->Pending.ReadyConsumed)
	{
		this->Pending.ReadyConsumed = true;
		this->MarkReadyNextConsumed(data->Id);
	}


}

void SkillStatus::InitSpawnTimers(const std::vector<SkillSpawnData>& spawns, std::vector<int>& timers)
{
	timers.resize(spawns.size());
	for (size_t i = 0; i < spawns.size(); ++i)
	{
		timers[i] = spawns[i].Interval;
	}
}

void SkillStatus::TickSpawnTimers(const SkillTypeData* data, const std::vector<SkillSpawnData>& spawns,
	std::vector<int>& timers, CellStruct cell, bool consumeReady, bool killOccupying,
	FoundationTerrainMode terrainMode)
{
	for (size_t i = 0; i < spawns.size() && i < timers.size(); ++i)
	{
		const int interval = spawns[i].Interval;
		if (interval <= 0)
		{
			continue;
		}
		if (--timers[i] <= 0)
		{
			this->ApplySpawnType(data, spawns[i].Type, spawns[i].AttachEffects,
				cell, consumeReady, spawns[i].ForceMission, killOccupying, terrainMode);
			timers[i] = interval;
		}
	}
}

void SkillStatus::ApplyRemoveEffect(const std::string& effect)
{
	if (effect.empty())
	{
		return;
	}
	if (AttachEffect* ae = this->GetAE())
	{
		ae->DetachByName({ effect }, false);

	}
}

void SkillStatus::ApplyRemoveEffectsEnd(const SkillStageData& stage)
{
	AttachEffect* ae = nullptr;
	for (const SkillChannelAttachData& effect : stage.RemoveEffects)
	{
		if (effect.Interval <= 0 && !effect.SingleEffectList.empty())
		{
			if (!ae)
			{
				ae = this->GetAE();
				if (!ae)
				{
					return;
				}
			}
			ae->DetachByName(effect.SingleEffectList, false);
		}
	}
}

bool SkillStatus::GrantTech(const std::string& tech, int amount)
{
	if (!this->pTechno || !this->pTechno->Owner || tech.empty() || amount <= 0)
	{
		return false;
	}
	HouseTech* houseTech = HouseTech::Get(this->pTechno->Owner);
	if (!houseTech)
	{
		return false;
	}
	houseTech->Grant(tech, amount);
	return true;
}

bool SkillStatus::RevokeTech(const std::string& tech, int amount)
{
	if (!this->pTechno || !this->pTechno->Owner || tech.empty() || amount <= 0)
	{
		return false;
	}
	HouseTech* houseTech = HouseTech::Get(this->pTechno->Owner);
	if (!houseTech || !houseTech->HasTech(tech))
	{
		return false;
	}
	houseTech->Revoke(tech, amount);
	return true;
}

void SkillStatus::ApplyGrantTechs(const SkillStageData& stage)
{
	auto apply = [&](const std::vector<std::string>& techs,
		const std::vector<int>& stacks, bool grant)
	{
		for (size_t i = 0; i < techs.size(); ++i)
		{
			const int amount = i < stacks.size() ? std::max(1, stacks[i]) : 1;
			if (grant)
			{
				this->GrantTech(techs[i], amount);
			}
			else
			{
				this->RevokeTech(techs[i], amount);
			}
		}
	};
	apply(stage.GrantTechs, stage.GrantTechStacks, true);
	apply(stage.RemoveTechs, stage.RemoveTechStacks, false);
}
void SkillStatus::ApplySpawnEnd(const SkillTypeData* data, const std::vector<SkillSpawnData>& spawns,
	CellStruct cell, bool consumeReady, bool killOccupying,
	FoundationTerrainMode terrainMode)
{
	for (const SkillSpawnData& spawn : spawns)
	{
		if (spawn.Interval <= 0)
		{
			this->ApplySpawnType(data, spawn.Type, spawn.AttachEffects,
				cell, consumeReady, spawn.ForceMission, killOccupying, terrainMode);
		}
	}
}
void SkillStatus::ApplyBuildingEffect(const SkillTypeData* data, const SkillStageData& stage,
	TargetClass target, CellStruct cell)
{
	if (!data || stage.BuildingEffect == SkillBuildingEffect::None
		|| !this->pTechno || !this->pTechno->Owner)
	{
		return;
	}



	BuildingClass* building = abstract_cast<BuildingClass*>(target.As_Object());
	if (!building)
	{
		if (CellClass* pCell = MapClass::Instance->TryGetCellAt(cell))
		{
			building = abstract_cast<BuildingClass*>(pCell->GetContent());
		}
	}
	if (!building || !building->Type || !building->Owner
		|| !this->IsValidTarget(data->Id, building))
	{

		return;
	}

	HouseClass* casterOwner = this->pTechno->Owner;

	switch (stage.BuildingEffect)
	{
	case SkillBuildingEffect::EngineerCapture:
		this->ApplyEngineerBuildingEffect(building, casterOwner);
		break;

	case SkillBuildingEffect::SpyInfiltrate:
		if (!building->Type->Spyable)
		{

			return;
		}
	{
		using InfiltratedByFn = void(__thiscall*)(BuildingClass*, HouseClass*);
		static const auto infiltratedBy =
			reinterpret_cast<InfiltratedByFn>(0x4571E0);
		infiltratedBy(building, casterOwner);

	}
		break;

	default:
		break;
	}
}

void SkillStatus::ApplyEngineerBuildingEffect(BuildingClass* building, HouseClass* newOwner)
{
	if (!building || !building->Type || !building->Owner || !newOwner)
	{

		return;
	}

	const bool neutral = building->Owner->IsNeutral();
	const bool friendly = !neutral
		&& (building->Owner == newOwner
			|| building->Owner->IsAlliedWith(newOwner));


	auto repairBuilding = [&]()
	{
		// Original engineer repair path: same BuildingClass vtable slot used
		// for friendly repair.
		using RepairFn = void(__thiscall*)(BuildingClass*);
		void** vtable = *reinterpret_cast<void***>(building);
		RepairFn repair = reinterpret_cast<RepairFn>(vtable[0x40C / sizeof(void*)]);
		if (!repair)
		{
			return;
		}

		repair(building);
		building->ToggleDamagedAnims(building->Health < building->Type->Strength);
		if (building->Health >= building->Type->Strength)
		{
			for (AnimClass*& fire : building->DamageFireAnims)
			{
				if (fire)
				{
					fire->TimeToDie = true;
				}
			}
			building->RequiresDamageFires = false;

			if (AnimClass* activeTwo = building->GetAnim(BuildingAnimSlot::ActiveTwo))
			{
				activeTwo->TimeToDie = true;
			}

			auto stopParticle = [](ParticleSystemClass*& system)
			{
				if (system)
				{
					system->TimeToDie = true;
				}
			};
			stopParticle(building->DamageParticleSystem);
			stopParticle(building->FireParticleSystem);
			stopParticle(building->SparkParticleSystem);

			if (RulesClass::Instance)
			{
				const CoordStruct& center = building->Location;
				for (AnimClass* anim : *AnimClass::Array)
				{
					if (!anim || !anim->Type)
					{
						continue;
					}
					const auto& types = RulesClass::Instance->DamageFireTypes;
					if (std::find(types.begin(), types.end(), anim->Type) == types.end())
					{
						continue;
					}
					const CoordStruct& pos = anim->Location;
					const int dx = pos.X - center.X;
					const int dy = pos.Y - center.Y;
					if (anim->OwnerObject != building && dx * dx + dy * dy > 1024 * 1024)
					{
						continue;
					}
					anim->TimeToDie = true;
				}
			}
		}

	};

	// Friendly and neutral non-capturable buildings are repair targets.
	// Neutral civilian houses are not Capturable, but original engineers
	// still repair them to full health.
	if (friendly || (neutral && !building->Type->Capturable))
	{
		repairBuilding();
		return;
	}

	if (!building->Type->Capturable)
	{
		return;
	}

	building->SetOwningHouse(newOwner, false);
}

void SkillStatus::ApplyOwnershipTransfer(TechnoClass* subject, HouseClass* newOwner)
{
	if (!subject || !subject->Owner || !newOwner || subject->Owner == newOwner)
	{
		return;
	}

	// Buildings keep the engineer semantics: repair friendly, capture enemy.
	if (BuildingClass* building = abstract_cast<BuildingClass*>(subject))
	{

		this->ApplyEngineerBuildingEffect(building, newOwner);
		return;
	}

	// Unit/infantry/aircraft: engine ownership transfer, then clear old orders
	// so the new owner does not inherit a stale attack/move command.
	subject->SetOwningHouse(newOwner, true);
	subject->SetTarget(nullptr);
	subject->SetDestination(nullptr, false);
}

void SkillStatus::ApplyOwnerTransfer(const SkillTypeData* data, const SkillStageData& stage,
	TargetClass target, CellStruct cell)
{
	if (!data || stage.OwnerTransfer == SkillOwnerTransfer::None
		|| !this->pTechno || !this->pTechno->Owner)
	{
		return;
	}



	AbstractClass* targetObject = target.As_Object();
	if (!targetObject)
	{
		if (CellClass* pCell = MapClass::Instance->TryGetCellAt(cell))
		{
			targetObject = pCell->GetContent();
		}
	}
	TechnoClass* targetTechno = abstract_cast<TechnoClass*>(targetObject);
	if (!targetTechno || !targetTechno->Owner || targetTechno == this->pTechno
		|| !this->IsValidTarget(data->Id, targetTechno))
	{

		return;
	}



	if (stage.OwnerTransfer == SkillOwnerTransfer::ToCaster)
	{
		// Caster captures the target.
		this->ApplyOwnershipTransfer(targetTechno, this->pTechno->Owner);
	}
	else if (stage.OwnerTransfer == SkillOwnerTransfer::ToTarget)
	{
		// Target's House captures the caster.
		this->ApplyOwnershipTransfer(this->pTechno, targetTechno->Owner);
	}
}

void SkillStatus::InitStageRuntime(const SkillTypeData* data, const SkillStageData& stage, SkillStageRuntime& runtime,
	TargetClass target, CellStruct cell)
{
	runtime = {};
	runtime.Timer = stage.Infinite ? -1 : std::max(1, stage.Duration);
	runtime.WeaponTimers.resize(stage.Weapons.size());
	for (size_t i = 0; i < stage.Weapons.size(); ++i)
	{
		runtime.WeaponTimers[i] = stage.Weapons[i].Interval;
		if (stage.Weapons[i].Interval <= 0)
		{
			this->ApplyWeaponEffect(data, stage.Weapons[i].Weapon, target, cell, stage.Settings);
		}
	}
	runtime.AttachTimers.resize(stage.AttachEffects.size());
	for (size_t i = 0; i < stage.AttachEffects.size(); ++i)
	{
		runtime.AttachTimers[i] = stage.AttachEffects[i].Interval;
		if (stage.AttachEffects[i].Interval <= 0)
		{
			this->ApplyAttachEffect(data, stage.AttachEffects[i].SingleEffectList, target, cell, stage.Settings);
		}
	}
	runtime.RemoveTimers.resize(stage.RemoveEffects.size());
	for (size_t i = 0; i < stage.RemoveEffects.size(); ++i)
	{
		runtime.RemoveTimers[i] = stage.RemoveEffects[i].Interval;
	}
	this->InitSpawnTimers(stage.Spawns, runtime.SpawnTimers);
}

void SkillStatus::TickStageRuntime(const SkillTypeData* data, const SkillStageData& stage,
	SkillStageRuntime& runtime, TargetClass target, CellStruct cell, bool consumeReady)
{
	for (size_t i = 0; i < stage.Weapons.size() && i < runtime.WeaponTimers.size(); ++i)
	{
		const int interval = stage.Weapons[i].Interval;
		if (interval <= 0)
		{
			continue;
		}
		if (--runtime.WeaponTimers[i] <= 0)
		{
			this->ApplyWeaponEffect(data, stage.Weapons[i].Weapon, target, cell, stage.Settings);
			runtime.WeaponTimers[i] = interval;
		}
	}
	for (size_t i = 0; i < stage.AttachEffects.size() && i < runtime.AttachTimers.size(); ++i)
	{
		const int interval = stage.AttachEffects[i].Interval;
		if (interval <= 0)
		{
			continue;
		}
		if (--runtime.AttachTimers[i] <= 0)
		{
			this->ApplyAttachEffect(data, stage.AttachEffects[i].SingleEffectList, target, cell, stage.Settings);
			runtime.AttachTimers[i] = interval;
		}
	}
	for (size_t i = 0; i < stage.RemoveEffects.size() && i < runtime.RemoveTimers.size(); ++i)
	{
		const int interval = stage.RemoveEffects[i].Interval;
		if (interval <= 0)
		{
			continue;
		}
		if (--runtime.RemoveTimers[i] <= 0)
		{
			if (!stage.RemoveEffects[i].SingleEffectList.empty())
			{
				if (AttachEffect* ae = this->GetAE())
				{
					ae->DetachByName(stage.RemoveEffects[i].SingleEffectList, false);
				}
			}
			runtime.RemoveTimers[i] = interval;
		}
	}
	this->TickSpawnTimers(data, stage.Spawns, runtime.SpawnTimers,
		cell, consumeReady, stage.KillOccupying, stage.SpawnOnTerrains);
}

void SkillStatus::ApplyAttachEffect(const SkillTypeData* data, const std::vector<std::string>& effects,
	TargetClass target, CellStruct cell, const SkillEffectSettings& settings)
{
	if (!data || effects.empty() || !this->pTechno)
	{
		return;
	}

	const SkillEffectSettings& cfg = settings;
	AbstractClass* pTarget = this->ResolveEffectTarget(data, target, cell);
	if (!pTarget)
	{
		return;
	}

	TechnoClass* aeTarget = nullptr;
	if (cfg.AttachEffectTargetType == SkillEffectTargetType::Self)
	{
		aeTarget = this->pTechno;
	}
	else if (cfg.AttachEffectTargetType == SkillEffectTargetType::Target)
	{
		aeTarget = abstract_cast<TechnoClass*>(pTarget);
	}
	else if (data->Type == SkillType::Self)
	{
		aeTarget = this->pTechno;
	}
	else if (data->Type == SkillType::Target)
	{
		aeTarget = abstract_cast<TechnoClass*>(pTarget);
		if (!aeTarget)
		{

		}
	}

	if (aeTarget && aeTarget != this->pTechno && data->Type == SkillType::Target
		&& !this->IsManualForceFireActive()
		&& !this->IsValidTarget(data->Id, aeTarget))
	{
		return;
	}
	if (aeTarget)
	{
		if (AttachEffect* ae = GetAEManager<TechnoExt>(aeTarget))
		{
			ae->Attach(effects, {}, false, this->pTechno, this->pTechno->Owner,
				CoordStruct::Empty, -1, false, data->Id);
		}
	}
}

void SkillStatus::ApplyStageHooks(const SkillTypeData* data, const SkillStageHooks& hooks,
	bool start, TargetClass target, CellStruct cell, const SkillEffectSettings& settings)
{
	if (!data || !this->pTechno)
	{
		return;
	}

	const std::vector<WeaponTypeClass*>& weapons =
		start ? hooks.StartWeapons : hooks.EndWeapons;
	for (WeaponTypeClass* weapon : weapons)
	{
		this->ApplyWeaponEffect(data, weapon, target, cell, settings);
	}

	const std::vector<std::string>& effects =
		start ? hooks.StartAttachEffects : hooks.EndAttachEffects;
	if (!effects.empty())
	{
		this->ApplyAttachEffect(data, effects, target, cell, settings);
	}
}
void SkillStatus::ClearEngineTarget(bool guard)
{
	if (!this->pTechno)
	{
		return;
	}
	this->pTechno->SetTarget(nullptr);
	if (guard)
	{
		this->pTechno->Guard();
	}
}

void SkillStatus::ClearRecordedClickPoint()
{
	this->RecordedPoint = {};
	this->ActiveRecordedPoint = {};
}

void SkillStatus::ApplyStageTarget(const SkillTypeData* data, const SkillStageData& stage,
	uint8_t targetKind, TargetClass target, CellStruct cell)
{
	if (!data || !this->pTechno)
	{
		return;
	}
	if (targetKind == 0)
	{
		// Self/Production keep their existing attack target untouched.
		return;
	}
	int mode = stage.SetTarget;
	if (mode < 0)
	{
		mode = data->SetTarget ? 1 : 0;
	}
	if (mode != 1)
	{
		return;
	}
	AbstractClass* attackTarget = target.As_Object();
	if (!attackTarget)
	{
		attackTarget = MapClass::Instance->GetCellAt(cell);
	}
	if (attackTarget)
	{
		this->pTechno->SetTarget(attackTarget);
		this->pTechno->QueueMission(Mission::Attack, false);
	}
}

void SkillStatus::ExecuteCast(uint64_t skillId, uint8_t targetKind, CellStruct cell, TargetClass target, bool autoCast)
{


	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!data)
	{
		return;
	}
	if (!this->CanCastByDesignators(skillId, cell, true))
	{
		SkillStatus::PlayFailFeedback(data);
		return;
	}
	if (data->HasBuildingEffect()
		&& (targetKind != 2
			|| !abstract_cast<BuildingClass*>(target.As_Object())))
	{
		SkillStatus::PlayFailFeedback(SkillTypeRegistry::Get(skillId));
		return;
	}
	if (data->HasOwnerTransfer() && targetKind != 2)
	{
		SkillStatus::PlayFailFeedback(SkillTypeRegistry::Get(skillId));
		return;
	}
	const bool forceFire = this->IsManualForceFireActive();
	const bool kindOk =
		((data->Type == SkillType::Self || IsProductionSkill(data)) && targetKind == 0)
		|| (data->Type == SkillType::Target
			&& (targetKind == 2
				|| ((data->AllowGround || (forceFire && data->AllowGroundTarget)) && targetKind == 1)
				|| (data->UseOnSelf && targetKind == 0)));
	if (!kindOk)
	{
		SkillStatus::PlayFailFeedback(SkillTypeRegistry::Get(skillId));
		return;
	}
	if (data->Type == SkillType::Target && targetKind != 0
		&& !this->IsCellAllowed(skillId, cell))
	{
		SkillStatus::PlayFailFeedback(SkillTypeRegistry::Get(skillId));
		return;
	}
	if (data->Type == SkillType::Self && this->pTechno
		&& !IsLandAllowed(data, CellClass::Coord2Cell(this->pTechno->GetCoords())))
	{
		SkillStatus::PlayFailFeedback(SkillTypeRegistry::Get(skillId));
		return;
	}

	if (data->Type == SkillType::Target && targetKind == 2
		&& !forceFire
		&& !this->IsValidTarget(skillId, target.As_Object()))
	{
		SkillStatus::PlayFailFeedback(SkillTypeRegistry::Get(skillId));
		return;
	}

	if (data->RecordClickPoint)
	{
		RecordedClickPoint recorded{};
		if (targetKind == 2)
		{
			if (ObjectClass* obj = abstract_cast<ObjectClass*>(target.As_Object()))
			{
				recorded.Valid = true;
				recorded.IsObject = true;
				recorded.Target = target;
			}
		}
		else if (targetKind == 1)
		{
			recorded.Valid = true;
			recorded.Cell = cell;
		}
		if (recorded.Valid)
		{
			this->RecordedPoint = recorded;
			this->ActiveRecordedPoint = {};
		}
	}

	if (data->UseRecordedPoint && this->RecordedPoint.Valid)
	{
		this->ActiveRecordedPoint = this->RecordedPoint;
		this->RecordedPoint = {};
	}

	if (!this->IsAimingReady(data, targetKind, cell, target))
	{
		if (!this->CanCast(skillId))
		{
			return;
		}

		if (!this->Pending.Aiming)
		{
			const int preserveSlot = (this->Pending.Active && this->Pending.SkillId == skillId)
				? this->Pending.Ctx.Slot : this->Ctx.Slot;
			const bool preserveConsumed = this->Pending.Active
				&& this->Pending.SkillId == skillId
				&& this->Pending.ReadyConsumed;
			if (this->Pending.Active)
			{
				this->CancelPendingCast(true, this->Pending.SkillId == skillId);
			}
			this->ReportUiChange(skillId, SkillUiChangeKind::PendingStart,
				0, 1, "execute-aim");
			this->Pending = {};
			this->Pending.Active = true;
			this->Pending.Aiming = true;
			this->Pending.SkillId = skillId;
			this->Pending.Kind = targetKind;
			this->Pending.Cell = cell;
			this->Pending.Target = target;
			this->Pending.AutoCast = autoCast;
			this->Pending.ReadyConsumed = preserveConsumed;
			this->Pending.Ctx = { this->Ctx.Channel, preserveSlot, forceFire };
			if (!autoCast)
			{
				this->pTechno->Guard();
			}
		}
		this->UpdateAim(data, targetKind, cell, target);
		return;
	}

	if (!this->CanCast(skillId))
	{

		return;
	}

	if (this->Pending.Active && this->Pending.SkillId != skillId)
	{
		this->CancelPendingCast();
	}
	if (!this->Pending.Active)
	{
		this->Pending.ReadyConsumed = false;
	}
	const bool announcePending = !this->Pending.Active;

	if (data->Windup.Duration > 0)
	{
		this->ApplyTeleport(data, data->Windup, cell);
		this->BeginStage(data, data->Windup, this->Pending.Windup,
			targetKind, cell, target, autoCast, false);

		if (FootClass* foot = abstract_cast<FootClass*>(this->pTechno))
		{
			foot->StopMoving();
		}
		if (!autoCast)
		{
			this->pTechno->Guard();
		}
		this->StartStageAnim(data->Windup, true);
		if (announcePending)
		{
			this->ReportUiChange(skillId, SkillUiChangeKind::PendingStart,
				0, 1, "execute-cast");
		}
		return;
	}

	if (!this->CanSpawnAt(data, cell))
	{
		SkillStatus::PlayFailFeedback(SkillTypeRegistry::Get(skillId));
		return;
	}

	if (this->IsReadyNextBlocked(data->Id))
	{
		SkillStatus::PlayFailFeedback(data);
		return;
	}


	if (!this->Pay(data))
	{
		SkillStatus::PlayFailFeedback(SkillTypeRegistry::Get(skillId));
		return;
	}

	if (announcePending)
	{
		this->ReportUiChange(skillId, SkillUiChangeKind::PendingStart,
			0, 1, "execute-cast");
	}
	++this->CastAdmissionSerial;
	this->StartChannel(data, targetKind, cell, target, autoCast);
	if (!this->Pending.Active)
	{
		this->Pending.ReadyConsumed = false;
		this->PendingReadyProduction = 0;
		if (announcePending)
		{
			this->ReportUiChange(skillId, SkillUiChangeKind::PendingEnd,
				1, 0, "execute-cast-end");
		}
	}
}

void SkillStatus::RequestCast(uint64_t skillId, uint8_t targetKind, CellStruct cell, TargetClass target, bool autoCast)
{


	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	const bool canCast = data && this->pTechno && this->CanCast(skillId);
	if (data && data->CostHealth > 0)
	{

	}
	if (!data || !this->pTechno || !canCast)
	{
		return;
	}
	if (this->IsReadyNextBlocked(data->Id))
	{
		SkillStatus::PlayFailFeedback(data);
		return;
	}
	if (!this->CanCastByDesignators(skillId, cell, true))
	{
		SkillStatus::PlayFailFeedback(data);
		return;
	}

	if (data->HasBuildingEffect()
		&& (targetKind != 2
			|| !abstract_cast<BuildingClass*>(target.As_Object())))
	{
		SkillStatus::PlayFailFeedback(SkillTypeRegistry::Get(skillId));
		return;
	}
	if (data->HasOwnerTransfer() && targetKind != 2)
	{
		SkillStatus::PlayFailFeedback(SkillTypeRegistry::Get(skillId));
		return;
	}

	if (!autoCast && this->Pending.Active && this->Pending.AutoCast)
	{
		this->CancelPendingCast();
	}

	const bool kindOk =
		((data->Type == SkillType::Self || IsProductionSkill(data)) && targetKind == 0)
		|| (data->Type == SkillType::Target
			&& (targetKind == 2
				|| (data->AllowGround && targetKind == 1)
				|| (data->UseOnSelf && targetKind == 0)));
	if (!kindOk)
	{
		SkillStatus::PlayFailFeedback(SkillTypeRegistry::Get(skillId));
		return;
	}

	if (data->Type == SkillType::Target && targetKind == 2 && !this->IsValidTarget(skillId, target.As_Object()))
	{
		SkillStatus::PlayFailFeedback(SkillTypeRegistry::Get(skillId));
		return;
	}

	if (data->Type == SkillType::Self)
	{
		this->ExecuteCast(skillId, targetKind, cell, target, autoCast);
		return;
	}

	if (data->Range > 0 && !this->IsInRangeForSkill(data, cell, data->Range, data->MinRange))
	{
		if (data->UseRecordedPointForRange
			|| !abstract_cast<FootClass*>(this->pTechno))
		{
			SkillStatus::PlayFailFeedback(data);

			return;
		}
		if (this->Pending.Active)
		{
			this->CancelPendingCast();
		}
		this->ReportUiChange(skillId, SkillUiChangeKind::PendingStart,
			0, 1, "request-approach");
		this->Pending = {};
		this->Pending.Active = true;
		this->Pending.SkillId = skillId;
		this->Pending.Kind = targetKind;
		this->Pending.Cell = cell;
		this->Pending.Target = target;
		this->Pending.AutoCast = autoCast;
		this->Pending.Ctx = { this->Ctx.Channel, this->Ctx.Slot, this->IsManualForceFireActive() };

		// MinRange takes priority over any approach mode: back off first.
		if (this->IsTooCloseForSkill(data, cell, data->MinRange))
		{
			if (data->UseRecordedPointForRange)
			{
				SkillStatus::PlayFailFeedback(data);
				return;
			}
			this->Pending.Retreating = true;
			this->MoveAwayFromTarget(cell, data->MinRange + 1);
			return;
		}

		if (data->ApproachTarget && targetKind == 2)
		{
			AbstractClass* approachTarget = target.As_Object();
			if (!approachTarget || !this->StartEngineApproach(approachTarget))
			{
				this->CancelPendingCast();

			}
			return;
		}

		this->Pending.RangeApproach = true;
		AbstractClass* moveDest = nullptr;
		if (targetKind == 2)
		{
			moveDest = target.As_Object();
		}
		if (!moveDest)
		{
			moveDest = MapClass::Instance->TryGetCellAt(cell);
		}
		if (!this->IssueSimMoveTo(moveDest))
		{
			this->CancelPendingCast();
		}
		return;
	}

	this->ExecuteCast(skillId, targetKind, cell, target, autoCast);
}

void SkillStatus::SetAutoCastEnabled(uint64_t skillId, bool enabled)
{
	SkillRuntime* runtime = this->GetRuntime(skillId);
	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	const bool aiAutoCast = data && data->AutoCastForAI
		&& this->pTechno && this->pTechno->Owner
		&& !this->pTechno->Owner->IsControlledByHuman();
	if (!runtime || !data || (!data->AutoCast && !aiAutoCast))
	{
		return;
	}

	if (runtime->AutoCastEnabled != enabled)
	{
		this->ReportUiChange(skillId, SkillUiChangeKind::AutoCastToggle,
			runtime->AutoCastEnabled ? 1 : 0, enabled ? 1 : 0, "autocast");
		if (enabled)
		{
			++this->AutoCastEnabledCount;
		}
		else if (this->AutoCastEnabledCount > 0)
		{
			--this->AutoCastEnabledCount;
		}
	}
	runtime->AutoCastEnabled = enabled;
	runtime->AutoCastTimer = 0;
	if (!enabled && this->Pending.Active && this->Pending.AutoCast)
	{
		this->CancelPendingCast();
	}
}
bool SkillStatus::IsValidTarget(uint64_t skillId, AbstractClass* target)
{
	return this->IsValidTargetWithMarks(skillId, target, nullptr);
}

bool SkillStatus::IsValidTargetWithMarks(uint64_t skillId, AbstractClass* target,
	const std::vector<std::string>* cachedMarks)
{
	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	TechnoClass* techno = abstract_cast<TechnoClass*>(target);
	if (!data || data->Type != SkillType::Target || !techno)
	{
		return false;
	}

	if (!techno->IsAlive || techno->InLimbo)
	{
		return false;
	}
	if (!this->IsCellAllowed(skillId, CellClass::Coord2Cell(techno->GetCoords())))
	{
		return false;
	}

	if (data->HasBuildingEffect())
	{
		// BuildingEffect is architecture-level: only BuildingClass is legal.
		// Ownership is still controlled by the normal Affects* switches.
		BuildingClass* building = abstract_cast<BuildingClass*>(target);
		if (!building || !building->Owner || !this->pTechno || !this->pTechno->Owner)
		{
			return false;
		}
		if (!data->TargetFilter.CanAffectHouse(
			this->pTechno->Owner, building->Owner)
			|| !data->TargetFilter.CanAffectType(building))
		{
			return false;
		}
		if (data->TargetFilter.HasMarks())
		{
			if (cachedMarks)
			{
				if (!data->TargetFilter.OnMark(*cachedMarks))
				{
					return false;
				}
			}
			else
			{
				std::vector<std::string> marks{};
				if (AttachEffect* targetAE = GetAEManager<TechnoExt>(building))
				{
					targetAE->GetMarks(marks);
				}
				if (!data->TargetFilter.OnMark(marks))
				{
					return false;
				}
			}
		}
		return true;
	}

	const bool airborne = techno->IsInAir();
	if ((airborne && !data->AllowAir) || (!airborne && !data->AllowGroundTarget))
	{
		return false;
	}

	if (!data->TargetFilter.CanAffectHouse(this->pTechno->Owner, techno->Owner)
		|| !data->TargetFilter.CanAffectType(techno))
	{
		return false;
	}

	const Armor armor = techno->GetTechnoType()->Armor;
	const int armorIndex = static_cast<int>(armor);
	if (armorIndex >= 0 && armorIndex < 11)
	{
		if (data->Versus[armorIndex] == 0)
		{
			return false;
		}
	}
	else
	{
		const std::string armorName = lowercase(WarheadTypeExt::TypeData::GetArmorName(armor));
		auto it = data->VersusCustom.find(armorName);
		if (it != data->VersusCustom.end() && it->second == 0)
		{
			return false;
		}
	}

	if (data->TargetFilter.HasMarks())
	{
		if (cachedMarks)
		{
			if (!data->TargetFilter.OnMark(*cachedMarks))
			{
				return false;
			}
		}
		else
		{
			std::vector<std::string> marks{};
			if (AttachEffect* targetAE = GetAEManager<TechnoExt>(techno))
			{
				targetAE->GetMarks(marks);
			}
			if (!data->TargetFilter.OnMark(marks))
			{
				return false;
			}
		}
	}

	return true;
}
bool SkillStatus::IsLandAllowed(const SkillTypeData* data, const CellStruct& cell)
{
	if (!data || data->NotAffectLands.empty())
	{
		return true;
	}
	CellClass* pCell = MapClass::Instance->TryGetCellAt(cell);
	if (!pCell)
	{
		return false;
	}
	LandType land = pCell->LandType;
	if (land == LandType::Water && (pCell->Flags & CellFlags::Bridge))
	{
		land = LandType::Road;
	}
	return !data->IsLandBlocked(land);
}

bool SkillStatus::IsCellAllowed(uint64_t skillId, const CellStruct& cell)
{
	const SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!data || !this->pTechno || !this->pTechno->Owner)
	{
		return false;
	}
	if (!IsLandAllowed(data, cell))
	{
		return false;
	}
	if (!data->SubjectToCliffs && !data->SubjectToWalls)
	{
		return true;
	}
	CellClass* target = MapClass::Instance->TryGetCellAt(cell);
	CellClass* source = MapClass::Instance->TryGetCellAt(this->pTechno->GetCoords());
	if (!source || !target)
	{
		return false;
	}
	const CellStruct start = CellClass::Coord2Cell(this->pTechno->GetCoords());
	int x0 = static_cast<int>(start.X);
	int y0 = static_cast<int>(start.Y);
	const int x1 = static_cast<int>(cell.X);
	const int y1 = static_cast<int>(cell.Y);
	const int dx = std::abs(x1 - x0);
	const int sx = x0 < x1 ? 1 : -1;
	const int dy = -std::abs(y1 - y0);
	const int sy = y0 < y1 ? 1 : -1;
	int err = dx + dy;
	CellClass* previous = source;
	while (x0 != x1 || y0 != y1)
	{
		const int e2 = 2 * err;
		if (e2 >= dy)
		{
			err += dy;
			x0 += sx;
		}
		if (e2 <= dx)
		{
			err += dx;
			y0 += sy;
		}
		CellClass* current = MapClass::Instance->TryGetCellAt(
			CellStruct{ static_cast<short>(x0), static_cast<short>(y0) });
		if (!current)
		{
			continue;
		}
		if (data->SubjectToCliffs && previous
			&& current != source
			&& TrajectoryHelper::IsCliffHit(source, previous, current))
		{
			return false;
		}
		if (data->SubjectToWalls
			&& TrajectoryHelper::IsWallHit(source, current, target, this->pTechno->Owner))
		{
			return false;
		}
		previous = current;
	}
	return true;
}

bool SkillStatus::ForceCast(uint64_t skillId, uint8_t targetKind,
	CellStruct cell, TargetClass target)
{
	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!data || !this->pTechno || !this->pTechno->IsAlive || this->pTechno->InLimbo)
	{
		return false;
	}
	if (!this->CanCastByDesignators(skillId, cell, true))
	{
		return false;
	}
	if (IsProductionSkill(data))
	{
		return false;
	}
	const bool kindOk =
		((data->Type == SkillType::Self || IsProductionSkill(data)) && targetKind == 0)
		|| (data->Type == SkillType::Target
			&& (targetKind == 2
				|| (data->AllowGround && targetKind == 1)
				|| (data->UseOnSelf && targetKind == 0)));
	if (!kindOk)
	{
		return false;
	}
	if (data->HasBuildingEffect()
		&& (targetKind != 2 || !abstract_cast<BuildingClass*>(target.As_Object())))
	{
		return false;
	}
	if (data->HasOwnerTransfer() && targetKind != 2)
	{
		return false;
	}
	if (data->Type == SkillType::Target && targetKind == 2
		&& !this->IsValidTarget(skillId, target.As_Object()))
	{
		return false;
	}
	if (data->Type == SkillType::Target && targetKind != 0
		&& !this->IsCellAllowed(skillId, cell))
	{
		return false;
	}
	if (data->Type == SkillType::Self
		&& !IsLandAllowed(data, CellClass::Coord2Cell(this->pTechno->GetCoords())))
	{
		return false;
	}

	// Forced cast: no cost, cooldown, charge, range, aiming or UI event.
	// It reuses the skill's stage effects and target validation only.
	this->ApplyTeleport(data, data->Cast, cell);
	this->ApplyStageHooks(data, data->Cast.Hooks, true, target, cell, data->Cast.Settings);
	for (const SkillChannelWeaponData& weapon : data->Cast.Weapons)
	{
		this->ApplyWeaponEffect(data, weapon.Weapon, target, cell, data->Cast.Settings);
	}
	for (const SkillChannelAttachData& effect : data->Cast.AttachEffects)
	{
		this->ApplyAttachEffect(data, effect.SingleEffectList, target, cell, data->Cast.Settings);
	}
	this->FinishStage(data, data->Cast, cell, target, false, true);
	return true;
}

bool SkillStatus::ForceCastAttackTarget(uint64_t sourceSkillId)
{
	if (!this->pTechno || !this->pTechno->IsAlive || this->pTechno->InLimbo
		|| sourceSkillId == 0)
	{
		return false;
	}
	SkillTypeData* data = SkillTypeRegistry::Get(sourceSkillId);
	if (!data || data->Type != SkillType::Target)
	{
		return false;
	}
	AbstractClass* attackTarget = this->pTechno->Target;
	if (!attackTarget)
	{
		return false;
	}
	if (data->HasBuildingEffect()
		&& !abstract_cast<BuildingClass*>(attackTarget))
	{
		return false;
	}
	if (!this->IsValidTarget(sourceSkillId, attackTarget))
	{
		return false;
	}
	const CellStruct cell = CellClass::Coord2Cell(attackTarget->GetCoords());
	if (!this->IsCellAllowed(sourceSkillId, cell))
	{
		return false;
	}
	TargetClass target(attackTarget);
	// External skill: no ownership/pending check. Build a fresh pending and
	// aim it at the engine attack target of the AE victim.
	this->Pending = {};
	this->Pending.Active = true;
	this->Pending.SkillId = sourceSkillId;
	this->Pending.Kind = 2;
	this->Pending.Cell = cell;
	this->Pending.Target = target;
	this->Pending.AutoCast = true;
	this->StartCast(data, 2, cell, target, true);
	if (this->Pending.Cast.Timer <= 0)
	{
		this->Pending = {};
	}
	return true;
}
bool SkillStatus::IsAutoCastEnabled(uint64_t skillId)
{
	SkillRuntime* runtime = this->GetRuntime(skillId);
	return runtime && runtime->AutoCastEnabled;
}

bool SkillStatus::HasPendingCast() const
{
	return this->Pending.Active;
}

void SkillStatus::CancelPendingCast(bool report, bool keepReadyContext)
{
	this->StopActionAnim();
	const uint64_t pendingSkill = this->Pending.SkillId;
	const bool pendingActive = this->Pending.Active;
	const bool keepConsumed = keepReadyContext && this->Pending.ReadyConsumed;
	this->Pending = {};
	this->Pending.ReadyConsumed = keepConsumed;
	if (!keepReadyContext)
	{
		this->PendingReadyProduction = 0;
		for (auto& [skillId, prod] : this->Productions)
		{
			prod.PendingPlace = false;
			prod.PendingPlaceCell = {};
		}
	}
	this->ClearInfantryFacingLock();
	if (report && pendingActive && pendingSkill != 0)
	{
		this->ReportUiChange(pendingSkill, SkillUiChangeKind::PendingEnd,
			1, 0, "cancel-pending");
	}
}

bool SkillStatus::IsChanneling(uint64_t skillId) const
{
	if (!this->Pending.Active
		|| (skillId != 0 && this->Pending.SkillId != skillId))
	{
		return false;
	}
	const SkillTypeData* data = SkillTypeRegistry::Get(this->Pending.SkillId);
	return this->Pending.Channel.Timer > 0
		|| (data && data->Channel.Infinite);
}

bool SkillStatus::KillChanneling(const SkillChannelingFilter& filter)
{
	if (!this->IsChanneling(this->Pending.SkillId))
	{
		return false;
	}
	if (filter.KillAll)
	{

		this->CancelPendingCast();
		return true;
	}
	SkillTypeData* data = SkillTypeRegistry::Get(this->Pending.SkillId);
	if (!data)
	{
		return false;
	}

	auto typeMatches = [&](const std::string& name)
	{
		return uppercase(name) == uppercase(data->ID) || uppercase(name) == uppercase(data->Name);
	};
	bool typeOk = filter.AffectTypes.empty();
	for (const std::string& name : filter.AffectTypes)
	{
		if (typeMatches(name)) { typeOk = true; break; }
	}
	for (const std::string& name : filter.NotAffectTypes)
	{
		if (typeMatches(name)) { typeOk = false; break; }
	}
	if (!typeOk)
	{
		return false;
	}

	auto hasMark = [&](const std::string& mark)
	{
		for (const std::string& skillMark : data->Marks)
		{
			if (uppercase(mark) == uppercase(skillMark)) return true;
		}
		return false;
	};
	bool markOk = filter.AffectMarks.empty();
	for (const std::string& mark : filter.AffectMarks)
	{
		if (hasMark(mark)) { markOk = true; break; }
	}
	for (const std::string& mark : filter.NotAffectMarks)
	{
		if (hasMark(mark)) { markOk = false; break; }
	}
	if (!markOk)
	{
		return false;
	}


	this->CancelPendingCast();
	return true;
}

void SkillStatus::OnNewOrder()
{
	this->InvalidateWorkCache();
	if (this->Pending.Active && !this->Pending.IssuingCommand)
	{
		this->CancelPendingCast();
	}
	for (auto& [skillId, prod] : this->Productions)
	{
		if (prod.PendingPlace)
		{
			prod.PendingPlace = false;
			prod.PendingPlaceCell = {};
		}
	}
}

void SkillStatus::OnStopOrder()
{
	this->OnNewOrder();

	for (auto& [skillId, runtime] : this->Runtimes)
	{
		const SkillTypeData* data = runtime.Data
			? runtime.Data : SkillTypeRegistry::Get(skillId);
		const int pauseFrames = std::max(15, data ? data->AutoCastInterval : 15);
		runtime.AutoCastTimer = std::max(runtime.AutoCastTimer, pauseFrames);
		for (SkillRuntimeChannel& ch : runtime.ExtraChannels)
		{
			ch.AutoCastTimer = std::max(ch.AutoCastTimer, pauseFrames);
		}
	}

	if (BuildingClass* bld = abstract_cast<BuildingClass*>(this->pTechno))
	{
		if (bld->IsAlive && !bld->InLimbo
			&& bld->CurrentMission != Mission::Construction
			&& bld->CurrentMission != Mission::Selling)
		{
			bld->SetTarget(nullptr);
			if (bld->CurrentMission == Mission::Attack
				|| bld->QueuedMission == Mission::Attack)
			{
				bld->QueueMission(Mission::Guard, false);
				bld->NextMission();
			}
		}
	}
}

void SkillStatus::OnOwnerChanged(HouseClass* oldOwner, HouseClass* newOwner)
{
	(void)oldOwner;
	this->InvalidateWorkCache();
	if (this->Pending.Active)
	{
		this->CancelPendingCast(true, false);
	}
	this->PendingReadyProduction = 0;
	this->ClearRecordedClickPoint();
	this->CastQueue.clear();
	this->CastQueueCursors.clear();

	if (!this->Productions.empty() || !this->ProductionQueues.empty())
	{
		for (const auto& [skillId, prod] : this->Productions)
		{
			(void)prod;
			this->StopFactoryProduction(skillId);
		}
		this->Productions.clear();
		this->ProductionQueues.clear();
	}

	const bool humanControlled = newOwner && newOwner->IsControlledByHuman();
	this->AutoCastEnabledCount = 0;
	for (auto& [skillId, runtime] : this->Runtimes)
	{
		const SkillTypeData* data = runtime.Data
			? runtime.Data : SkillTypeRegistry::Get(skillId);
		if (data && data->AutoCastForAI && !data->AutoCast)
		{
			runtime.AutoCastEnabled = !humanControlled;
			runtime.AutoCastTimer = 0;
		}
		if (runtime.AutoCastEnabled)
		{
			++this->AutoCastEnabledCount;
		}
	}

	this->UpdateCostWatchers();
	this->RefreshLimboTimerWatcher();
	this->RefreshComponentActivity();
}

void SkillStatus::LockChannel()
{
	if (!this->pTechno || !this->IsChanneling(this->Pending.SkillId))
	{
		return;
	}

	if (FootClass* foot = abstract_cast<FootClass*>(this->pTechno))
	{
		if (foot->Destination || (foot->Locomotor && foot->Locomotor->Is_Moving()))
		{
			foot->StopMoving();
		}
	}

	if (this->pTechno->CurrentMission != Mission::Guard)
	{
		this->Pending.IssuingCommand = true;
		this->pTechno->Guard();
		this->Pending.IssuingCommand = false;
	}
	if (this->pTechno->Target)
	{
		this->pTechno->SetTarget(nullptr);
	}

	CoordStruct targetPos = CellClass::Cell2Coord(this->Pending.Cell);
	if (ObjectClass* obj = this->Pending.Target.As_Object())
	{
		targetPos = obj->GetCoords();
	}
	const DirStruct desired = this->InfantryFacingLocked
		? DirStruct(this->InfantryLockedFacingRaw)
		: Point2Dir(this->pTechno->GetCoords(), targetPos);
	this->pTechno->PrimaryFacing.SetCurrent(desired);
}

bool SkillStatus::ResolveRecordedPointCoords(CoordStruct& out) const
{
	const RecordedClickPoint* point = nullptr;
	if (this->RecordedPoint.Valid)
	{
		point = &this->RecordedPoint;
	}
	else if (this->ActiveRecordedPoint.Valid)
	{
		point = &this->ActiveRecordedPoint;
	}
	if (!point)
	{
		return false;
	}
	if (point->IsObject)
	{
		TargetClass recordedTarget = point->Target;
		ObjectClass* object = abstract_cast<ObjectClass*>(recordedTarget.As_Object());
		if (!object || !object->IsAlive || object->InLimbo)
		{
			return false;
		}
		out = object->GetCoords();
		return true;
	}
	CellClass* cell = MapClass::Instance->TryGetCellAt(point->Cell);
	if (!cell)
	{
		return false;
	}
	out = cell->GetCoordsWithBridge();
	return true;
}

bool SkillStatus::IsInRangeFrom(const CellStruct& targetCell, int range, int minRange,
	const CoordStruct& origin)
{
	if (range <= 0)
	{
		return true;
	}
	const CoordStruct targetPos = CellClass::Cell2Coord(targetCell);
	const long long dx = static_cast<long long>(targetPos.X) - origin.X;
	const long long dy = static_cast<long long>(targetPos.Y) - origin.Y;
	const long long distanceSq = dx * dx + dy * dy;
	const long long minDistance = static_cast<long long>(minRange) * 256;
	const long long maxDistance = static_cast<long long>(range) * 256;
	if (minRange > 0 && distanceSq < minDistance * minDistance)
	{
		return false;
	}
	return distanceSq <= maxDistance * maxDistance;
}

bool SkillStatus::IsTooCloseFrom(const CellStruct& targetCell, int minRange,
	const CoordStruct& origin)
{
	if (minRange <= 0)
	{
		return false;
	}
	const CoordStruct targetPos = CellClass::Cell2Coord(targetCell);
	const long long dx = static_cast<long long>(targetPos.X) - origin.X;
	const long long dy = static_cast<long long>(targetPos.Y) - origin.Y;
	const long long minDistance = static_cast<long long>(minRange) * 256;
	return dx * dx + dy * dy < minDistance * minDistance;
}

bool SkillStatus::IsInRange(const CellStruct& targetCell, int range, int minRange)
{
	return this->pTechno
		&& this->IsInRangeFrom(targetCell, range, minRange, this->pTechno->GetCoords());
}

bool SkillStatus::IsTooClose(const CellStruct& targetCell, int minRange)
{
	return this->pTechno
		&& this->IsTooCloseFrom(targetCell, minRange, this->pTechno->GetCoords());
}

bool SkillStatus::GetRecordedPointCoords(CoordStruct& out) const
{
	return this->ResolveRecordedPointCoords(out);
}

bool SkillStatus::IsInRangeForSkill(const SkillTypeData* data, const CellStruct& targetCell,
	int range, int minRange)
{
	if (!this->pTechno)
	{
		return false;
	}
	CoordStruct origin = this->pTechno->GetCoords();
	if (data && data->UseRecordedPointForRange)
	{
		this->ResolveRecordedPointCoords(origin);
	}
	return this->IsInRangeFrom(targetCell, range, minRange, origin);
}

bool SkillStatus::IsTooCloseForSkill(const SkillTypeData* data, const CellStruct& targetCell,
	int minRange)
{
	if (!this->pTechno)
	{
		return false;
	}
	CoordStruct origin = this->pTechno->GetCoords();
	if (data && data->UseRecordedPointForRange)
	{
		this->ResolveRecordedPointCoords(origin);
	}
	return this->IsTooCloseFrom(targetCell, minRange, origin);
}

bool SkillStatus::IssueSimMoveTo(AbstractClass* destination)
{
	if (!this->pTechno || !destination)
	{
		return false;
	}
	FootClass* foot = abstract_cast<FootClass*>(this->pTechno);
	if (!foot)
	{
		return false;
	}
	this->Pending.IssuingCommand = true;
	this->pTechno->SetFocus(nullptr);
	foot->ClearSomeVector();
	this->pTechno->SetTarget(nullptr);
	this->pTechno->SetDestination(destination, true);
	this->pTechno->QueueMission(Mission::Move, false);
	this->Pending.IssuingCommand = false;
	return true;
}

void SkillStatus::MoveToRange(const CellStruct& targetCell, int range)
{
	(void)range;
	if (!this->pTechno)
	{
		return;
	}

	if (CellClass* pTargetCell = MapClass::Instance->TryGetCellAt(targetCell))
	{
		this->IssueSimMoveTo(pTargetCell);
	}
}
bool SkillStatus::IsAimingReady(const SkillTypeData* data, uint8_t targetKind, const CellStruct& cell, TargetClass target)
{
	if (!data || data->GetAimSettings().Weapon.OmniFire || data->Type == SkillType::Self || !this->pTechno)
	{
		return true;
	}
	if (this->pTechno->WhatAmI() == AbstractType::Building && !this->pTechno->HasTurret())
	{
		return true;
	}

	CoordStruct targetPos{};
	if (targetKind == 2)
	{
		ObjectClass* object = target.As_Object();
		if (!object)
		{
			return false;
		}
		targetPos = object->GetCoords();
	}
	else
	{
		targetPos = CellClass::Cell2Coord(cell);
	}

	const CoordStruct myPos = this->pTechno->GetCoords();
	if (targetPos.X == myPos.X && targetPos.Y == myPos.Y && targetPos.Z == myPos.Z)
	{
		return true;
	}

	FacingClass* facing = this->pTechno->HasTurret()
		? &this->pTechno->SecondaryFacing : &this->pTechno->PrimaryFacing;
	const DirStruct desired = Point2Dir(myPos, targetPos);
	return !facing->IsRotating() && IsFacingAligned(facing->Current(), desired);
}

void SkillStatus::UpdateAim(const SkillTypeData* data, uint8_t targetKind, const CellStruct& cell, TargetClass target)
{
	if (!data || data->GetAimSettings().Weapon.OmniFire || data->Type == SkillType::Self || !this->pTechno)
	{
		return;
	}

	CoordStruct targetPos{};
	if (targetKind == 2)
	{
		ObjectClass* object = target.As_Object();
		if (!object)
		{
			return;
		}
		targetPos = object->GetCoords();
	}
	else
	{
		targetPos = CellClass::Cell2Coord(cell);
	}

	const CoordStruct myPos = this->pTechno->GetCoords();
	if (targetPos.X == myPos.X && targetPos.Y == myPos.Y && targetPos.Z == myPos.Z)
	{
		return;
	}

	const DirStruct desired = Point2Dir(myPos, targetPos);
	if (this->pTechno->HasTurret())
	{
		this->pTechno->SecondaryFacing.SetDesired(desired);
	}
	else
	{
		this->pTechno->PrimaryFacing.SetDesired(desired);
	}
}
void SkillStatus::StartActionAnim(const SkillActionAnimData& action, bool shpOnly)
{
	if (!this->pTechno)
	{
		return;
	}

	if (shpOnly)
	{
		if (action.StartFrame <= 0 || action.FramesPerFacing <= 0)
		{
			return;
		}
		this->ActionSHP = true;
		this->ActionActive = true;
		g_ActiveActionStatus[this->pTechno] = this;
		this->RefreshComponentActivity();
		this->ActionLoop = action.Loop;
		this->ActionElapsed = 0;
		this->ActionStartFrame = action.StartFrame;
		this->ActionFramesPerFacing = action.FramesPerFacing;
		this->ActionFacings = action.Facings;
		this->ActionFrameRate = std::max(1, action.FrameRate);
	}
	else
	{
		if (InfantryClass* infantry = abstract_cast<InfantryClass*>(this->pTechno))
		{
			int startFrame = action.SeqStartFrame;
			int countFrames = action.SeqCountFrames;
			int facingMultiplier = action.SeqFacingMultiplier;

			if (countFrames <= 0)
			{
				return;
			}

			this->ActionSHP = false;
			this->ActionActive = true;
			g_ActiveActionStatus[this->pTechno] = this;
			this->RefreshComponentActivity();
			this->ActionOneShot = false;
			this->ActionLoop = action.Loop;
			this->ActionStartFrame = startFrame;
			this->ActionCountFrames = countFrames;
			this->ActionFacingMultiplier = facingMultiplier;
			this->ActionElapsed = 0;
			this->ActionFrameRate = std::max(1, action.FrameRate);
			this->ActionLoopInterval = action.LoopInterval > 0
				? action.LoopInterval
				: countFrames * this->ActionFrameRate;
			this->ActionLoopTimer = this->ActionLoopInterval;
		}
	}
}

void SkillStatus::ApplyTeleport(const SkillTypeData* data, const SkillStageData& stage, CellStruct cell)
{

	if (!data || !this->pTechno || !stage.TeleportEnabled
		|| stage.TeleportDistance < -1)
	{
		return;
	}
	const CellStruct from = CellClass::Coord2Cell(this->pTechno->GetCoords());
	CellStruct dest = cell;
	if (stage.TeleportDistance >= 0)
	{
		const long long dx = static_cast<long long>(cell.X) - from.X;
		const long long dy = static_cast<long long>(cell.Y) - from.Y;
		const long long distanceSq = dx * dx + dy * dy;
		const long long limit = stage.TeleportDistance;
		if (limit == 0)
		{
			dest = from;
		}
		else if (distanceSq > limit * limit)
		{
			const uint64_t length = IntegerSqrt(static_cast<uint64_t>(distanceSq));
			if (length == 0)
			{
				dest = from;
			}
			else
			{
				auto scaleComponent = [&](long long value) -> long long
				{
					const long long numerator = value * limit;
					const uint64_t absolute = static_cast<uint64_t>(
						numerator < 0 ? -numerator : numerator);
					const uint64_t rounded = (absolute + length / 2) / length;
					return numerator < 0
						? -static_cast<long long>(rounded)
						: static_cast<long long>(rounded);
				};
				dest.X = static_cast<short>(from.X + scaleComponent(dx));
				dest.Y = static_cast<short>(from.Y + scaleComponent(dy));
			}
		}
	}
	if (dest.X == from.X && dest.Y == from.Y)
	{
		return;
	}

	if (BuildingClass* building = abstract_cast<BuildingClass*>(this->pTechno))
	{
		const CoordStruct origin = building->GetCoords();
		building->BecomeUntargetable();
		building->BeingWarpedOut = true;
		if (building->Owner)
		{
			building->Owner->RecheckTechTree = true;
			building->Owner->RecheckPower = true;
		}
		building->DisableTemporal();
		building->UpdatePlacement(PlacementType::Redraw);
		building->Limbo();
		building->ActuallyPlacedOnMap = false;

		bool success = false;
		CellStruct landing = dest;
		for (size_t radius = 0; radius <= 12 && !success; ++radius)
		{
			for (CellSpreadEnumerator it(radius); it; ++it)
			{
				CellStruct candidate = dest;
				candidate.X = static_cast<short>(dest.X + (*it).X);
				candidate.Y = static_cast<short>(dest.Y + (*it).Y);
				if (!building->Type->CanCreateHere(candidate, building->Owner))
				{
					continue;
				}
				CellClass* pCell = MapClass::Instance->TryGetCellAt(candidate);
				if (!pCell)
				{
					continue;
				}
				++Unsorted::ScenarioInit;
				success = building->Unlimbo(pCell->GetCoordsWithBridge(), DirType::North);
				--Unsorted::ScenarioInit;
				if (success)
				{
					building->Place(false);
					landing = candidate;
					break;
				}
			}
		}

		if (!success)
		{
			++Unsorted::ScenarioInit;
			building->Unlimbo(origin, DirType::North);
			building->Place(false);
			--Unsorted::ScenarioInit;
			landing = from;

		}

		building->InLimbo = false;
		building->IsOnMap = true;
		building->ActuallyPlacedOnMap = true;
		building->NeedsRedraw = true;
		building->MarkForRedraw();
		building->BeingWarpedOut = false;
		building->EnableTemporal();
		building->UpdatePlacement(PlacementType::Redraw);
		if (building->Owner)
		{
			building->Owner->RecheckPower = true;
			building->Owner->RecheckTechTree = true;
		}

		return;
	}

	TechnoTypeClass* type = this->pTechno->GetTechnoType();
	const bool isJumpJet = type
		&& type->Locomotor == LocomotionClass::CLSIDs::Jumpjet;
	const bool keepHeight = isJumpJet || this->pTechno->IsInAir();

	CoordStruct landingPos{};
	if (!TryGetLandingPoint(this->pTechno, CellClass::Cell2Coord(dest),
		landingPos, false, true, nullptr, !keepHeight))
	{

		return;
	}

	const CoordStruct sourcePos = this->pTechno->GetCoords();
	if (keepHeight)
	{
		int height = this->pTechno->GetHeight();
		if (CellClass* sourceCell = MapClass::Instance->TryGetCellAt(sourcePos))
		{
			if (sourceCell->ContainsBridge())
			{
				height -= sourceCell->BridgeHeight;
			}
		}
		landingPos.Z += height;
	}

	this->pTechno->UnmarkAllOccupationBits(sourcePos);
	if (FootClass* foot = abstract_cast<FootClass*>(this->pTechno))
	{
		ForceStopMoving(foot);
	}
	this->pTechno->SetDestination(nullptr, true);
	if (!this->pTechno->InLimbo)
	{
		this->pTechno->Limbo();
	}
	if (!TryPutTechno(this->pTechno, landingPos, nullptr, false, true,
		false, true, nullptr, nullptr, nullptr, keepHeight, 0))
	{

		TryPutTechno(this->pTechno, sourcePos, nullptr, false, true,
			false, true, nullptr, nullptr, nullptr, keepHeight, 0);
	}
	else
	{
		const DirStruct travelDir = Point2Dir(sourcePos, landingPos);
		this->pTechno->PrimaryFacing.SetCurrent(travelDir);
		if (this->pTechno->HasTurret())
		{
			this->pTechno->SecondaryFacing.SetCurrent(travelDir);
		}
	}

}

void SkillStatus::LockInfantryFacing(uint8_t targetKind, TargetClass target, CellStruct cell)
{
	InfantryClass* infantry = abstract_cast<InfantryClass*>(this->pTechno);
	if (!infantry)
	{
		return;
	}
	DirStruct desired = infantry->PrimaryFacing.Current();
	if (targetKind != 0)
	{
		CoordStruct targetPos = CellClass::Cell2Coord(cell);
		if (ObjectClass* object = target.As_Object())
		{
			targetPos = object->GetCoords();
		}
		desired = Point2Dir(infantry->GetCoords(), targetPos);
	}
	infantry->PrimaryFacing.SetCurrent(desired);
	this->InfantryLockedFacingRaw = desired.Raw;
	this->InfantryFacingLocked = true;
}

void SkillStatus::HoldInfantryFacing()
{
	if (!this->InfantryFacingLocked)
	{
		return;
	}
	if (InfantryClass* infantry = abstract_cast<InfantryClass*>(this->pTechno))
	{
		infantry->PrimaryFacing.SetCurrent(
			DirStruct(this->InfantryLockedFacingRaw));
	}
}

void SkillStatus::ClearInfantryFacingLock()
{
	this->InfantryFacingLocked = false;
	this->InfantryLockedFacingRaw = 0;
}

void SkillStatus::BeginStage(const SkillTypeData* data, const SkillStageData& stage,
	SkillStageRuntime& runtime, uint8_t targetKind, CellStruct cell,
	TargetClass target, bool autoCast, bool hooksBeforePending)
{
	if (!data || !this->pTechno)
	{
		return;
	}
	this->LockInfantryFacing(targetKind, target, cell);
	this->ApplyStageTarget(data, stage, targetKind, target, cell);
	this->ApplyCommandLink(data, stage, targetKind, cell, target);
	const bool preserveReadyConsumed = this->Pending.ReadyConsumed
		&& this->Pending.SkillId == data->Id;
	const SkillCastContext preservedCtx{
		this->Ctx.Channel,
		(this->Pending.Active && this->Pending.SkillId == data->Id)
			? this->Pending.Ctx.Slot : this->Ctx.Slot,
		this->IsManualForceFireActive() };
	if (hooksBeforePending)
	{
		this->ApplyStageHooks(data, stage.Hooks, true, target, cell, stage.Settings);
	}
	this->Pending = {};
	this->Pending.Active = true;
	this->Pending.SkillId = data->Id;
	this->Pending.Kind = targetKind;
	this->Pending.Cell = cell;
	this->Pending.Target = target;
	this->Pending.AutoCast = autoCast;
	this->Pending.ReadyConsumed = preserveReadyConsumed;
	this->Pending.Ctx = preservedCtx;
	if (!hooksBeforePending)
	{
		this->ApplyStageHooks(data, stage.Hooks, true, target, cell, stage.Settings);
	}
	this->InitStageRuntime(data, stage, runtime, target, cell);
}

void SkillStatus::StartStageAnim(const SkillStageData& stage, bool force)
{
	const bool hasAnim = !stage.Anim.Seq.empty() || stage.Anim.StartFrame > 0;
	if (!force && !hasAnim)
	{
		return;
	}
	const bool shpOnly = this->pTechno
		&& this->pTechno->WhatAmI() == AbstractType::Unit
		&& stage.Anim.StartFrame > 0;
	this->StartActionAnim(stage.Anim, shpOnly);
}

void SkillStatus::FinishStage(const SkillTypeData* data, const SkillStageData& stage,
	CellStruct cell, TargetClass target, bool spawnConsume, bool hooksBeforeEffects)
{
	if (!data)
	{
		return;
	}
	if (hooksBeforeEffects)
	{
		this->ApplyStageHooks(data, stage.Hooks, false, target, cell, stage.Settings);
	}
	this->ApplySpawnEnd(data, stage.Spawns, cell, spawnConsume,
		stage.KillOccupying, stage.SpawnOnTerrains);
	const bool hasImmediateSpawn = std::any_of(stage.Spawns.begin(), stage.Spawns.end(),
		[](const SkillSpawnData& s) { return s.Interval <= 0 && !s.Type.empty(); });
	if (spawnConsume && !hasImmediateSpawn && !this->Pending.ReadyConsumed
		&& (this->PendingReadyProduction != 0 || this->HasReadyNext(data->Id)))
	{
		this->Pending.ReadyConsumed = true;
		this->MarkReadyNextConsumed(data->Id);
	}
	this->ApplyRemoveEffectsEnd(stage);
	this->ApplyGrantTechs(stage);
	this->ApplyBuildingEffect(data, stage, target, cell);
	this->ApplyOwnerTransfer(data, stage, target, cell);
	if (!hooksBeforeEffects)
	{
		this->ApplyStageHooks(data, stage.Hooks, false, target, cell, stage.Settings);
	}
}

namespace
{
	bool CanExecuteCommandLinkSkillTarget(const SkillTypeData* data, SkillStatus* status,
		uint8_t targetKind, const CellStruct& cell, TargetClass target)
	{
		if (!data || !status || data->Type != SkillType::Target)
		{
			return false;
		}
		if (data->HasBuildingEffect() || data->HasOwnerTransfer())
		{
			if (targetKind != 2)
			{
				return false;
			}
			if (data->HasBuildingEffect()
				&& !abstract_cast<BuildingClass*>(target.As_Object()))
			{
				return false;
			}
		}
		if (targetKind == 2)
		{
			AbstractClass* targetObject = target.As_Object();
			if (!targetObject)
			{
				return false;
			}
			if (!status->IsCellAllowed(data->Id, cell))
			{
				return false;
			}
			return status->IsValidTarget(data->Id, targetObject);
		}
		if (targetKind == 1)
		{
			return data->AllowGround && status->IsCellAllowed(data->Id, cell);
		}
		if (targetKind == 0)
		{
			return data->UseOnSelf;
		}
		return false;
	}

	bool ExecuteCommandLinkSkill(const CommandLink::Command& command)
	{
		if (command.Kind != CommandLink::CommandKind::Skill
			|| command.SkillId == 0
			|| !command.Controller
			|| !command.Executor
			|| command.Executor == command.Controller)
		{
			return false;
		}
		SkillStatus* status = SkillStatus::From(command.Executor);
		if (!status)
		{
			return false;
		}
		SkillTypeData* skill = SkillTypeRegistry::Get(command.SkillId);
		if (!skill || skill->Type != SkillType::Target)
		{
			return false;
		}
		if (!status->CanCast(command.SkillId))
		{
			return false;
		}
		if (!CanExecuteCommandLinkSkillTarget(skill, status,
			command.TargetKind, command.Cell, command.Target))
		{
			return false;
		}
		status->RequestCast(command.SkillId, command.TargetKind, command.Cell, command.Target);
		return true;
	}

	bool ExecuteCommandLinkCommand(const CommandLink::Command& command)
	{
		switch (command.Kind)
		{
		case CommandLink::CommandKind::Skill:
			return ExecuteCommandLinkSkill(command);
		default:
			return false;
		}
	}
}

void SkillStatus::ApplyCommandLink(const SkillTypeData* data, const SkillStageData& stage,
	uint8_t targetKind, CellStruct cell, TargetClass target)
{
	if (!data || !this->pTechno || data->Type != SkillType::Target || stage.CommandLinkSkill.empty())
	{
		return;
	}
	SkillTypeData* executorSkill = SkillTypeRegistry::GetOrRegister(stage.CommandLinkSkill);
	if (!executorSkill)
	{
		Debug::Log("[CommandLink] controller=%s unknown executor skill [%s]\n",
			this->pTechno->GetTechnoType()->ID, stage.CommandLinkSkill.c_str());
		return;
	}
	if (executorSkill->Type != SkillType::Target)
	{
		Debug::Log("[CommandLink] controller=%s executor skill [%s] is not Target type\n",
			this->pTechno->GetTechnoType()->ID, executorSkill->ID.c_str());
		return;
	}
	const std::vector<CommandLink::Endpoint> endpoints =
		CommandLink::GetExecutors(this->pTechno);
	int requested = 0;
	for (const CommandLink::Endpoint& endpoint : endpoints)
	{
		if (!endpoint.SyncSkill)
		{
			continue;
		}
		CommandLink::Command command{};
		command.Kind = CommandLink::CommandKind::Skill;
		command.Controller = this->pTechno;
		command.Executor = endpoint.Executor;
		command.SkillId = executorSkill->Id;
		command.TargetKind = targetKind;
		command.Cell = cell;
		command.Target = target;
		if (ExecuteCommandLinkCommand(command))
		{
			++requested;
		}
	}
	if (requested == 0)
	{
		Debug::Log("[CommandLink] controller=%s skill=%s links=%zu requested=0\n",
			this->pTechno->GetTechnoType()->ID, stage.CommandLinkSkill.c_str(), endpoints.size());
	}
}

void SkillStatus::StartCast(const SkillTypeData* data, uint8_t targetKind,
	CellStruct cell, TargetClass target, bool autoCast)
{
	if (!data || !this->pTechno)
	{
		return;
	}
	this->ApplyStageTarget(data, data->Cast, targetKind, target, cell);

	this->ApplyTeleport(data, data->Cast, cell);

	// Instant cast: apply every configured cast effect once.
	if (data->Cast.Duration <= 0)
	{
		this->ApplyCommandLink(data, data->Cast, targetKind, cell, target);
		this->ApplyStageHooks(data, data->Cast.Hooks, true, target, cell, data->Cast.Settings);
		for (const SkillChannelWeaponData& weapon : data->Cast.Weapons)
		{
			this->ApplyWeaponEffect(data, weapon.Weapon, target, cell, data->Cast.Settings);
		}
		for (const SkillChannelAttachData& effect : data->Cast.AttachEffects)
		{
			this->ApplyAttachEffect(data, effect.SingleEffectList, target, cell, data->Cast.Settings);
		}
		this->FinishStage(data, data->Cast, cell, target, true, true);
		if (!this->Pending.Active)
		{
			this->Pending.ReadyConsumed = false;
			this->PendingReadyProduction = 0;
		}
		this->QueueNext(data, targetKind, cell, target);
		return;
	}

	this->BeginStage(data, data->Cast, this->Pending.Cast,
		targetKind, cell, target, autoCast, true);
	this->StartStageAnim(data->Cast, false);
}
void SkillStatus::StartChannel(const SkillTypeData* data, uint8_t targetKind,
	CellStruct cell, TargetClass target, bool autoCast)
{

	if (!data || !this->pTechno)
	{
		return;
	}
	this->ApplyStageTarget(data, data->Channel, targetKind, target, cell);

	this->ApplyTeleport(data, data->Channel, cell);

	if (!data->Channel.Infinite && data->Channel.Duration <= 0)
	{
		this->ApplyCommandLink(data, data->Channel, targetKind, cell, target);
		this->ApplyStageHooks(data, data->Channel.Hooks, true, target, cell, data->Channel.Settings);
		this->FinishStage(data, data->Channel, cell, target, false, false);
		this->StartCast(data, targetKind, cell, target, autoCast);
		return;
	}
	this->BeginStage(data, data->Channel, this->Pending.Channel,
		targetKind, cell, target, autoCast, true);
	this->StartStageAnim(data->Channel, false);
}
void SkillStatus::StopActionAnim()
{
	if (this->_extData && this->pTechno)
	{
		g_ActiveActionStatus.erase(this->pTechno);
	}
	this->ActionLoop = false;
	this->ActionOneShot = false;
	this->ActionOneShotTimer = 0;
	this->ActionActive = false;
	this->ActionSHP = false;
}

int SkillStatus::GetSHPBodyFrame(TechnoClass* unit) const
{
	if (!this->ActionActive || !this->ActionSHP || !unit)
	{
		return -1;
	}

	UnitTypeClass* type = abstract_cast<UnitTypeClass*>(unit->GetTechnoType());
	const int facings = this->ActionFacings > 0
		? this->ActionFacings
		: (type && type->Facings > 0 ? type->Facings : 8);

	// Vehicle SHP facing: north = 0, clockwise. No infantry DirTable offset.
	const int facing = std::clamp(
		static_cast<int>(unit->PrimaryFacing.Current().Raw) * facings / 65536,
		0, facings - 1);

	int frameOffset = this->ActionFrameRate > 0
		? this->ActionElapsed / this->ActionFrameRate
		: 0;
	if (this->ActionLoop)
	{
		frameOffset %= this->ActionFramesPerFacing;
	}
	else
	{
		frameOffset = std::clamp(frameOffset, 0, this->ActionFramesPerFacing - 1);
	}
	return this->ActionStartFrame + facing * this->ActionFramesPerFacing + frameOffset;
}
int SkillStatus::GetInfantryActionFrame(InfantryClass* infantry) const
{
	if (!this->ActionActive || this->ActionSHP || !infantry)
	{
		return -1;
	}

	if (this->ActionCountFrames <= 0)
	{
		return -1;
	}

	int frameOffset = this->ActionFrameRate > 0
		? this->ActionElapsed / this->ActionFrameRate
		: 0;
	if (this->ActionLoop)
	{
		frameOffset %= this->ActionCountFrames;
	}
	else
	{
		frameOffset = std::clamp(frameOffset, 0, this->ActionCountFrames - 1);
	}

	// Exactly the vanilla Sequence frame formula:
	// StartFrame + DirTable[dir] * FacingMultiplier + (Animation % CountFrames)
	const DirStruct facing = infantry->PrimaryFacing.Current();
	int dir = (((facing.Raw >> 10) + 1) >> 1) & 0x1F;
	static const int* directionTable = reinterpret_cast<const int*>(0x7EAEFC);
	const int directionValue = directionTable[dir];
	return this->ActionStartFrame + directionValue * this->ActionFacingMultiplier + frameOffset;
}
bool SkillStatus::StartEngineApproach(AbstractClass* target)
{
	if (!this->pTechno || !target)
	{
		return false;
	}

	FootClass* foot = abstract_cast<FootClass*>(this->pTechno);
	if (!foot)
	{
		return false;
	}

	// ApproachTarget is a virtual at FootClass vtable +0x53C.
	// UnitClass, InfantryClass and AircraftClass all provide an override.
	uintptr_t* vtable = *reinterpret_cast<uintptr_t**>(this->pTechno);
	if (!vtable)
	{
		return false;
	}

	using ApproachTargetFn = void(__thiscall*)(TechnoClass*, bool);
	ApproachTargetFn approachTarget = reinterpret_cast<ApproachTargetFn>(vtable[0x53C / 4]);
	if (!approachTarget)
	{
		return false;
	}

	AbstractClass* oldTarget = this->pTechno->Target;
	this->pTechno->Target = target;
	this->Pending.EngineApproach = true;
	this->Pending.IssuingCommand = true;
	// Normal attack call sites pass 0 to ApproachTarget.
	approachTarget(this->pTechno, false);
	this->Pending.IssuingCommand = false;
	// ApproachTarget needs unit->Target to choose the firing point, but the
	// skill must not turn this into the unit's own weapon target.
	this->pTechno->Target = oldTarget;

	return true;
}
void SkillStatus::MoveAwayFromTarget(const CellStruct& targetCell, int desiredRange)
{
	if (!this->pTechno || desiredRange <= 0)
	{
		return;
	}

	TechnoTypeClass* type = this->pTechno->GetTechnoType();
	if (!type || !abstract_cast<FootClass*>(this->pTechno))
	{
		this->CancelPendingCast();
		return;
	}

	const CellStruct myCell = CellClass::Coord2Cell(this->pTechno->GetCoords());
	const int radius = desiredRange;
	CellStruct bestCell{};
	bool found = false;
	long long bestDistance = 0;

	for (CellSpreadEnumerator it(static_cast<size_t>(radius)); it; ++it)
	{
		const CellStruct offset = *it;
		if (std::abs(offset.X) != radius && std::abs(offset.Y) != radius)
		{
			continue;
		}

		CellStruct candidate = targetCell;
		candidate.X = static_cast<short>(targetCell.X + offset.X);
		candidate.Y = static_cast<short>(targetCell.Y + offset.Y);
		CellClass* cell = MapClass::Instance->TryGetCellAt(candidate);
		if (!cell || !cell->IsClearToMove(type->SpeedType, type->MovementZone, false, false, -1))
		{
			continue;
		}

		const CoordStruct pos = CellClass::Cell2Coord(candidate);
		const CoordStruct myPos = this->pTechno->GetCoords();
		const long long dx = static_cast<long long>(pos.X) - myPos.X;
		const long long dy = static_cast<long long>(pos.Y) - myPos.Y;
		const long long distance = dx * dx + dy * dy;
		if (!found || distance < bestDistance)
		{
			bestCell = candidate;
			bestDistance = distance;
			found = true;
		}
	}

	if (!found)
	{

		this->CancelPendingCast();
		return;
	}

	this->Pending.MoveCell = bestCell;
	this->Pending.Retreating = true;
	if (CellClass* pTargetCell = MapClass::Instance->TryGetCellAt(bestCell))
	{
		this->IssueSimMoveTo(pTargetCell);
	}

}
void SkillStatus::ProcessPendingCast()
{
	if (!this->Pending.Active || !this->pTechno)
	{
		return;
	}

	// Re-apply the context captured when the cast was queued (channel/slot/force-fire
	// survive Windup/aim/approach delays, so Pay spends that exact channel).
	SkillCastContextScope castScope(this->Ctx, this->Pending.Ctx);

	SkillTypeData* data = SkillTypeRegistry::Get(this->Pending.SkillId);
	if (!data)
	{
		this->CancelPendingCast();
		return;
	}

	if (this->Pending.Kind == 2 && data->SpawnType.empty())
	{
		ObjectClass* target = this->Pending.Target.As_Object();
		if (!target || !target->IsAlive || target->InLimbo)
		{
			this->ClearEngineTarget(true);
			this->CancelPendingCast();
			return;
		}
		this->Pending.Cell = CellClass::Coord2Cell(target->GetCoords());
	}

	if (this->Pending.Cast.Timer > 0)
	{
		--this->Pending.Cast.Timer;

		this->TickStageRuntime(data, data->Cast, this->Pending.Cast, this->Pending.Target, this->Pending.Cell, true);

		if (this->Pending.Cast.Timer <= 0)
		{
			this->FinishStage(data, data->Cast, this->Pending.Cell,
				this->Pending.Target, true, true);
			this->QueueNext(data, this->Pending.Kind, this->Pending.Cell,
				this->Pending.Target);
			this->CancelPendingCast();
		}
		return;
	}
	const bool infiniteChannel = data->Channel.Infinite;
	if (infiniteChannel || this->Pending.Channel.Timer > 0)
	{
		if (!infiniteChannel)
		{
			--this->Pending.Channel.Timer;
		}

		this->TickStageRuntime(data, data->Channel, this->Pending.Channel, this->Pending.Target, this->Pending.Cell, false);

		if (!infiniteChannel && this->Pending.Channel.Timer <= 0)
		{
			const PendingCastData pending = this->Pending;
			this->FinishStage(data, data->Channel, pending.Cell,
				pending.Target, false, false);
			this->CancelPendingCast(true, true);
			this->StartCast(data, pending.Kind, pending.Cell, pending.Target, pending.AutoCast);
			if (this->Pending.Cast.Timer <= 0)
			{
				this->PendingReadyProduction = 0;
				this->Pending.ReadyConsumed = false;
			}
		}
		return;
	}
	if (this->Pending.Windup.Timer > 0)
	{
		this->TickStageRuntime(data, data->Windup, this->Pending.Windup, this->Pending.Target, this->Pending.Cell, false);

		if (--this->Pending.Windup.Timer > 0)
		{
			return;
		}

		const PendingCastData pending = this->Pending;
		this->FinishStage(data, data->Windup, pending.Cell,
			pending.Target, false, true);
		this->CancelPendingCast(true, true);
		if (!this->CanCast(pending.SkillId) || !this->Pay(data))
		{
			this->PendingReadyProduction = 0;
			this->Pending.ReadyConsumed = false;
			return;
		}
		this->StartChannel(data, pending.Kind, pending.Cell, pending.Target, pending.AutoCast);

		return;
	}

	if (this->Pending.RangeApproach)
	{
		if (!this->IsInRangeForSkill(data, this->Pending.Cell, data->Range, data->MinRange))
		{
			FootClass* foot = abstract_cast<FootClass*>(this->pTechno);
			if (foot && !foot->Destination
				&& (foot->CurrentMission == Mission::Stop || foot->CurrentMission == Mission::Guard))
			{
				AbstractClass* moveDest = this->Pending.Kind == 2
					? this->Pending.Target.As_Object() : nullptr;
				if (!moveDest)
				{
					moveDest = MapClass::Instance->TryGetCellAt(this->Pending.Cell);
				}
				this->IssueSimMoveTo(moveDest);
			}
			return;
		}

		FootClass* foot = abstract_cast<FootClass*>(this->pTechno);
		if (!data->OpportunityFire)
		{
			if (foot)
			{
				foot->StopMoving();
			}
			if (!this->Pending.AutoCast)
			{
				this->pTechno->Guard();
			}
		}

		const PendingCastData pending = this->Pending;
		this->CancelPendingCast(true, true);
		this->ExecuteCast(pending.SkillId, pending.Kind, pending.Cell, pending.Target, pending.AutoCast);
		return;
	}

	if (this->Pending.EngineApproach)
	{
		if (this->IsTooCloseForSkill(data, this->Pending.Cell, data->MinRange))
		{
			AbstractClass* target = this->Pending.Target.As_Object();
			if (!target)
			{
				target = MapClass::Instance->GetCellAt(this->Pending.Cell);
			}
			this->StartEngineApproach(target);
			return;
		}

		FootClass* foot = abstract_cast<FootClass*>(this->pTechno);
		if (!this->IsInRangeForSkill(data, this->Pending.Cell, data->Range, data->MinRange))
		{
			return;
		}

		if (data->OpportunityFire)
		{
			// Battle-Fortress style: fire while still approaching.
			const PendingCastData pending = this->Pending;
			this->CancelPendingCast(true, true);
			this->ExecuteCast(pending.SkillId, pending.Kind, pending.Cell, pending.Target, pending.AutoCast);
			return;
		}

		if (foot && foot->Destination)
		{
			return;
		}

		if (foot)
		{
			foot->StopMoving();
		}

		const PendingCastData pending = this->Pending;
		this->CancelPendingCast(true, true);
		if (!pending.AutoCast)
		{
			this->pTechno->Guard();
		}
		this->ExecuteCast(pending.SkillId, pending.Kind, pending.Cell, pending.Target, pending.AutoCast);
		return;
	}

	if (this->Pending.Retreating && !this->IsTooCloseForSkill(data, this->Pending.Cell, data->MinRange))
	{
		FootClass* foot = abstract_cast<FootClass*>(this->pTechno);
		if (foot && (foot->CurrentMission == Mission::Move || foot->Destination))
		{
			return;
		}
		this->Pending.Retreating = false;
	}

	if (this->Pending.Aiming)
	{
		if (this->IsTooCloseForSkill(data, this->Pending.Cell, data->MinRange))
		{
			this->Pending.Aiming = false;
			FootClass* foot = abstract_cast<FootClass*>(this->pTechno);
			if (!this->Pending.Retreating || !foot || (foot->CurrentMission != Mission::Move && !foot->Destination))
			{
				this->MoveAwayFromTarget(this->Pending.Cell, data->MinRange + 1);
			}
			return;
		}

		if (!this->IsInRangeForSkill(data, this->Pending.Cell, data->Range, data->MinRange))
		{
			this->Pending.Aiming = false;
			this->MoveToRange(this->Pending.Cell, data->Range);
			return;
		}

		this->UpdateAim(data, this->Pending.Kind, this->Pending.Cell, this->Pending.Target);
		if (!this->IsAimingReady(data, this->Pending.Kind, this->Pending.Cell, this->Pending.Target))
		{
			return;
		}

		const PendingCastData pending = this->Pending;
		this->CancelPendingCast(true, true);
		this->ExecuteCast(pending.SkillId, pending.Kind, pending.Cell, pending.Target, pending.AutoCast);
		return;
	}

	if (this->IsTooCloseForSkill(data, this->Pending.Cell, data->MinRange))
	{
		FootClass* foot = abstract_cast<FootClass*>(this->pTechno);
		if (!this->Pending.Retreating || !foot || (foot->CurrentMission != Mission::Move && !foot->Destination))
		{
			this->MoveAwayFromTarget(this->Pending.Cell, data->MinRange + 1);
		}
		return;
	}

	if (this->IsInRangeForSkill(data, this->Pending.Cell, data->Range, data->MinRange))
	{
		const PendingCastData pending = this->Pending;
		if (!pending.AutoCast)
		{
			this->pTechno->Guard();
		}
		this->CancelPendingCast(true, true);
		this->ExecuteCast(pending.SkillId, pending.Kind, pending.Cell, pending.Target, pending.AutoCast);
		return;
	}

	FootClass* foot = abstract_cast<FootClass*>(this->pTechno);
	if (!foot)
	{
		this->Pending.Retreating = false;
		this->MoveToRange(this->Pending.Cell, data->Range);
		return;
	}

	if (foot->CurrentMission == Mission::Stop || foot->CurrentMission == Mission::Guard)
	{
		this->Pending.Retreating = false;
		this->MoveToRange(this->Pending.Cell, data->Range);
	}
}
