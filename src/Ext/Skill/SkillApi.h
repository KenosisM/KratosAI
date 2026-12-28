#pragma once

#include <string>

class EventSystem;
class Event;
class HouseClass;
class InfantryClass;
class TechnoClass;

namespace SkillApi
{
	const std::string& GetScriptName();

	void OnLogicUpdate(EventSystem* sender, Event e, void* args);

	void OnHealthChanged(TechnoClass* unit, int oldValue, int newValue);
	void OnAmmoChanged(TechnoClass* unit, int oldValue, int newValue);
	void OnMoneyChanged(HouseClass* house, int oldValue, int newValue);

	void SyncContainerMembers(TechnoClass* container);
	void OnMemberVeterancyChanged(TechnoClass* member);

	int TryGetSHPBodyFrame(TechnoClass* unit);
	int TryGetInfantryActionFrame(InfantryClass* infantry);
}
