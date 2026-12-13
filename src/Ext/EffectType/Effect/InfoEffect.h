#pragma once

#include <string>
#include <vector>

#include <GeneralDefinitions.h>
#include <AnimClass.h>

#include "../EffectScript.h"
#include "InfoData.h"


/// @brief EffectScript
/// GameObject
///		|__ AttachEffect
///				|__ AttachEffectScript#0
///						|__ EffectScript#0
///						|__ EffectScript#1
///				|__ AttachEffectScript#1
///						|__ EffectScript#0
///						|__ EffectScript#1
///						|__ EffectScript#2
class InfoEffect : public EffectScript
{
public:
	EFFECT_SCRIPT(Info);

	struct Snapshot
	{
		bool HasCounter = false;
		double Counter = 0.0;
		bool HasInitDelay = false;
		int InitDelay = 0;
		bool HasStack = false;
		int Stack = 0;
		bool HasClock = false;
		int ClockRemain = 0;
		int ClockDuration = 0;
	};

	static Snapshot Resolve(AttachEffect* aem, const InfoData& data);
	static void PrintInfoNumber(int number, ColorStruct houseColor, Point2D location,
		InfoEntity data, DSurface* surface = nullptr, RectangleStruct* bounds = nullptr);

	void UpdateLocationOffset(CoordStruct offset);

	virtual void Clean() override
	{
		EffectScript::Clean();
		_offset = CoordStruct::Empty;
	}

	virtual void OnGScreenRenderEnd(CoordStruct location) override;

#pragma region Save/Load
	template <typename T>
	bool Serialize(T& stream) {
		return stream
			.Process(this->_offset)
			.Success();
	};

	virtual bool Load(ExStreamReader& stream, bool registerForChange) override
	{
		EffectScript::Load(stream, registerForChange);
		return this->Serialize(stream);
	}
	virtual bool Save(ExStreamWriter& stream) const override
	{
		EffectScript::Save(stream);
		return const_cast<InfoEffect*>(this)->Serialize(stream);
	}
#pragma endregion
private:
	void PrintInfoText(std::string text, ColorStruct houseColor, Point2D pos, InfoEntity data);

	static void OffsetAlign(Point2D& pos, std::wstring text, InfoEntity data);

	CoordStruct _offset; // 偏移量
};
