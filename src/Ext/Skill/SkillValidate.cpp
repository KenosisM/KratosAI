#include "SkillValidate.h"

#include <unordered_set>

#include <TechnoTypeClass.h>

#include <Common/INI/INI.h>
#include <Ext/Helper/Scripts.h>
#include <Ext/Skill/CommandUI.h>
#include <Ext/Skill/SkillTypeData.h>
#include <Extension/TechnoTypeExt.h>
#include <Utilities/Debug.h>
#include <Utilities/GeneralUtils.h>

namespace SkillValidate
{
	namespace
	{
		bool HasRulesSection(const std::string& name)
		{
			return !name.empty() && INI::HasSection(INI::Rules, name.c_str());
		}

		void ValidateSkillGraph(const std::string& skillName,
			const char* referrerKind, const char* referrerId,
			std::unordered_set<std::string>& visitedSkills, int& warnings)
		{
			if (skillName.empty())
			{
				return;
			}
			if (!HasRulesSection(skillName))
			{
				Debug::Log("[SkillValidate] %s [%s] references missing Skill section [%s]\n",
					referrerKind, referrerId, skillName.c_str());
				++warnings;
				return;
			}

			const std::string key = uppercase(skillName);
			if (!visitedSkills.insert(key).second)
			{
				return;
			}

			SkillTypeData* skill = SkillTypeRegistry::GetOrRegister(skillName);
			if (!skill)
			{
				Debug::Log("[SkillValidate] %s [%s] failed to load Skill section [%s]\n",
					referrerKind, referrerId, skillName.c_str());
				++warnings;
				return;
			}

			if (!skill->NextSkill.empty())
			{
				ValidateSkillGraph(skill->NextSkill, "Skill.Next", skill->ID.c_str(),
					visitedSkills, warnings);
			}

			if (!skill->SpawnType.empty() && !TechnoTypeClass::Find(skill->SpawnType.c_str()))
			{
				Debug::Log("[SkillValidate] Skill [%s] Spawn.Type=[%s] TechnoType not found\n",
					skill->ID.c_str(), skill->SpawnType.c_str());
				++warnings;
			}

			const SkillStageData* stages[] = { &skill->Windup, &skill->Channel, &skill->Cast };
			const char* stageNames[] = { "Windup", "Channel", "Cast" };
			for (size_t i = 0; i < 3; ++i)
			{
				const SkillStageData& stage = *stages[i];
				if (!stage.CommandLinkSkill.empty())
				{
					ValidateSkillGraph(stage.CommandLinkSkill,
						"CommandLink.Skill", skill->ID.c_str(), visitedSkills, warnings);
				}
				for (const SkillSpawnData& spawn : stage.Spawns)
				{
					if (!spawn.Type.empty() && !TechnoTypeClass::Find(spawn.Type.c_str()))
					{
						Debug::Log("[SkillValidate] Skill [%s] %s.Spawn.Type=[%s] TechnoType not found\n",
							skill->ID.c_str(), stageNames[i], spawn.Type.c_str());
						++warnings;
					}
				}
			}
		}

		void ValidateCommandSetGraph(const std::string& setName,
			const char* referrerKind, const char* referrerId,
			std::unordered_set<std::string>& visitedSets,
			std::unordered_set<std::string>& visitedButtons,
			std::unordered_set<std::string>& visitedSkills,
			int& warnings);

		void ValidateCommandButton(const std::string& btnName,
			const char* ownerSetId,
			std::unordered_set<std::string>& visitedSets,
			std::unordered_set<std::string>& visitedButtons,
			std::unordered_set<std::string>& visitedSkills,
			int& warnings)
		{
			if (btnName.empty())
			{
				return;
			}
			if (!HasRulesSection(btnName))
			{
				Debug::Log("[SkillValidate] CommandSet [%s] references missing CommandButton section [%s]\n",
					ownerSetId, btnName.c_str());
				++warnings;
				return;
			}

			const std::string key = uppercase(btnName);
			if (!visitedButtons.insert(key).second)
			{
				return;
			}

			CommandButtonData* btn = CommandSetRegistry::GetButton(btnName);
			if (!btn)
			{
				Debug::Log("[SkillValidate] CommandSet [%s] failed to load CommandButton [%s]\n",
					ownerSetId, btnName.c_str());
				++warnings;
				return;
			}

			if (btn->Action == CommandAction::CastSkill)
			{
				if (btn->Skill.empty())
				{
					Debug::Log("[SkillValidate] CommandButton [%s] Action=CastSkill has empty Skill=\n",
						btn->ID.c_str());
					++warnings;
				}
				else
				{
					ValidateSkillGraph(btn->Skill, "CommandButton", btn->ID.c_str(),
						visitedSkills, warnings);
				}
			}
			else if (btn->Action == CommandAction::OpenSet)
			{
				if (btn->CommandSet.empty())
				{
					Debug::Log("[SkillValidate] CommandButton [%s] Action=OpenSet has empty CommandSet=\n",
						btn->ID.c_str());
					++warnings;
				}
				else
				{
					ValidateCommandSetGraph(btn->CommandSet, "CommandButton", btn->ID.c_str(),
						visitedSets, visitedButtons, visitedSkills, warnings);
				}
			}
		}

