#include "CrawlingFLH.h"

#include <InfantryClass.h>
#include <Ext/Helper/Scripts.h>

CrawlingFLHData* CrawlingFLH::GetCrawlingFLHData()
{
	if (!_crawlingFLHData)
	{
		// 获取image
		const char* section = pTechno->GetTechnoType()->ID;
		std::string image = INI::GetSection(INI::Rules, section)->Get("Image", std::string{ section });
		_crawlingFLHData = INI::GetConfig<CrawlingFLHData>(INI::Art, image.c_str())->Data;
	}
	return _crawlingFLHData;
}

void CrawlingFLH::Setup()
{
	_crawlingFLHData = nullptr;
	if (!IsInfantry() || abstract_cast<InfantryClass*, true>(pTechno)->Type->Fearless || !GetCrawlingFLHData()->Enable)
	{
		Disable();
	}
}

void CrawlingFLH::Awake()
{
	Setup();
}

void CrawlingFLH::ExtChanged()
{
	Setup();
}

bool CrawlingFLH::TryGetCrawlingFLH(int weaponIdx, CoordStruct& outFLH)
{
	if (weaponIdx != 0 && weaponIdx != 1)
	{
		return false;
	}
	InfantryClass* pInf = abstract_cast<InfantryClass*>(pTechno);
	if (!pInf || !pInf->Crawling || pInf->Type->Fearless)
	{
		return false;
	}
	CrawlingFLHData* data = GetCrawlingFLHData();
	if (!data || !data->Enable)
	{
		return false;
	}
	const bool isElite = pInf->Veterancy.IsElite();
	if (weaponIdx == 0)
	{
		if (isElite ? data->HasElitePrimaryCrawling : data->HasPrimaryCrawling)
		{
			outFLH = isElite ? data->ElitePrimaryCrawlingFLH : data->PrimaryCrawlingFLH;
			return true;
		}
	}
	else if (weaponIdx == 1)
	{
		if (isElite ? data->HasEliteSecondaryCrawling : data->HasSecondaryCrawling)
		{
			outFLH = isElite ? data->EliteSecondaryCrawlingFLH : data->SecondaryCrawlingFLH;
			return true;
		}
	}
	return false;
}

bool CrawlingFLH::TryGetInfantryCrawlingFLH(TechnoClass* pTechno, int weaponIdx, CoordStruct& outFLH)
{
	if (!pTechno || (weaponIdx != 0 && weaponIdx != 1) || pTechno->WhatAmI() != AbstractType::Infantry)
	{
		return false;
	}
	CrawlingFLH* script = nullptr;
	if (TryGetScript<TechnoExt, CrawlingFLH>(pTechno, script) && script->IsEnable())
	{
		return script->TryGetCrawlingFLH(weaponIdx, outFLH);
	}
	return false;
}
