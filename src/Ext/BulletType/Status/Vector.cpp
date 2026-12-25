#include "../BulletStatus.h"

#include <Ext/Helper/FLH.h>
#include <Ext/Helper/Physics.h>
#include <Ext/Helper/Weapon.h>
#include <Ext/Helper/Scripts.h>
#include <Ext/ObjectType/AttachEffect.h>

void BulletStatus::OnUpdate_Vector()
{
	// 被黑洞捕获时，停止 Vector 执行
	if (CaptureByBlackHole)
		return;

	// 记录帧前位置与速度（供 Force 模式覆写位置与抵消 Ballistic_Move 重力累积）
	_vectorStartPos = pBullet->GetCoords();
	_vectorPreStepVelocity = pBullet->Velocity;

	AttachEffect* aem = AEManager();
	if (!aem)
	{
		_vectorResult = {};
		VectorForced = false;
		return;
	}

	_vectorResult = aem->MarginVectorOffset();
	VectorForced = _vectorResult.Force;
}

void BulletStatus::OnUpdateEnd_Vector(CoordStruct& sourcePos)
{
	// 被黑洞捕获时，停止 Vector 执行
	if (CaptureByBlackHole)
		return;

	// Freeze 优先：锁定位置
	if (_vectorResult.Freeze && !_vectorResult.FrozenPos.IsEmpty())
	{
		pBullet->SetLocation(_vectorResult.FrozenPos);
		pBullet->SourceCoords = _vectorResult.FrozenPos;
		sourcePos = _vectorResult.FrozenPos;
		if (_vectorResult.ZeroVelocity)
		{
			pBullet->Velocity = BulletVelocity::Empty;
			pBullet->TargetCoords = _vectorResult.FrozenPos;
		}
		else if (pBullet->Type && pBullet->Type->ROT == 0 && !pBullet->Type->Vertical)
		{
			pBullet->Velocity = _vectorPreStepVelocity;
		}
		return;
	}

	if (VectorForced)
	{
		// Force=yes：纯 Vector 控制位置
		const CoordStruct desiredPos = _vectorStartPos + _vectorResult.MoveDisp;
		pBullet->SetLocation(desiredPos);
		pBullet->SourceCoords = desiredPos;
		sourcePos = desiredPos;

		if (_vectorResult.ZeroVelocity)
		{
			pBullet->Velocity = BulletVelocity::Empty;
			pBullet->TargetCoords = desiredPos;
		}
		else if (_vectorResult.AllowRotateUnit && !_vectorResult.MoveDisp.IsEmpty())
		{
			pBullet->Velocity = GetBulletVelocity(_vectorStartPos, desiredPos);
		}
		else if (pBullet->Type && pBullet->Type->ROT == 0 && !pBullet->Type->Vertical)
		{
			// SyncFacing=no 且为抛物线弹体时，抵消 Ballistic_Move 每帧累加的 -gravity，避免 Vector 结束瞬间垂直坠地
			pBullet->Velocity = _vectorPreStepVelocity;
		}
	}
	else if (!_vectorResult.MoveDisp.IsEmpty() || _vectorResult.ZeroVelocity)
	{
		// Force=no：引擎轨迹 + Vector 位移叠加
		CoordStruct enginePos = pBullet->GetCoords();
		enginePos.X += _vectorResult.MoveDisp.X;
		enginePos.Y += _vectorResult.MoveDisp.Y;
		enginePos.Z += _vectorResult.MoveDisp.Z;
		pBullet->SetLocation(enginePos);
		pBullet->SourceCoords = enginePos;
		sourcePos = enginePos;

		if (_vectorResult.ZeroVelocity)
		{
			pBullet->Velocity = BulletVelocity::Empty;
			pBullet->TargetCoords = enginePos;
		}
	}
}
