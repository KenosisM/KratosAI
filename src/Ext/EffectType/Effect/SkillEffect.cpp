#include "SkillEffect.h"

#include <Ext/Helper/Scripts.h>
#include <Ext/Skill/SkillStatus.h>
#include <Ext/Skill/SkillTypeData.h>
#include <Extension/TechnoExt.h>
#include <Extension/HouseExt.h>

#include <algorithm>

namespace
{
	SkillStatus* GetStatus(ObjectClass* object)
	{
		TechnoClass* techno = abstract_cast<TechnoClass*, true>(object);
		if (!techno)
		{
			return nullptr;
		}
		if (SkillStatus* cached = SkillStatus::From(techno))
		{
			return cached;
		}
		TechnoExt::ExtData* ext = TechnoExt::ExtMap.Find(techno);
		return ext ? ext->GetScript<SkillStatus>() : nullptr;
	}

	SkillTypeData* ResolveSkill(const std::string& name)
	{
		return name.empty() ? nullptr : SkillTypeRegistry::GetOrRegister(name);
	}

	int ApplyValue(SkillOpMode mode, int current, int value)
	{
		switch (mode)
		{
		case SkillOpMode::ADD:
			return current + value;
		case SkillOpMode::SUB:
			return current - value;
		default:
			return value;
		}
	}
}

void SkillEffect::ApplyPersistentGrants()
{
	RevokePersistentGrants();
	SkillStatus* status = GetStatus(pObject);
	if (!status)
	{
		return;
	}
	for (const std::string& skill : Data->Grants)
	{
		SkillTypeData* data = ResolveSkill(skill);
		if (data)
		{
			status->PushSkillEffectGrant(this->InstanceId, data->Id, false);
		}
	}
	for (const std::string& commandSet : Data->CommandSetGrants)
	{
		status->PushCommandSetEffectGrant(this->InstanceId, commandSet);
	}
	for (const std::string& name : Data->Removes)
	{
		SkillTypeData* data = ResolveSkill(name);
		if (data)
		{
			status->PushSkillEffectGrant(this->InstanceId, data->Id, true);
		}
	}
	this->_grantedOwner = pObject;
}

void SkillEffect::RevokePersistentGrants()
{
	ObjectClass* owner = this->_grantedOwner ? this->_grantedOwner : pObject;
	this->_grantedOwner = nullptr;
	if (SkillStatus* status = GetStatus(owner))
	{
		status->RemoveSkillEffectOperations(this->InstanceId);
	}
}

void SkillEffect::OnStart()
{
	SkillStatus* status = GetStatus(pObject);
	if (!status)
	{
		return;
	}

	RevokePersistentGrants();

	for (const SkillValueOp& op : Data->Cooldowns)
	{
		SkillTypeData* data = ResolveSkill(op.Skill);
		if (!data)
		{
			continue;
		}
		SkillRuntime* runtime = status->GetRuntime(data->Id);
		const int current = runtime ? runtime->Cooldown : 0;
		status->SetSkillCooldown(data->Id, ApplyValue(op.Mode, current, op.Value));
	}

	for (const SkillValueOp& op : Data->Charges)
	{
		SkillTypeData* data = ResolveSkill(op.Skill);
		if (!data)
		{
			continue;
		}
		SkillRuntime* runtime = status->GetRuntime(data->Id);
		const int current = runtime ? runtime->ChargeCount : 0;
		status->SetSkillCharges(data->Id, ApplyValue(op.Mode, current, op.Value));
	}

	ApplyPersistentGrants();

	auto applyTechs = [&](const std::vector<std::string>& techs,
		const std::vector<int>& stacks, bool grant)
	{
		for (size_t i = 0; i < techs.size(); ++i)
		{
			const int amount = i < stacks.size() ? std::max(1, stacks[i]) : 1;
			if (grant)
			{
				status->GrantTech(techs[i], amount);
			}
			else
			{
				status->RevokeTech(techs[i], amount);
			}
		}
	};
	applyTechs(Data->GrantTechs, Data->GrantTechStacks, true);
	applyTechs(Data->RemoveTechs, Data->RemoveTechStacks, false);

	if (Data->KillAll || !Data->KillAffectTypes.empty() || !Data->KillNotAffectTypes.empty()
		|| !Data->KillAffectMarks.empty() || !Data->KillNotAffectMarks.empty()
		|| !Data->KillChannelingSkills.empty() || !Data->KillChannelingMarks.empty())
	{
		SkillChannelingFilter filter{};
		filter.KillAll = Data->KillAll;
		filter.AffectTypes = Data->KillAffectTypes;
		filter.NotAffectTypes = Data->KillNotAffectTypes;
		filter.AffectMarks = Data->KillAffectMarks;
		filter.NotAffectMarks = Data->KillNotAffectMarks;
		if (!Data->KillChannelingSkills.empty() && filter.AffectTypes.empty())
		{
			filter.AffectTypes = Data->KillChannelingSkills;
		}
		if (!Data->KillChannelingMarks.empty() && filter.AffectMarks.empty())
		{
			filter.AffectMarks = Data->KillChannelingMarks;
		}
		status->KillChanneling(filter);
	}

	TechnoClass* victim = abstract_cast<TechnoClass*, true>(pObject);
	TechnoClass* source = this->AE ? this->AE->pSource : nullptr;
	SkillStatus* victimStatus = victim ? GetStatus(victim) : nullptr;
	SkillStatus* sourceStatus = source ? GetStatus(source) : nullptr;
	auto forceCast = [&](SkillStatus* caster, TechnoClass* targetTechno, const std::string& skill)
	{
		if (!caster || !targetTechno || targetTechno->InLimbo)
		{
			return;
		}
		SkillTypeData* data = ResolveSkill(skill);
		if (!data)
		{
			return;
		}
		const CellStruct cell = CellClass::Coord2Cell(targetTechno->GetCoords());
		caster->ForceCast(data->Id, 2, cell, TargetClass(targetTechno));
	};

	// ForceCastToSource: the AE source casts at the attached object (victim).
	forceCast(sourceStatus, victim, Data->ForceCastToSource);
	// ForceCastToVictim: the attached object casts at the AE source.
	forceCast(victimStatus, source, Data->ForceCastToVictim);
	// ForceCastToTarget: the attached object casts its current aiming skill
	// at its current cell/unit target.
	if (Data->ForceCastToTarget && victimStatus && this->AE)
	{
		victimStatus->ForceCastAttackTarget(this->AE->SourceSkillId);
	}

	++this->_count;
	if (Data->TriggeredTimes > 0 && this->_count >= Data->TriggeredTimes)
	{
		this->Deactivate();
		AE->TimeToDie();
	}
}

void SkillEffect::End(CoordStruct location)
{
	(void)location;
	RevokePersistentGrants();
}

void SkillEffect::OnPause()
{
	RevokePersistentGrants();
}

void SkillEffect::OnRecover()
{
	if (_started && !_pause)
	{
		ApplyPersistentGrants();
	}
}

void SkillEffect::ExtChanged()
{
	RevokePersistentGrants();
	EffectScript::ExtChanged();
	if (_started && !_pause)
	{
		ApplyPersistentGrants();
	}
}

void SkillEffect::Clean()
{
	if (_started || _grantedOwner)
	{
		RevokePersistentGrants();
	}
	this->_count = 0;
	EffectScript::Clean();
}
