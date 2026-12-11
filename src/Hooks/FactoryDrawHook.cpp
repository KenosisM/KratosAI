#include <TechnoClass.h>
#include <BuildingClass.h>

#include <Utilities/Macro.h>

#include <Extension/TechnoExt.h>
#include <Ext/Skill/SkillStatus.h>

namespace
{
	thread_local TechnoClass* DrawingFactoryBuilding = nullptr;
	thread_local int DrawingDepth = 0;
}

// TechnoClass::DrawObject after prologue: ESI = this.
DEFINE_HOOK(0x705E15, TechnoClass_DrawObject_FactoryDoorUnder, 0x5)
{
	GET(TechnoClass*, pThis, ESI);

	if (DrawingDepth == 0)
	{
		DrawingFactoryBuilding = pThis;
	}

	++DrawingDepth;

	if (DrawingDepth == 1 && DrawingFactoryBuilding)
	{
		TechnoExt::ExtData* ext = TechnoExt::ExtMap.Find(DrawingFactoryBuilding);
		SkillStatus* status = ext ? ext->GetScript<SkillStatus>() : nullptr;
		if (status)
		{
			status->DrawFactoryDoor(DrawingFactoryBuilding, false);
		}
	}
	return 0;
}

// TechnoClass::DrawObject common epilogue: draw the over-layer after the body.
DEFINE_HOOK(0x706606, TechnoClass_DrawObject_FactoryDoorOver, 0x6)
{
	if (DrawingDepth > 0)
	{
		--DrawingDepth;
	}

	if (DrawingDepth == 0 && DrawingFactoryBuilding)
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
