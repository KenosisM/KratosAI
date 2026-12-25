#pragma once

#include <GeneralStructures.h>

#include <Common/INI/INIConfig.h>

#include "EffectData.h"

class TurretSpinData : public EffectData
{
public:
	int Speed = 0;              // 旧版 65536 分度制炮塔水平转速（兼容保留）
	int SweepPeriod = 0;        // 全局/水平往复摇摆周期（帧）
	bool Freeze = false;        // 彻底锁死炮塔转动（含 2D 朝向与当前 3D 姿态）

	// VXL 炮塔三轴（FLH 局部坐标系）翻转与自旋（角度单位：度 / 度每帧）
	double FSpeed = 0.0;        // 绕 F 前后轴侧翻角速度（°/帧，兼容别名 FAnglePerStep）
	double LSpeed = 0.0;        // 绕 L 左右轴俯仰角速度（°/帧，兼容别名 LAnglePerStep）
	double HSpeed = 0.0;        // 绕 H 竖直轴水平自旋角速度（°/帧，兼容别名 HAnglePerStep）
	int FSweepPeriod = 0;       // F 轴往复周期（帧；0=跟随全局 SweepPeriod，<0=强制匀速连转）
	int LSweepPeriod = 0;       // L 轴往复周期（帧；0=跟随全局 SweepPeriod，<0=强制匀速连转）
	int HSweepPeriod = 0;       // H 轴往复周期（帧；0=跟随全局 SweepPeriod，<0=强制匀速连转）
	double FAngle = 0.0;        // F 轴静态侧翻偏置角（°）
	double LAngle = 0.0;        // L 轴静态俯仰偏置角（°）
	double HAngle = 0.0;        // H 轴静态水平偏置角（°）

	TurretSpinData() : EffectData()
	{ }

	virtual void Read(INIBufferReader* reader) override
	{
		Read(reader, "TurretSpin.");
	}

	virtual void Read(INIBufferReader* reader, std::string title) override
	{
		EffectData::Read(reader, title);

		Speed = reader->Get(title + "Speed", Speed);
		SweepPeriod = reader->Get(title + "SweepPeriod", SweepPeriod);
		Freeze = reader->Get(title + "Freeze", Freeze);

		FSpeed = reader->Get(title + "FAnglePerStep", FSpeed);
		LSpeed = reader->Get(title + "LAnglePerStep", LSpeed);
		HSpeed = reader->Get(title + "HAnglePerStep", HSpeed);
		FSpeed = reader->Get(title + "FSpeed", FSpeed);
		LSpeed = reader->Get(title + "LSpeed", LSpeed);
		HSpeed = reader->Get(title + "HSpeed", HSpeed);

		FSweepPeriod = reader->Get(title + "FSweepPeriod", FSweepPeriod);
		LSweepPeriod = reader->Get(title + "LSweepPeriod", LSweepPeriod);
		HSweepPeriod = reader->Get(title + "HSweepPeriod", HSweepPeriod);

		FAngle = reader->Get(title + "FAngle", FAngle);
		LAngle = reader->Get(title + "LAngle", LAngle);
		HAngle = reader->Get(title + "HAngle", HAngle);

		Enable = Freeze || Speed != 0 || SweepPeriod > 0
			|| FSpeed != 0.0 || LSpeed != 0.0 || HSpeed != 0.0
			|| FAngle != 0.0 || LAngle != 0.0 || HAngle != 0.0;
	}

	template <typename T>
	bool Serialize(T& stream)
	{
		stream
			.Process(Speed)
			.Process(SweepPeriod)
			.Process(Freeze)
			.Process(FSpeed)
			.Process(LSpeed)
			.Process(HSpeed)
			.Process(FSweepPeriod)
			.Process(LSweepPeriod)
			.Process(HSweepPeriod)
			.Process(FAngle)
			.Process(LAngle)
			.Process(HAngle)
			;
		return true;
	}

	virtual bool Load(ExStreamReader& stream, bool registerForChange) override
	{
		EffectData::Load(stream, registerForChange);
		return this->Serialize(stream);
	}

	virtual bool Save(ExStreamWriter& stream) const override
	{
		EffectData::Save(stream);
		return const_cast<TurretSpinData*>(this)->Serialize(stream);
	}
};
