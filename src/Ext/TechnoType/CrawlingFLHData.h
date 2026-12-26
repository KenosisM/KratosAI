#pragma once

#include <GeneralStructures.h>

#include <Common/INI/INIConfig.h>

class CrawlingFLHData : public INIConfig
{
public:
	bool HasPrimaryCrawling = false;
	bool HasElitePrimaryCrawling = false;
	bool HasSecondaryCrawling = false;
	bool HasEliteSecondaryCrawling = false;

	CoordStruct PrimaryCrawlingFLH = CoordStruct::Empty;
	CoordStruct ElitePrimaryCrawlingFLH = CoordStruct::Empty;
	CoordStruct SecondaryCrawlingFLH = CoordStruct::Empty;
	CoordStruct EliteSecondaryCrawlingFLH = CoordStruct::Empty;

	virtual void Read(INIBufferReader* reader) override
	{
		HasPrimaryCrawling = reader->TryGet("PrimaryCrawlingFLH", PrimaryCrawlingFLH);
		HasElitePrimaryCrawling = reader->TryGet("ElitePrimaryCrawlingFLH", ElitePrimaryCrawlingFLH);
		if (!HasElitePrimaryCrawling && HasPrimaryCrawling)
		{
			ElitePrimaryCrawlingFLH = PrimaryCrawlingFLH;
			HasElitePrimaryCrawling = true;
		}

		HasSecondaryCrawling = reader->TryGet("SecondaryCrawlingFLH", SecondaryCrawlingFLH);
		HasEliteSecondaryCrawling = reader->TryGet("EliteSecondaryCrawlingFLH", EliteSecondaryCrawlingFLH);
		if (!HasEliteSecondaryCrawling && HasSecondaryCrawling)
		{
			EliteSecondaryCrawlingFLH = SecondaryCrawlingFLH;
			HasEliteSecondaryCrawling = true;
		}

		Enable = HasPrimaryCrawling || HasElitePrimaryCrawling || HasSecondaryCrawling || HasEliteSecondaryCrawling;
	}
};
