#include "HouseExt.h"
#include <Ext/Skill/SkillUI.h>
#include <Ext/Helper/StringEx.h>

namespace
{
	std::string CanonicalTechName(const std::string& tech)
	{
		std::string key = tech;
		trim(key);
		return uppercase(key);
	}
}

void HouseExt::AddGlobalScripts(std::list<std::string>& globalScripts, ExtData* ext)
{
	if (ext)
	{
		HouseTech* tech = ext->FindOrAttach<HouseTech>();
		if (tech)
		{
			tech->Owner = ext->OwnerObject();
		}
	}
}

HouseTech* HouseTech::Get(HouseClass* house)
{
	if (!house)
	{
		return nullptr;
	}
	HouseExt::ExtData* ext = HouseExt::ExtMap.Find(house);
	if (!ext)
	{
		return nullptr;
	}
	HouseTech* tech = ext->FindOrAttach<HouseTech>();
	if (tech)
	{
		tech->Owner = house;
	}
	return tech;
}

int HouseTech::GetTechStack(const std::string& tech) const
{
	const std::string key = CanonicalTechName(tech);
	if (key.empty())
	{
		return 0;
	}
	const auto it = this->TechStacks.find(key);
	return it == this->TechStacks.end() ? 0 : it->second;
}

bool HouseTech::HasTech(const std::string& tech) const
{
	return this->GetTechStack(tech) > 0;
}

void HouseTech::Grant(const std::string& tech, int amount)
{
	const std::string key = CanonicalTechName(tech);
	if (!key.empty() && amount > 0)
	{
		const int stack = (this->TechStacks[key] += amount);
		SkillUIManager::NotifyHouseTechChanged(this->Owner);
		Debug::Log("[HouseTech] grant [%s] amount=%d stack=%d house=%p\n",
			key.c_str(), amount, stack, this->Owner);
	}
}

void HouseTech::Revoke(const std::string& tech, int amount)
{
	const std::string key = CanonicalTechName(tech);
	if (key.empty() || amount <= 0)
	{
		return;
	}
	const auto it = this->TechStacks.find(key);
	if (it != this->TechStacks.end())
	{
		it->second -= amount;
		const int stack = it->second > 0 ? it->second : 0;
		if (stack > 0)
		{
			it->second = stack;
		}
		else
		{
			this->TechStacks.erase(it);
		}
		SkillUIManager::NotifyHouseTechChanged(this->Owner);
		Debug::Log("[HouseTech] revoke [%s] amount=%d stack=%d house=%p\n",
			key.c_str(), amount, stack, this->Owner);
	}
}

HouseExt::ExtContainer HouseExt::ExtMap{};