		void ValidateCommandSetGraph(const std::string& setName,
			const char* referrerKind, const char* referrerId,
			std::unordered_set<std::string>& visitedSets,
			std::unordered_set<std::string>& visitedButtons,
			std::unordered_set<std::string>& visitedSkills,
			int& warnings)
		{
			if (setName.empty())
			{
				return;
			}
			if (!HasRulesSection(setName))
			{
				Debug::Log("[SkillValidate] %s [%s] references missing CommandSet section [%s]\n",
					referrerKind, referrerId, setName.c_str());
				++warnings;
				return;
			}

			const std::string key = uppercase(setName);
			if (!visitedSets.insert(key).second)
			{
				return;
			}

			CommandSetData* set = CommandSetRegistry::GetOrRegister(setName);
			if (!set)
			{
				Debug::Log("[SkillValidate] %s [%s] failed to load CommandSet [%s]\n",
					referrerKind, referrerId, setName.c_str());
				++warnings;
				return;
			}

			for (const std::string& btnName : set->Buttons)
			{
				ValidateCommandButton(btnName, set->ID.c_str(),
					visitedSets, visitedButtons, visitedSkills, warnings);
			}
			for (const auto& [slot, choices] : set->SlotButtons)
			{
				(void)slot;
				for (const std::string& btnName : choices)
				{
					ValidateCommandButton(btnName, set->ID.c_str(),
						visitedSets, visitedButtons, visitedSkills, warnings);
				}
			}
		}
	}

	int ValidateLoadedRules(const std::vector<std::string>& defaultPassengerSets)
	{
		int warnings = 0;
		std::unordered_set<std::string> visitedSets{};
		std::unordered_set<std::string> visitedButtons{};
		std::unordered_set<std::string> visitedSkills{};

		for (const std::string& setName : defaultPassengerSets)
		{
			ValidateCommandSetGraph(setName, "SkillUI", "DefaultPassengerSets",
				visitedSets, visitedButtons, visitedSkills, warnings);
		}

		if (TechnoTypeClass::Array)
		{
			for (int i = 0; i < TechnoTypeClass::Array->Count; ++i)
			{
				TechnoTypeClass* type = TechnoTypeClass::Array->Items[i];
				if (!type)
				{
					continue;
				}
				TechnoTypeExt::TypeData* td =
					GetTypeData<TechnoTypeExt, TechnoTypeExt::TypeData>(type);
				if (!td)
				{
					continue;
				}

				auto checkSkills = [&](const std::vector<std::string>& list, const char* tag)
				{
					for (const std::string& s : list)
					{
						ValidateSkillGraph(s, tag, type->ID, visitedSkills, warnings);
					}
				};
				checkSkills(td->Skills, "TechnoType.Skills");
				checkSkills(td->OccupySkills, "TechnoType.Occupy.Skills");
				checkSkills(td->OccupyEliteSkills, "TechnoType.Occupy.EliteSkills");
				checkSkills(td->PassengerSkills, "TechnoType.Passenger.Skills");
				checkSkills(td->PassengerEliteSkills, "TechnoType.Passenger.EliteSkills");

				for (const std::string& setName : td->CommandSets)
				{
					ValidateCommandSetGraph(setName, "TechnoType.UI.CommandSets", type->ID,
						visitedSets, visitedButtons, visitedSkills, warnings);
				}
			}
		}

		if (warnings > 0)
		{
			Debug::Log("[SkillValidate] completed with %d configuration warning(s)\n", warnings);
		}
		return warnings;
	}
}
