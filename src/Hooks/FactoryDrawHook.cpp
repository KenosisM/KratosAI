#include <TechnoClass.h>
#include <BuildingClass.h>

#include <Utilities/Macro.h>

#include <Extension/TechnoExt.h>
#include <Ext/Skill/SkillStatus.h>

namespace
{
	SkillStatus* GetSkillStatus(TechnoClass* pThis)
	{
		TechnoExt::ExtData* ext = TechnoExt::ExtMap.Find(pThis);
		return ext ? ext->GetScript<SkillStatus>() : nullptr;
	}

	SHPStruct* GetInvisibleSHP()
	{
		static SHPStruct* pSHP = nullptr;
		static bool tried = false;
		if (!tried)
		{
			tried = true;
			pSHP = FileSystem::LoadSHPFile("INVISO.shp");
		}
		return pSHP;
	}
}

// BuildingClass::Draw body DrawObject call.
DEFINE_HOOK(0x43D85F, BuildingClass_Draw_FactoryBodyHide, 0x5)
{
	GET(BuildingClass*, pThis, ESI);
	SkillStatus* status = GetSkillStatus(pThis);
	if (status && status->ShouldHideFactoryPart(pThis, false))
	{
		if (SHPStruct* pInvisible = GetInvisibleSHP())
		{
			R->Stack<SHPStruct*>(0, pInvisible);
			R->Stack<int>(4, 0);
		}
	}
	return 0;
}

// BuildingClass::Draw bib DrawObject call.
DEFINE_HOOK(0x43D8E9, BuildingClass_Draw_FactoryBibHide, 0x5)
{
	GET(BuildingClass*, pThis, ESI);
	SkillStatus* status = GetSkillStatus(pThis);
	if (status && status->ShouldHideFactoryPart(pThis, true))
	{
		if (SHPStruct* pInvisible = GetInvisibleSHP())
		{
			R->Stack<SHPStruct*>(0, pInvisible);
			R->Stack<int>(4, 0);
		}
	}
	return 0;
}
