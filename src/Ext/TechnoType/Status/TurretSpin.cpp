#include "../TechnoStatus.h"

#include <cmath>

#include <Ext/Helper/Scripts.h>
#include <Ext/EffectType/Effect/TurretSpinData.h>

void TechnoStatus::OnUpdate_TurretSpin()
{
	if (!pTechno || IsDeadOrInvisible(pTechno))
	{
		_turretSpinActive = false;
		return;
	}

	AttachEffect* aem = AEManager();
	if (!aem)
	{
		_turretSpinActive = false;
		return;
	}

	TurretSpinData* pData = nullptr;
	bool freeze = false;
	aem->ForeachChild([&pData, &freeze](Component* c) {
		auto ae = dynamic_cast<AttachEffectScript*>(c);
		if (ae && ae->RefreshAliveOnce() && !ae->IsPaused() && ae->AEData.TurretSpin.Enable)
		{
			pData = &ae->AEData.TurretSpin;
			freeze = freeze || ae->AEData.TurretSpin.Freeze;
		}
	});

	if (!pData)
	{
		_turretSpinActive = false;
		_turretSpinFrozen = false;
		_turretSpin3D = {};
		if (_turret3DHasOffset)
		{
			DecayAttitudeQuat(_turret3DQuat, _turret3DHasOffset);
			if (IsBuilding())
			{
				pTechno->UpdatePlacement(PlacementType::Redraw);
			}
		}
		return;
	}

	// 激活标志供 Rotation_AI 的 hook 读取：跳过引擎对炮塔朝向的瞄准/回正覆写
	_turretSpinActive = true;
	FacingClass& turretFacing = IsBuilding() ? pTechno->PrimaryFacing : pTechno->SecondaryFacing;

	if (freeze)
	{
		if (!_turretSpinFrozen)
		{
			_turretSpinFrozenDir = turretFacing.Current();
			_turretSpinFrozenQuat = _turret3DQuat;
			_turretSpinFrozen = true;
		}
		turretFacing.SetCurrent(_turretSpinFrozenDir);
		turretFacing.SetDesired(_turretSpinFrozenDir);
		_turret3DQuat = _turretSpinFrozenQuat;
		_turret3DHasOffset = IsNonTrivialAttitudeQuat(_turret3DQuat);
		return;
	}
	_turretSpinFrozen = false;

	// 1. H 轴（水平炮塔旋转）：同时支持旧版 65536 分度 Speed 与新版度数制 HSpeed / HSweepPeriod
	DirStruct dir = turretFacing.Current();
	double bamVal = static_cast<double>(dir.GetValue()) + _turretSpin3D.subBamH;

	if (pData->Speed != 0)
	{
		const int period = pData->SweepPeriod;
		if (period <= 0)
		{
			bamVal += pData->Speed;
		}
		else
		{
			bamVal += _turretTime * pData->Speed;
			if (_turretFlip)
			{
				if (++_turretTime >= period)
					_turretFlip = false;
			}
			else
			{
				if (--_turretTime <= -period)
					_turretFlip = true;
			}
		}
	}

	if (pData->HSpeed != 0.0)
	{
		int effHPeriod = pData->HSweepPeriod;
		if (effHPeriod == 0 && pData->SweepPeriod > 0)
			effHPeriod = pData->SweepPeriod;
		else if (effHPeriod < 0)
			effHPeriod = 0;

		double stepDeg = pData->HSpeed;
		if (effHPeriod > 0)
		{
			if (_turretSpin3D.timeH > effHPeriod) _turretSpin3D.timeH = effHPeriod;
			if (_turretSpin3D.timeH < -effHPeriod) _turretSpin3D.timeH = -effHPeriod;
			stepDeg = pData->HSpeed * (static_cast<double>(_turretSpin3D.timeH) / static_cast<double>(effHPeriod));
			if (_turretSpin3D.flipH)
			{
				if (++_turretSpin3D.timeH >= effHPeriod)
					_turretSpin3D.flipH = false;
			}
			else
			{
				if (--_turretSpin3D.timeH <= -effHPeriod)
					_turretSpin3D.flipH = true;
			}
		}
		bamVal += stepDeg * (65536.0 / 360.0);
	}

	if (pData->Speed != 0 || pData->HSpeed != 0.0)
	{
		while (bamVal >= 32768.0) bamVal -= 65536.0;
		while (bamVal < -32768.0) bamVal += 65536.0;
		const short rounded = static_cast<short>(std::lround(bamVal));
		_turretSpin3D.subBamH = bamVal - static_cast<double>(rounded);
		dir.SetValue(rounded);
		turretFacing.SetCurrent(dir);
		turretFacing.SetDesired(dir);
	}

	// 2. VXL 炮塔三轴（F 侧翻 / L 俯仰 / H 偏置）局部翻转（含建筑 TurretAnimIsVoxel=yes）
	if (IsTurretVoxel())
	{
		const double curF = pData->FAngle + StepSpinAxisDeg(
			_turretSpin3D.accumF, _turretSpin3D.timeF, _turretSpin3D.flipF,
			pData->FSpeed, pData->FSweepPeriod, pData->SweepPeriod);
		const double curL = pData->LAngle + StepSpinAxisDeg(
			_turretSpin3D.accumL, _turretSpin3D.timeL, _turretSpin3D.flipL,
			pData->LSpeed, pData->LSweepPeriod, pData->SweepPeriod);
		const double curH = -pData->HAngle;

		_turret3DQuat = QuatFromFLHDegrees(curF, curL, curH);
		_turret3DHasOffset = IsNonTrivialAttitudeQuat(_turret3DQuat);
	}

	if (IsBuilding())
	{
		pTechno->UpdatePlacement(PlacementType::Redraw);
	}
}

void TechnoStatus::OnUpdateEnd_TurretSpin()
{
	if (!pTechno || IsDeadOrInvisible(pTechno) || !_turretSpinActive)
		return;

	FacingClass& turretFacing = IsBuilding() ? pTechno->PrimaryFacing : pTechno->SecondaryFacing;
	if (_turretSpinFrozen)
	{
		turretFacing.SetCurrent(_turretSpinFrozenDir);
		turretFacing.SetDesired(_turretSpinFrozenDir);
	}
	else
	{
		// 建筑炮塔没有 UnitClass 0x736A26 Rotation_AI 跳过钩子，帧尾同步 Desired=Current 阻断建筑炮塔朝目标回拽
		turretFacing.SetDesired(turretFacing.Current());
	}
}
