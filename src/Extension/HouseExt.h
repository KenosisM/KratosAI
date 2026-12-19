#pragma once

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include <HouseClass.h>

#include "GOExtension.h"

/// <summary>
/// 所属方永久科技标识。只存字符串，不绑定建筑/AE。
/// </summary>
class HouseTech : public Component
{
public:
	DECLARE_COMPONENT(HouseTech, Component);

	HouseClass* Owner = nullptr;
	std::map<std::string, int> TechStacks{};

	static HouseTech* Get(HouseClass* house);
	int GetTechStack(const std::string& tech) const;
	bool HasTech(const std::string& tech) const;
	void Grant(const std::string& tech, int amount = 1);
	void Revoke(const std::string& tech, int amount = 1);

	virtual void Clean() override
	{
		Component::Clean();
		Owner = nullptr;
		TechStacks.clear();
	}

#pragma region save/load
	virtual bool Load(ExStreamReader& stream, bool registerForChange) override
	{
		Component::Load(stream, registerForChange);
		std::vector<std::string> names{};
		std::vector<int> counts{};
		stream.Process(names).Process(counts);
		if (!stream.Success())
		{
			return false;
		}
		this->TechStacks.clear();
		const size_t count = std::min(names.size(), counts.size());
		for (size_t i = 0; i < count; ++i)
		{
			this->TechStacks[names[i]] = counts[i];
		}
		return true;
	}

	virtual bool Save(ExStreamWriter& stream) const override
	{
		Component::Save(stream);
		std::vector<std::string> names{};
		std::vector<int> counts{};
		names.reserve(this->TechStacks.size());
		counts.reserve(this->TechStacks.size());
		for (const auto& [name, count] : this->TechStacks)
		{
			names.push_back(name);
			counts.push_back(count);
		}
		stream.Process(names).Process(counts);
		return stream.Success();
	}
#pragma endregion
};

class HouseExt : public GOExtension<HouseClass, HouseExt>
{
public:
	static constexpr DWORD Canary = 0x11111111;
	// static constexpr size_t ExtPointerOffset = 0x16098;

	/// @brief 创建Component实例，并加入到GameObject中.
	/// 创建时需要使用new，不能使用GameCreate.
	/// @param globalScripts 待附加的脚本列表
	/// @param ext ExtData
	static void AddGlobalScripts(std::list<std::string>& globalScripts, ExtData* ext);

	static HouseExt::ExtContainer ExtMap;
};
