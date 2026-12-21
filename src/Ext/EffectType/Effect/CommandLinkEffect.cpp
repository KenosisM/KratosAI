#include "CommandLinkEffect.h"

#include <Ext/Helper/Scripts.h>
#include <Ext/Helper/Status.h>
#include <Extension/TechnoExt.h>

TechnoClass* CommandLinkEffect::GetExecutor()
{
	return AE ? AE->pSource : nullptr;
}

bool CommandLinkEffect::IsLinkValid()
{
	if (!IsActive() || !AE || !pTechno)
	{
		return false;
	}
	if (!this->Data || !this->Data->Enable)
	{
		return false;
	}
	TechnoClass* executor = this->GetExecutor();
	if (!executor || executor == pTechno)
	{
		return false;
	}
	return !IsDead(executor);
}

bool CommandLinkEffect::IsAlive()
{
	return this->IsLinkValid();
}

namespace CommandLink
{
	std::vector<Endpoint> GetExecutors(TechnoClass* controller)
	{
		std::vector<Endpoint> result{};
		if (!controller)
		{
			return result;
		}
		AttachEffect* aem = GetAEManager<TechnoExt>(controller);
		if (!aem)
		{
			return result;
		}

		aem->ForeachChild([&](Component* c)
		{
			auto ae = dynamic_cast<AttachEffectScript*>(c);
			if (!ae)
			{
				return;
			}
			auto effect = ae->GetComponent<CommandLinkEffect>();
			if (!effect || !effect->Data || !effect->IsLinkValid())
			{
				return;
			}
			TechnoClass* executor = effect->GetExecutor();
			if (!executor || executor == controller)
			{
				return;
			}
			Endpoint endpoint{};
			endpoint.Controller = controller;
			endpoint.Executor = executor;
			endpoint.Token = ae->Token;
			endpoint.SyncSkill = effect->Data->SyncSkill;
			endpoint.SyncAttack = effect->Data->SyncAttack;
			endpoint.SyncMove = effect->Data->SyncMove;
			endpoint.SyncAttackMove = effect->Data->SyncAttackMove;
			endpoint.SyncGuard = effect->Data->SyncGuard;
			endpoint.SyncAreaGuard = effect->Data->SyncAreaGuard;
			endpoint.SyncStop = effect->Data->SyncStop;
			endpoint.SyncScatter = effect->Data->SyncScatter;
			endpoint.SyncDeploy = effect->Data->SyncDeploy;
			result.push_back(endpoint);
		});
		return result;
	}
}
