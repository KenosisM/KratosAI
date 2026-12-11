#include <TechnoClass.h>
#include <BuildingClass.h>

#include <Utilities/Macro.h>

#include <Extension/TechnoExt.h>
#include <Ext/Skill/SkillStatus.h>

namespace
{
	thread_local TechnoClass* DrawingFactoryBuilding = nullptr;
}

// TechnoClass::DrawObject after prologue: ESI = this.
DEFINE_HOOK(0x705E15, TechnoClass_DrawObject_FactoryDoorUnder, 0x5)
{
	GET(TechnoClass*, pThis, ESI);
	DrawingFactoryBuilding = pThis;
	TechnoExt::ExtData* ext = TechnoExt::ExtMap.Find(pThis);
	SkillStatus* status = ext ? ext->GetScript<SkillStatus>() : nullptr;
	if (status)
	{
		status->DrawFactoryDoor(pThis, false);
	}
	return 0;
}

// TechnoClass::DrawObject common epilogue: draw the over-layer after the body.
DEFINE_HOOK(0x706606, TechnoClass_DrawObject_FactoryDoorOver, 0x6)
{
	if (DrawingFactoryBuilding)
	{
		TechnoExt::ExtData* ext = TechnoExt::ExtMap.Find(DrawingFactoryBuilding);
		SkillStatus* status = ext ? ext->GetScript<SkillStatus>() : nullptr;
		if (status)
		{
			status->DrawFactoryDoor(DrawingFactoryBuilding, true);
		}
		DrawingFactoryBuilding = nullptr;
	}
	return 0;
}
