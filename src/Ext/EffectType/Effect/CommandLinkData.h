#pragma once

#include "EffectData.h"

class CommandLinkData : public EffectData
{
public:
	EFFECT_DATA(CommandLink);
	bool SyncSkill = true;
	bool SyncAttack = true;
	bool SyncMove = true;
	bool SyncAttackMove = true;
	bool SyncGuard = true;
	bool SyncAreaGuard = true;
	bool SyncStop = true;
	bool SyncScatter = true;
	bool SyncDeploy = true;

	virtual void Read(INIBufferReader* reader) override
	{
		Read(reader, "CommandLink.");
	}

	virtual void Read(INIBufferReader* reader, std::string title) override
	{
		EffectData::Read(reader, title);
		SyncSkill = reader->Get(title + "SyncSkill", SyncSkill);
		SyncAttack = reader->Get(title + "SyncAttack", SyncAttack);
		SyncMove = reader->Get(title + "SyncMove", SyncMove);
		SyncAttackMove = reader->Get(title + "SyncAttackMove", SyncAttackMove);
		SyncGuard = reader->Get(title + "SyncGuard", SyncGuard);
		SyncAreaGuard = reader->Get(title + "SyncAreaGuard", SyncAreaGuard);
		SyncStop = reader->Get(title + "SyncStop", SyncStop);
		SyncScatter = reader->Get(title + "SyncScatter", SyncScatter);
		SyncDeploy = reader->Get(title + "SyncDeploy", SyncDeploy);
	}

#pragma region save/load
	template <typename T>
	bool Serialize(T& stream)
	{
		return stream
			.Process(this->SyncSkill)
			.Process(this->SyncAttack)
			.Process(this->SyncMove)
			.Process(this->SyncAttackMove)
			.Process(this->SyncGuard)
			.Process(this->SyncAreaGuard)
			.Process(this->SyncStop)
			.Process(this->SyncScatter)
			.Process(this->SyncDeploy)
			.Success();
	};

	virtual bool Load(ExStreamReader& stream, bool registerForChange) override
	{
		EffectData::Load(stream, registerForChange);
		return this->Serialize(stream);
	}
	virtual bool Save(ExStreamWriter& stream) const override
	{
		EffectData::Save(stream);
		return const_cast<CommandLinkData*>(this)->Serialize(stream);
	}
#pragma endregion
};
