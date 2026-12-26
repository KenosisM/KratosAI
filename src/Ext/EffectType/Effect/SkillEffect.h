#pragma once

#include <string>

#include <TechnoClass.h>

#include "../EffectScript.h"
#include "SkillData.h"

class SkillEffect : public EffectScript
{
public:
	EFFECT_SCRIPT(Skill);

	virtual void Clean() override;
	virtual void OnStart() override;
	virtual void End(CoordStruct location) override;
	virtual void OnPause() override;
	virtual void OnRecover() override;
	virtual void ExtChanged() override;

	template <typename T>
	bool Serialize(T& stream)
	{
		return stream
			.Process(this->_count)
			.Success();
	}

	virtual bool Load(ExStreamReader& stream, bool registerForChange) override
	{
		EffectScript::Load(stream, registerForChange);
		bool res = this->Serialize(stream);
		if (this->_started && !this->_pause)
		{
			this->_grantedOwner = this->pObject;
		}
		return res;
	}
	virtual bool Save(ExStreamWriter& stream) const override
	{
		EffectScript::Save(stream);
		return const_cast<SkillEffect*>(this)->Serialize(stream);
	}

private:
	void ApplyPersistentGrants();
	void RevokePersistentGrants();

	int _count = 0;
	ObjectClass* _grantedOwner = nullptr;
};
