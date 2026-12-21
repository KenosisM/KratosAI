#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <TargetClass.h>

#include "../EffectScript.h"
#include "CommandLinkData.h"

namespace CommandLink
{
	enum class CommandKind : uint8_t
	{
		Skill = 0,
	};

	// Structured CommandLink command. Commands are transient runtime data and
	// are never written into the AE or save stream. New command kinds append
	// their kind and payload fields here.
	struct Command
	{
		CommandKind Kind = CommandKind::Skill;
		TechnoClass* Controller = nullptr;
		TechnoClass* Executor = nullptr;
		uint64_t SkillId = 0;
		uint8_t TargetKind = 0;
		CellStruct Cell{};
		TargetClass Target{};
	};

	struct Endpoint
	{
		TechnoClass* Controller = nullptr;
		TechnoClass* Executor = nullptr;
		std::string Token{};
		bool SyncSkill = true;
		bool SyncAttack = true;
		bool SyncMove = true;
		bool SyncAttackMove = true;
		bool SyncGuard = true;
		bool SyncAreaGuard = true;
		bool SyncStop = true;
		bool SyncScatter = true;
		bool SyncDeploy = true;
	};

	std::vector<Endpoint> GetExecutors(TechnoClass* controller);
}

class CommandLinkEffect : public EffectScript
{
public:
	EFFECT_SCRIPT(CommandLink);

	virtual bool IsAlive() override;

	TechnoClass* GetExecutor();
	bool IsLinkValid();
};
