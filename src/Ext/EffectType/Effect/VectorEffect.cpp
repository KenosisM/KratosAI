#include "VectorEffect.h"

#include <cmath>

#include <Utilities/Debug.h>

#include <Kamikaze.h>
#include <SpawnManagerClass.h>
#include <JumpjetLocomotionClass.h>
#include <RocketLocomotionClass.h>

#include <Common/INI/INI.h>

#include <Ext/Helper/Scripts.h>
#include <Ext/Helper/Status.h>
#include <Ext/Helper/Physics.h>
#include <Ext/Helper/Weapon.h>
#include <Ext/Helper/FLH.h>
#include <Ext/Helper/StringEx.h>

#include <Ext/ObjectType/AttachEffect.h>
#include <Ext/EffectType/AttachEffectScript.h>
#include <Ext/TechnoType/TechnoStatus.h>
#include <Extension/TechnoExt.h>
#include <Ext/BulletType/BulletStatus.h>

namespace
{
	bool TryGetKamikazeTarget(TechnoClass* pTechno, CoordStruct& out)
	{
		AircraftClass* pAircraft = pTechno ? abstract_cast<AircraftClass*>(pTechno) : nullptr;
		if (!pAircraft)
			return false;
		auto& nodes = Kamikaze::Instance->Nodes;
		for (int i = 0; i < nodes.Count; i++)
		{
			Kamikaze::KamikazeControl* pControl = nodes[i];
			if (pControl && pControl->Item == pAircraft && pControl->Cell)
			{
				out = pControl->Cell->GetCoordsWithBridge();
				return true;
			}
		}
		return false;
	}

	bool TryGetSpawnManagerTarget(TechnoClass* pTechno, CoordStruct& out)
	{
		if (pTechno && pTechno->SpawnOwner && !IsDeadOrInvisible(pTechno->SpawnOwner))
		{
			if (SpawnManagerClass* pSM = pTechno->SpawnOwner->SpawnManager)
			{
				if (pSM->Target)
				{
					out = pSM->Target->GetCoords();
					return true;
				}
				if (pSM->Destination)
				{
					out = pSM->Destination->GetCoords();
					return true;
				}
			}
		}
		return false;
	}

	// 世界三轴常量（首次惰性计算后永久缓存，避免每帧构造 3 个 Matrix3D）
	void FillWorldAxes(CoordStruct& axisF, CoordStruct& axisL, CoordStruct& axisH)
	{
		static const CoordStruct s_WorldF = GetFLHAbsoluteCoords(CoordStruct::Empty, CoordStruct{ 1000, 0, 0 }, DirStruct{});
		static const CoordStruct s_WorldL = GetFLHAbsoluteCoords(CoordStruct::Empty, CoordStruct{ 0, 1000, 0 }, DirStruct{});
		static const CoordStruct s_WorldH = GetFLHAbsoluteCoords(CoordStruct::Empty, CoordStruct{ 0, 0, 1000 }, DirStruct{});
		axisF = s_WorldF;
		axisL = s_WorldL;
		axisH = s_WorldH;
	}
}

// ============================================================================
// 生命周期
// ============================================================================

void VectorEffect::Awake()
{
	EventSystems::General.AddHandler(Events::ObjectUnInitEvent, this, &VectorEffect::OnTechnoDelete);
}

void VectorEffect::Destroy()
{
	EventSystems::General.RemoveHandler(Events::ObjectUnInitEvent, this, &VectorEffect::OnTechnoDelete);
}

void VectorEffect::Clean()
{
	EffectScript::Clean();

	_isVirtualCenter = false;
	_useVectorDepth = 0;
	_overrideDuration = -1;
	_totalActiveFrames = 0;
	_sectionName.clear();
	_virtualHostPos = {};
	_virtualCenterPos = {};
	_pOriginVector = nullptr;

	_disabledElapsed = 0;
	_elapsedFrames = 0;
	_moveFrame = 0;
	_movementFrames = 0;
	_effectiveTimeStep = 1;
	_totalDuration = 0;

	_firstFramePos = {};
	_firstMoveInitialized = false;
	_lastPoint = {};
	_originPointValid = false;
	_lockedTargetPoint = {};
	_lockedTargetValid = false;
	_pLauncher = nullptr;
	_pSource = nullptr;
	_myCachedTarget = nullptr;
	_myCachedTargetPos = {};
	_myCachedTargetValid = false;

	_fAxisRad = 0.0;
	_fAxisDir = DirStruct(0);
	_randomTargetOffset = {};
	_targetOffsetActive = false;
	_randomOriginOffset = {};

	_prevCenter = {};
	_prevCenterValid = false;
	_circlePos = {};
	_circlePosValid = false;
	_circleDynamicSampled = false;
	_circleBaseHeightValid = false;
	_circleBaseHeight = 0;
	_hasDynamicOriginZDelta = false;
	_dynamicOriginZDelta = 0;

	_prevMoveToOrigin = {};
	_prevMoveToOriginValid = false;

	_overshootLocked = false;
	_overshootDirX = 0.0;
	_overshootDirY = 0.0;
	_overshootDirZ = 0.0;

	_motion = MotionState{};
}

AttachEffectScript* VectorEffect::ResolveOwnerAE()
{
	if (!_ae)
	{
		Component* cur = _parent;
		while (cur)
		{
			if (auto* aeScript = dynamic_cast<AttachEffectScript*>(cur))
			{
				_ae = aeScript;
				break;
			}
			cur = cur->GetParent();
		}
	}
	return _ae;
}

CoordStruct VectorEffect::GetCurrentPos()
{
	if (_isVirtualCenter)
		return _virtualHostPos;
	return pObject ? pObject->GetCoords() : CoordStruct::Empty;
}

int VectorEffect::GetEffectiveDurationFrames()
{
	if (_isVirtualCenter)
		return _overrideDuration;
	AttachEffectScript* ownerAE = ResolveOwnerAE();
	return ownerAE ? ownerAE->AEData.GetDuration() : -1;
}

// ============================================================================
// 公共数学工具（全部归一）
// ============================================================================

double VectorEffect::CalcArcOffsetAt(double height, double peakPercent, double t)
{
	if (std::abs(height) < 1e-6)
		return 0.0;
	if (t <= peakPercent)
	{
		double u = t / peakPercent;
		return height * u * (2.0 - u);
	}
	double u = (peakPercent < 1.0) ? (t - peakPercent) / (1.0 - peakPercent) : 0.0;
	return height * (1.0 - u * u);
}

VectorEffect::ArcDelta3D VectorEffect::RotateArcDelta(const CoordStruct& D, double rotDeg, double arcOffset)
{
	ArcDelta3D out{ 0.0, 0.0, 0.0 };
	if (std::abs(arcOffset) < 1e-9)
		return out;
	if (rotDeg == 0.0)
	{
		out.z = arcOffset;
		return out;
	}
	double dx = static_cast<double>(D.X);
	double dy = static_cast<double>(D.Y);
	double dz = static_cast<double>(D.Z);
	double dLen = std::sqrt(dx * dx + dy * dy + dz * dz);
	if (dLen <= 1e-6)
	{
		out.z = arcOffset;
		return out;
	}
	double dnx = dx / dLen, dny = dy / dLen, dnz = dz / dLen;
	double upDotD = dnz;
	double px = -dnx * upDotD, py = -dny * upDotD, pz = 1.0 - dnz * upDotD;
	double pLen = std::sqrt(px * px + py * py + pz * pz);
	if (pLen < 1e-6)
	{
		px = 1.0 - dnx * dnx;
		py = -dny * dnx;
		pz = -dnz * dnx;
		pLen = std::sqrt(px * px + py * py + pz * pz);
	}
	double pnx = px / pLen, pny = py / pLen, pnz = pz / pLen;
	double rad = Math::deg2rad(rotDeg);
	double c = std::cos(rad), s = std::sin(rad);
	out.x = (pnx * c + (dny * pnz - dnz * pny) * s) * arcOffset;
	out.y = (pny * c + (dnz * pnx - dnx * pnz) * s) * arcOffset;
	out.z = (pnz * c + (dnx * pny - dny * pnx) * s) * arcOffset;
	return out;
}

double VectorEffect::AdvanceShadowToward(MotionState& m, const CoordStruct& target, double step, double& outT)
{
	double sdx = static_cast<double>(target.X) - m.shadowX;
	double sdy = static_cast<double>(target.Y) - m.shadowY;
	double sdz = static_cast<double>(target.Z) - m.shadowZ;
	double shadowDist = std::sqrt(sdx * sdx + sdy * sdy + sdz * sdz);
	if (shadowDist > 1e-6)
	{
		double s = (step < shadowDist) ? step : shadowDist;
		m.shadowX += sdx / shadowDist * s;
		m.shadowY += sdy / shadowDist * s;
		m.shadowZ += sdz / shadowDist * s;
		m.shadowTraveled += s;
		sdx = static_cast<double>(target.X) - m.shadowX;
		sdy = static_cast<double>(target.Y) - m.shadowY;
		sdz = static_cast<double>(target.Z) - m.shadowZ;
		shadowDist = std::sqrt(sdx * sdx + sdy * sdy + sdz * sdz);
	}
	double total = m.shadowTraveled + shadowDist;
	outT = (total > 1e-6) ? (m.shadowTraveled / total) : 1.0;
	if (outT < 0.0) outT = 0.0;
	else if (outT > 1.0) outT = 1.0;
	return shadowDist;
}

// 曲线目标点差分/自愈取整：消除逐帧 static_cast<int> 截断导致的亚 lepton 弧线消失与终点漂移
CoordStruct VectorEffect::ComputeShadowCurveDisp(const CoordStruct& currentPos,
	const CoordStruct& totalArcSpan, double arcOffset)
{
	ArcDelta3D totalArc = RotateArcDelta(totalArcSpan, _motion.arcRotation, arcOffset);
	CoordStruct desired{
		static_cast<int>(std::lround(_motion.shadowX + totalArc.x)),
		static_cast<int>(std::lround(_motion.shadowY + totalArc.y)),
		static_cast<int>(std::lround(_motion.shadowZ + totalArc.z))
	};
	if (!_motion.prevCurvePosValid)
	{
		_motion.prevCurvePos = _firstFramePos;
		_motion.prevCurvePosValid = true;
	}
	CoordStruct disp = Data->Force ? (desired - currentPos) : (desired - _motion.prevCurvePos);
	_motion.prevCurvePos = desired;
	return disp;
}

void VectorEffect::RotateNormal3D(double& nx, double& ny, double& nz,
	double stepF, double stepL, double stepH)
{
	if (stepF != 0.0)
	{
		double rad = Math::deg2rad(stepF), c = std::cos(rad), s = std::sin(rad);
		double y = ny, z = nz;
		ny = y * c - z * s;
		nz = y * s + z * c;
	}
	if (stepL != 0.0)
	{
		double rad = Math::deg2rad(stepL), c = std::cos(rad), s = std::sin(rad);
		double x = nx, z = nz;
		nx = x * c - z * s;
		nz = x * s + z * c;
	}
	if (stepH != 0.0)
	{
		double rad = Math::deg2rad(stepH), c = std::cos(rad), s = std::sin(rad);
		double x = nx, y = ny;
		nx = x * c - y * s;
		ny = x * s + y * c;
	}
}

double VectorEffect::SampleDualRangeDouble(double m1, double M1, double m2, double M2, double fallback)
{
	bool v1 = M1 > m1;
	bool v2 = M2 > m2;
	if (v1 && v2)
	{
		return Random::RandomRanged(0, 1)
			? (m2 + (M2 - m2) * Random::RandomDouble())
			: (m1 + (M1 - m1) * Random::RandomDouble());
	}
	if (v2)
		return m2 + (M2 - m2) * Random::RandomDouble();
	if (v1)
		return m1 + (M1 - m1) * Random::RandomDouble();
	return fallback;
}

int VectorEffect::SampleDualRangeInt(double m1, double M1, double m2, double M2, int fallback)
{
	bool v1 = M1 > m1;
	bool v2 = M2 > m2;
	if (!v1 && !v2)
		return fallback;
	return static_cast<int>(std::lround(SampleDualRangeDouble(m1, M1, m2, M2, static_cast<double>(fallback))));
}

double VectorEffect::ResolveAngleStep(double perStep, double m1, double M1, double m2, double M2)
{
	if (perStep != 0.0)
		return perStep;
	return SampleDualRangeDouble(m1, M1, m2, M2, 0.0);
}

// ============================================================================
// 1. OriginFinder & 2. FrameAxesResolver
// ============================================================================

DirStruct VectorEffect::GetUnitFacing(TechnoClass* pUnit, bool onTurret)
{
	if (!pUnit)
		return DirStruct{};
	if (onTurret)
		return pUnit->TurretFacing().Current();
	if (FootClass* pFoot = abstract_cast<FootClass*>(pUnit))
	{
		if (pUnit->GetTechnoType()->Locomotor == LocomotionClass::CLSIDs::Jumpjet)
		{
			if (auto* jjLoco = dynamic_cast<JumpjetLocomotionClass*>(pFoot->Locomotor.get()))
				return jjLoco->LocomotionFacing.Current();
		}
	}
	return pUnit->PrimaryFacing.Current();
}

ObjectClass* VectorEffect::ResolveOriginObject(VectorData::VectorOrigin origin)
{
	switch (origin)
	{
	case VectorData::VectorOrigin::Launcher:
		return (_pLauncher && !IsDeadOrInvisible(_pLauncher)) ? _pLauncher : nullptr;
	case VectorData::VectorOrigin::Source:
		return (_pSource && !IsDeadOrInvisible(_pSource)) ? _pSource : nullptr;
	case VectorData::VectorOrigin::Target:
	{
		if (_myCachedTargetValid && _myCachedTarget)
		{
			if (ObjectClass* pMyObj = abstract_cast<ObjectClass*>(_myCachedTarget))
			{
				if (!IsDeadOrInvisible(pMyObj))
					return pMyObj;
			}
		}
		AbstractClass* pTgt = pBullet ? pBullet->Target : (pTechno ? pTechno->Target : nullptr);
		if (ObjectClass* pObj = abstract_cast<ObjectClass*>(pTgt))
		{
			if (!IsDeadOrInvisible(pObj))
				return pObj;
		}
		if (pTechno)
		{
			if (TechnoStatus* status = GetStatus<TechnoExt, TechnoStatus>(pTechno))
			{
				if (ObjectClass* pCached = abstract_cast<ObjectClass*>(status->GetVectorCachedTarget()))
				{
					if (!IsDeadOrInvisible(pCached))
						return pCached;
				}
			}
		}
		return nullptr;
	}
	case VectorData::VectorOrigin::Self:
	default:
		return (pObject && !IsDeadOrInvisible(pObject)) ? pObject : nullptr;
	}
}

TechnoClass* VectorEffect::FindOriginTechno()
{
	return abstract_cast<TechnoClass*>(ResolveOriginObject(Data->Origin));
}

bool VectorEffect::GetTargetPosFromChain(CoordStruct& out, bool preferCache)
{
	if (preferCache && _myCachedTargetValid)
	{
		out = _myCachedTargetPos;
		return true;
	}
	if (pBullet && pBullet->Target)
	{
		ObjectClass* pTgtObj = abstract_cast<ObjectClass*>(pBullet->Target);
		if (!pTgtObj || !IsDeadOrInvisible(pTgtObj))
		{
			out = pBullet->Target->GetCoords();
			return true;
		}
	}
	if (pBullet)
	{
		out = pBullet->TargetCoords;
		return true;
	}
	if (pTechno && pTechno->Target)
	{
		ObjectClass* pTgtObj = abstract_cast<ObjectClass*>(pTechno->Target);
		if (!pTgtObj || !IsDeadOrInvisible(pTgtObj))
		{
			if (CellClass* pTgtCell = abstract_cast<CellClass*>(pTechno->Target))
				out = pTgtCell->GetCoordsWithBridge();
			else
				out = pTechno->Target->GetCoords();
			return true;
		}
	}
	if (pTechno)
	{
		CoordStruct spawnPos{};
		if (TryGetKamikazeTarget(pTechno, spawnPos) || TryGetSpawnManagerTarget(pTechno, spawnPos))
		{
			out = spawnPos;
			return true;
		}
		if (FootClass* pFoot = abstract_cast<FootClass*>(pTechno))
		{
			if (pFoot->Destination)
			{
				if (CellClass* pDestCell = abstract_cast<CellClass*>(pFoot->Destination))
					out = pDestCell->GetCoordsWithBridge();
				else
					out = pFoot->Destination->GetCoords();
				return true;
			}
		}
		if (preferCache)
		{
			if (TechnoStatus* status = GetStatus<TechnoExt, TechnoStatus>(pTechno))
			{
				if (status->HasVectorTargetCache())
				{
					out = status->GetVectorCachedCell();
					return true;
				}
			}
		}
	}
	return false;
}

void VectorEffect::CacheTargetNow()
{
	if (_isVirtualCenter || !pTechno)
		return;
	TechnoStatus* status = GetStatus<TechnoExt, TechnoStatus>(pTechno);

	// 每个 VectorEffect 独立维护自己的目标快照，互不劫持并发 Vector；TechnoStatus 仅作为 Next= 跨段失标时的兜底
	if (_myCachedTargetValid)
	{
		if (Data->OriginNoUpdate)
			return;
		if (_myCachedTarget)
		{
			if (TechnoClass* pTgt = abstract_cast<TechnoClass*>(_myCachedTarget))
			{
				if (!IsDeadOrInvisible(pTgt))
				{
					_myCachedTargetPos = pTgt->GetCoords();
					if (status)
						status->SetVectorTargetCache(_myCachedTarget, _myCachedTargetPos);
				}
			}
		}
		return;
	}

	AbstractClass* candTarget = nullptr;
	CoordStruct candCell{};
	bool got = false;

	auto readTargetCoords = [](AbstractClass* pAbs) -> CoordStruct {
		if (CellClass* pCell = abstract_cast<CellClass*>(pAbs))
			return pCell->GetCoordsWithBridge();
		return pAbs->GetCoords();
	};

	if (pTechno->SpawnOwner && !IsDeadOrInvisible(pTechno->SpawnOwner))
	{
		if (pTechno->SpawnOwner->Target)
		{
			TechnoClass* pTgt = abstract_cast<TechnoClass*>(pTechno->SpawnOwner->Target);
			if (!pTgt || !IsDeadOrInvisible(pTgt))
			{
				candTarget = pTechno->SpawnOwner->Target;
				candCell = readTargetCoords(candTarget);
				got = true;
			}
		}
		SpawnManagerClass* pSM = pTechno->SpawnOwner->SpawnManager;
		if (!got && pSM && pSM->Target)
		{
			TechnoClass* pTgt = abstract_cast<TechnoClass*>(pSM->Target);
			if (!pTgt || !IsDeadOrInvisible(pTgt))
			{
				candTarget = pSM->Target;
				candCell = readTargetCoords(candTarget);
				got = true;
			}
		}
		if (!got && pSM && pSM->Destination)
		{
			candCell = readTargetCoords(pSM->Destination);
			got = true;
		}
		if (!got)
		{
			CoordStruct kamikazePos{};
			if (TryGetKamikazeTarget(pTechno, kamikazePos))
			{
				candCell = kamikazePos;
				got = true;
			}
		}
		if (!got && pTechno->Target)
		{
			candTarget = pTechno->Target;
			candCell = readTargetCoords(candTarget);
			got = true;
		}
	}
	else if (pTechno->Target)
	{
		TechnoClass* pTgt = abstract_cast<TechnoClass*>(pTechno->Target);
		if (!pTgt || !IsDeadOrInvisible(pTgt))
		{
			candTarget = pTechno->Target;
			candCell = readTargetCoords(candTarget);
			got = true;
		}
	}

	// 实时来源全部为空时（典型如子机导弹跨 Next= 段且母体已清空目标），回退继承 TechnoStatus 上一段留下的缓存
	if (!got && status && status->HasVectorTargetCache())
	{
		candTarget = status->GetVectorCachedTarget();
		candCell = status->GetVectorCachedCell();
		got = true;
	}

	if (got)
	{
		_myCachedTarget = candTarget;
		_myCachedTargetPos = candCell;
		_myCachedTargetValid = true;
		if (status)
			status->SetVectorTargetCache(candTarget, candCell);
	}
}

CoordStruct VectorEffect::ResolveTilting(const CoordStruct& base, CoordStruct flh, PoseParams pose)
{
	if (flh.IsEmpty())
		return base;
	if (pose.worldDirect)
		return GetFLHAbsoluteCoords(base, flh, DirStruct{});
	if (pose.useUnitPose && pose.anchor && !IsDeadOrInvisible(pose.anchor))
	{
		CoordStruct mtxPos = GetFLHAbsoluteCoords(pose.anchor, flh, pose.onTurret);
		return base + (mtxPos - pose.anchor->GetCoords());
	}
	double cosT = std::cos(pose.tilt), sinT = std::sin(pose.tilt);
	CoordStruct flhRot{
		static_cast<int>(std::lround(flh.X * cosT - flh.Z * sinT)),
		flh.Y,
		static_cast<int>(std::lround(flh.X * sinT + flh.Z * cosT))
	};
	return GetFLHAbsoluteCoords(base, flhRot, pose.facing);
}

// 纯旋转变换（剥离单位世界位移与 TurretOffset 仿射平移，单次矩阵构建，零 INI 查找）
CoordStruct VectorEffect::RotateVectorByUnitPose(TechnoClass* pUnit, bool onTurret, CoordStruct flh)
{
	if (!pUnit || flh.IsEmpty())
		return CoordStruct::Empty;
	if (pUnit->WhatAmI() == AbstractType::Building)
		return GetFLHAbsoluteOffset(flh, pUnit->PrimaryFacing.Current());

	Matrix3D mtx = GetMatrix3D(pUnit);
	mtx.row[0][3] = 0.0f;
	mtx.row[1][3] = 0.0f;
	mtx.row[2][3] = 0.0f;
	if (onTurret && pUnit->HasTurret())
	{
		double turretRad = pUnit->TurretFacing().Current().GetRadian();
		double bodyRad = pUnit->PrimaryFacing.Current().GetRadian();
		mtx.RotateZ(static_cast<float>(turretRad - bodyRad));
	}
	Vector3D<float> offset = GetFLHOffset(mtx, flh);
	return CoordStruct{
		static_cast<int>(std::lround(offset.X)),
		static_cast<int>(std::lround(offset.Y)),
		static_cast<int>(std::lround(offset.Z))
	};
}

bool VectorEffect::GetNormalFrameAxes(ObjectClass* pAnchor, bool onTurret,
	CoordStruct& axisF, CoordStruct& axisL, CoordStruct& axisH)
{
	if (!pAnchor || IsDeadOrInvisible(pAnchor))
		return false;
	if (TechnoClass* pAnchorT = abstract_cast<TechnoClass*>(pAnchor))
	{
		if (pAnchorT->WhatAmI() == AbstractType::Building)
		{
			DirStruct dir = pAnchorT->PrimaryFacing.Current();
			axisF = GetFLHAbsoluteOffset(CoordStruct{ 1000, 0, 0 }, dir);
			axisL = GetFLHAbsoluteOffset(CoordStruct{ 0, 1000, 0 }, dir);
			axisH = GetFLHAbsoluteOffset(CoordStruct{ 0, 0, 1000 }, dir);
			return true;
		}
		// 单次构建纯旋转矩阵，提取三轴（剥离 TurretOffset 平移，避免污染法向量方向）
		Matrix3D mtx = GetMatrix3D(pAnchorT);
		mtx.row[0][3] = 0.0f;
		mtx.row[1][3] = 0.0f;
		mtx.row[2][3] = 0.0f;
		if (onTurret && pAnchorT->HasTurret())
		{
			double turretRad = pAnchorT->TurretFacing().Current().GetRadian();
			double bodyRad = pAnchorT->PrimaryFacing.Current().GetRadian();
			mtx.RotateZ(static_cast<float>(turretRad - bodyRad));
		}
		Matrix3D mF = mtx, mL = mtx, mH = mtx;
		Vector3D<float> vF = GetFLHOffset(mF, CoordStruct{ 1000, 0, 0 });
		Vector3D<float> vL = GetFLHOffset(mL, CoordStruct{ 0, 1000, 0 });
		Vector3D<float> vH = GetFLHOffset(mH, CoordStruct{ 0, 0, 1000 });
		axisF = { static_cast<int>(std::lround(vF.X)), static_cast<int>(std::lround(vF.Y)), static_cast<int>(std::lround(vF.Z)) };
		axisL = { static_cast<int>(std::lround(vL.X)), static_cast<int>(std::lround(vL.Y)), static_cast<int>(std::lround(vL.Z)) };
		axisH = { static_cast<int>(std::lround(vH.X)), static_cast<int>(std::lround(vH.Y)), static_cast<int>(std::lround(vH.Z)) };
		return true;
	}
	if (BulletClass* pBulletAnchor = abstract_cast<BulletClass*>(pAnchor))
	{
		DirStruct bDir = Facing(pBulletAnchor, pBulletAnchor->GetCoords());
		axisF = GetFLHAbsoluteOffset(CoordStruct{ 1000, 0, 0 }, bDir);
		axisL = GetFLHAbsoluteOffset(CoordStruct{ 0, 1000, 0 }, bDir);
		axisH = GetFLHAbsoluteOffset(CoordStruct{ 0, 0, 1000 }, bDir);
		return true;
	}
	return false;
}

CoordStruct VectorEffect::ResolveOriginTilting(const CoordStruct& base, const CoordStruct& currentPos)
{
	if (Data->OriginFLH.IsEmpty())
		return base;

	PoseParams pose;
	if (Data->OriginIsOnWorld)
	{
		pose.worldDirect = true;
		return ResolveTilting(base, Data->OriginFLH, pose);
	}

	if (Data->Origin == VectorData::VectorOrigin::Self)
	{
		if (pTechno && Data->AllowOriginTilt)
		{
			pose.useUnitPose = true;
			pose.anchor = pTechno;
			pose.onTurret = Data->OriginIsOnTurret;
		}
		else if (pTechno)
		{
			pose.facing = GetUnitFacing(pTechno, Data->OriginIsOnTurret);
		}
		else if (pBullet)
		{
			pose.facing = Data->OriginNoUpdate ? _fAxisDir : Facing(pBullet, currentPos);
		}
		else
		{
			pose.facing = _fAxisDir;
		}
		return ResolveTilting(base, Data->OriginFLH, pose);
	}

	if (TechnoClass* pOriginTechno = FindOriginTechno())
	{
		if (Data->AllowOriginTilt)
		{
			pose.useUnitPose = true;
			pose.anchor = pOriginTechno;
			pose.onTurret = Data->OriginIsOnTurret;
		}
		else
		{
			pose.facing = GetUnitFacing(pOriginTechno, Data->OriginIsOnTurret);
		}
	}
	else
	{
		pose.facing = Point2Dir(base, currentPos);
	}
	return ResolveTilting(base, Data->OriginFLH, pose);
}

CoordStruct VectorEffect::ResolveOriginPoint(const CoordStruct& currentPos)
{
	// 虚拟圆心管线（Vector.Origin.UseVector）：由子 VectorEffect 独立推进 _virtualCenterPos
	if (_pOriginVector)
	{
		if (_pOriginVector->IsActive())
		{
			if (_pOriginVector->_overrideDuration > 0
				&& _pOriginVector->_totalActiveFrames >= _pOriginVector->_overrideDuration)
			{
				_pOriginVector->Deactivate();
			}
			else
			{
				VectorResult childRes = _pOriginVector->StepVirtualCenter(_virtualCenterPos);
				_virtualCenterPos += childRes.MoveDisp;
			}
		}
		if (Data->OriginFLH.IsEmpty())
			return _virtualCenterPos;
		if (Data->OriginNoUpdate)
		{
			if (!_originPointValid)
			{
				_lastPoint = ResolveOriginTilting(CoordStruct::Empty, currentPos);
				_originPointValid = true;
			}
			return _virtualCenterPos + _lastPoint;
		}
		return ResolveOriginTilting(_virtualCenterPos, currentPos);
	}

	// 标准单层 Origin 管线
	if (Data->OriginNoUpdate)
	{
		if (!_originPointValid && Data->Origin == VectorData::VectorOrigin::Target)
		{
			CoordStruct rawTarget{};
			if (GetTargetPosFromChain(rawTarget, true))
			{
				_lastPoint = ResolveOriginTilting(rawTarget, currentPos);
				_originPointValid = true;
			}
		}
		return _originPointValid ? _lastPoint : currentPos;
	}

	if (Data->Origin == VectorData::VectorOrigin::Self)
	{
		CoordStruct pt = ResolveOriginTilting(currentPos, currentPos);
		_lastPoint = pt;
		_originPointValid = true;
		return pt;
	}

	if (TechnoClass* pOriginTechno = FindOriginTechno())
	{
		CoordStruct pt = ResolveOriginTilting(pOriginTechno->GetCoords(), currentPos);
		_lastPoint = pt;
		_originPointValid = true;
		return pt;
	}

	// 无活锚单位（打地面格子或参考单位已死）：首次固化完整解算点，后续帧直接停更复用
	if (!_originPointValid)
	{
		CoordStruct rawBase = currentPos;
		if (Data->Origin == VectorData::VectorOrigin::Target)
		{
			GetTargetPosFromChain(rawBase, true);
		}
		else if (ObjectClass* pRef = ResolveOriginObject(Data->Origin))
		{
			rawBase = pRef->GetCoords();
		}
		_lastPoint = ResolveOriginTilting(rawBase, currentPos);
		_originPointValid = true;
	}
	return _lastPoint;
}

DirStruct VectorEffect::UpdateFAxis(const CoordStruct& currentPos, const CoordStruct& startPoint,
	bool hasNormal, double& effectiveFacing)
{
	if (Data->OriginIsOnWorld)
	{
		effectiveFacing = 0.0;
		return DirStruct{};
	}

	DirStruct fAxisDir = _fAxisDir;

	// OriginNoUpdate 只控制原点坐标是否刷新，不冻结坐标系 F 轴计算
	switch (Data->Origin)
	{
	case VectorData::VectorOrigin::Self:
		if (pTechno)
			fAxisDir = GetUnitFacing(pTechno, Data->OriginIsOnTurret);
		else if (pBullet)
			fAxisDir = Facing(pBullet, currentPos);
		_fAxisDir = fAxisDir;
		break;

	case VectorData::VectorOrigin::Launcher:
	case VectorData::VectorOrigin::Source:
	case VectorData::VectorOrigin::Target:
		if (Data->IsOnOrigin)
		{
			if (TechnoClass* pUnit = FindOriginTechno())
			{
				fAxisDir = GetUnitFacing(pUnit, Data->OriginIsOnTurret);
				_fAxisDir = fAxisDir;
			}
			// 若锚单位中途死亡或无单位，保留最后存活帧/初始锁定的 _fAxisDir，避免突变跳角
		}
		else
		{
			if (startPoint != currentPos)
			{
				fAxisDir = Point2Dir(startPoint, currentPos);
				_fAxisDir = fAxisDir;
			}
		}
		break;
	}

	if (!hasNormal)
		effectiveFacing = fAxisDir.GetRadian();
	return fAxisDir;
}

void VectorEffect::UpdateNormalField(bool hasNormal, double& effectiveFacing, double& effectiveTilt)
{
	if (Data->OriginIsOnWorld)
	{
		effectiveTilt = 0.0;
		return;
	}

	bool normalActive = hasNormal
		|| Data->IsNormalOnOrigin
		|| _motion.normalStepF != 0.0 || _motion.normalStepL != 0.0 || _motion.normalStepH != 0.0
		|| Data->NormalFLissajous > 0.0 || Data->NormalLLissajous > 0.0 || Data->NormalHLissajous > 0.0;
	if (!normalActive)
		return;

	double rotF = Data->NormalFLissajous > 0.0 ? (_motion.normalLissajousF += Data->NormalFLissajous) : _motion.normalStepF;
	double rotL = Data->NormalLLissajous > 0.0 ? (_motion.normalLissajousL += Data->NormalLLissajous) : _motion.normalStepL;
	double rotH = Data->NormalHLissajous > 0.0 ? (_motion.normalLissajousH += Data->NormalHLissajous) : _motion.normalStepH;
	RotateNormal3D(_motion.normalX, _motion.normalY, _motion.normalZ, rotF, rotL, rotH);

	if (Data->IsNormalOnOrigin)
	{
		ObjectClass* pAnchorObj = ResolveOriginObject(Data->Origin);
		if (GetNormalFrameAxes(pAnchorObj, Data->NormalIsOnTurret,
			_motion.normalAxisF, _motion.normalAxisL, _motion.normalAxisH))
		{
			_motion.normalWorldValid = true;
		}
		else if (!_motion.normalWorldValid)
		{
			FillWorldAxes(_motion.normalAxisF, _motion.normalAxisL, _motion.normalAxisH);
			_motion.normalWorldValid = true;
		}
	}
	else if (!_motion.normalWorldValid)
	{
		FillWorldAxes(_motion.normalAxisF, _motion.normalAxisL, _motion.normalAxisH);
		_motion.normalWorldValid = true;
	}

	double nF = _motion.normalX, nL = _motion.normalY, nH = _motion.normalZ;
	_motion.normalWorldX = nF * _motion.normalAxisF.X + nL * _motion.normalAxisL.X + nH * _motion.normalAxisH.X;
	_motion.normalWorldY = nF * _motion.normalAxisF.Y + nL * _motion.normalAxisL.Y + nH * _motion.normalAxisH.Y;
	_motion.normalWorldZ = nF * _motion.normalAxisF.Z + nL * _motion.normalAxisL.Z + nH * _motion.normalAxisH.Z;

	double wx = _motion.normalWorldX, wy = _motion.normalWorldY, wz = _motion.normalWorldZ;
	double lenXY = std::sqrt(wx * wx + wy * wy);
	effectiveFacing = lenXY > 1e-6 ? std::atan2(wy, wx) : 0.0;
	effectiveTilt = lenXY > 1e-6 ? std::atan2(wz, lenXY) : (wz >= 0.0 ? M_PI / 2.0 : -M_PI / 2.0);
}

// ============================================================================
// 3. TargetFinder
// ============================================================================

DirStruct VectorEffect::GetTargetOffsetConsumerDir(DirStruct fAxisDir)
{
	if (!Data->TargetOffsetNormalOnOrigin || Data->OriginIsOnWorld || Data->TargetIsOnWorld)
		return DirStruct{};
	if (TechnoClass* pOffAnchor = FindOriginTechno())
		return GetUnitFacing(pOffAnchor, Data->TargetIsOnTurret);
	if (Data->Origin == VectorData::VectorOrigin::Self && pBullet)
		return fAxisDir;
	return DirStruct{};
}

CoordStruct VectorEffect::ResolveTargetPoint(const CoordStruct& startPoint, DirStruct fAxisDir,
	const CoordStruct& currentPos)
{
	bool originRefAlive = (Data->Origin == VectorData::VectorOrigin::Self)
		|| (_pOriginVector != nullptr && _pOriginVector->IsActive())
		|| (FindOriginTechno() != nullptr);

	if ((Data->OriginNoUpdate || !originRefAlive) && _lockedTargetValid)
		return _lockedTargetPoint;

	TechnoClass* pAnchorUnit = nullptr;
	if (!Data->OriginIsOnWorld && !Data->TargetIsOnWorld)
	{
		if (Data->Origin == VectorData::VectorOrigin::Self)
			pAnchorUnit = pTechno;
		else if (Data->IsOnOrigin)
			pAnchorUnit = FindOriginTechno();
	}

	CoordStruct targetPoint{};
	if (pAnchorUnit && !IsDeadOrInvisible(pAnchorUnit))
	{
		PoseParams pose;
		pose.anchor = pAnchorUnit;
		pose.onTurret = Data->TargetIsOnTurret;
		if (Data->TargetSameTilt)
			pose.useUnitPose = true;
		else
			pose.facing = GetUnitFacing(pAnchorUnit, Data->TargetIsOnTurret);
		targetPoint = ResolveTilting(startPoint, Data->TargetFLH, pose);
	}
	else
	{
		PoseParams pose;
		if (Data->TargetIsOnWorld || Data->OriginIsOnWorld)
		{
			pose.worldDirect = true;
		}
		else if (Data->Origin != VectorData::VectorOrigin::Self && !Data->IsOnOrigin)
		{
			pose.facing = fAxisDir;
			double ddx = static_cast<double>(currentPos.X - startPoint.X);
			double ddy = static_cast<double>(currentPos.Y - startPoint.Y);
			double ddz = static_cast<double>(currentPos.Z - startPoint.Z);
			double lenXY = std::sqrt(ddx * ddx + ddy * ddy);
			if (lenXY > 1e-6)
			{
				if (Data->CoordinateTilt)
					pose.tilt = std::atan2(ddz, lenXY);
				pose.facing = Point2Dir(startPoint, currentPos);
			}
		}
		else
		{
			pose.facing = fAxisDir;
		}
		targetPoint = ResolveTilting(startPoint, Data->TargetFLH, pose);
	}

	if (_targetOffsetActive)
	{
		CoordStruct offsetWorld{};
		if (Data->TargetOffsetNormalOnOrigin && !Data->OriginIsOnWorld && !Data->TargetIsOnWorld)
		{
			if (TechnoClass* pOffAnchor = FindOriginTechno())
			{
				if (Data->TargetSameTilt)
					offsetWorld = RotateVectorByUnitPose(pOffAnchor, Data->TargetIsOnTurret, _randomTargetOffset);
				else
					offsetWorld = GetFLHAbsoluteOffset(_randomTargetOffset, GetUnitFacing(pOffAnchor, Data->TargetIsOnTurret));
			}
			else if (Data->Origin == VectorData::VectorOrigin::Self && pBullet)
			{
				offsetWorld = GetFLHAbsoluteOffset(_randomTargetOffset, fAxisDir);
			}
			else
			{
				offsetWorld = GetFLHAbsoluteCoords(CoordStruct::Empty, _randomTargetOffset, DirStruct{});
			}
		}
		else
		{
			offsetWorld = _randomTargetOffset;
		}
		targetPoint += offsetWorld;
	}

	_lockedTargetPoint = targetPoint;
	_lockedTargetValid = true;
	return targetPoint;
}

// ============================================================================
// OnStart 初始化管线
// ============================================================================

void VectorEffect::ParseCommon()
{
	_disabledElapsed = 0;
	_elapsedFrames = 0;
	_moveFrame = 0;
	_movementFrames = 0;
	_totalActiveFrames = 0;
	_effectiveTimeStep = Data->TimeStep > 0 ? Data->TimeStep : 1;
	_firstFramePos = GetCurrentPos();
	_firstMoveInitialized = false;

	int durFrames = GetEffectiveDurationFrames();
	_totalDuration = durFrames > 0 ? (durFrames / _effectiveTimeStep) : 0;
}

void VectorEffect::ParseTargetOffset()
{
	bool hasRadius = (Data->TargetOffsetRadiusMin < Data->TargetOffsetRadiusMax)
		|| (Data->TargetOffsetRadiusMin2 < Data->TargetOffsetRadiusMax2);
	bool hasFLH = (Data->TargetOffsetFMin < Data->TargetOffsetFMax) || (Data->TargetOffsetFMin2 < Data->TargetOffsetFMax2)
		|| (Data->TargetOffsetLMin < Data->TargetOffsetLMax) || (Data->TargetOffsetLMin2 < Data->TargetOffsetLMax2)
		|| (Data->TargetOffsetHMin < Data->TargetOffsetHMax) || (Data->TargetOffsetHMin2 < Data->TargetOffsetHMax2);
	_targetOffsetActive = hasRadius || hasFLH;

	if (hasRadius)
	{
		double radius = SampleDualRangeDouble(
			Data->TargetOffsetRadiusMin, Data->TargetOffsetRadiusMax,
			Data->TargetOffsetRadiusMin2, Data->TargetOffsetRadiusMax2, 0.0);
		if (Data->TargetOffsetSphere)
		{
			double u = Random::RandomDouble() * 2.0 - 1.0;
			double phi = Random::RandomDouble() * 2.0 * M_PI;
			double rXY = radius * std::sqrt(1.0 - u * u);
			_randomTargetOffset.X = static_cast<int>(std::lround(rXY * std::cos(phi)));
			_randomTargetOffset.Y = static_cast<int>(std::lround(rXY * std::sin(phi)));
			_randomTargetOffset.Z = static_cast<int>(std::lround(radius * u));
		}
		else
		{
			double flhAngle = 0.0;
			bool hasAngleRange = (Data->TargetOffsetAngleMin < Data->TargetOffsetAngleMax)
				|| (Data->TargetOffsetAngleMin2 < Data->TargetOffsetAngleMax2);
			if (hasAngleRange)
			{
				double len1 = Data->TargetOffsetAngleMax - Data->TargetOffsetAngleMin;
				double len2 = Data->TargetOffsetAngleMax2 - Data->TargetOffsetAngleMin2;
				double total = (len1 > 0.0 ? len1 : 0.0) + (len2 > 0.0 ? len2 : 0.0);
				double u = Random::RandomDouble() * total;
				double deg = (len1 > 0.0 && u < len1)
					? (Data->TargetOffsetAngleMin + u)
					: (Data->TargetOffsetAngleMin2 + (u - (len1 > 0.0 ? len1 : 0.0)));

				CoordStruct hostPos = GetCurrentPos();
				CoordStruct refPos{};
				bool hasBase = false;
				if (Data->Origin == VectorData::VectorOrigin::Target)
				{
					hasBase = GetTargetPosFromChain(refPos, true);
				}
				else if (ObjectClass* pOriginObj = ResolveOriginObject(Data->Origin))
				{
					refPos = pOriginObj->GetCoords();
					hasBase = true;
				}
				if (hasBase)
				{
					double beta = std::atan2(static_cast<double>(hostPos.Y - refPos.Y), static_cast<double>(hostPos.X - refPos.X));
					DirStruct fallbackSelfDir = pBullet ? Facing(pBullet, hostPos) : (pTechno ? GetUnitFacing(pTechno, Data->OriginIsOnTurret) : DirStruct{});
					double consumerRad = GetTargetOffsetConsumerDir(fallbackSelfDir).GetRadian();
					flhAngle = -consumerRad - beta - Math::deg2rad(deg);
				}
				else
				{
					flhAngle = Random::RandomDouble() * 2.0 * M_PI;
				}
			}
			else
			{
				flhAngle = Random::RandomDouble() * 2.0 * M_PI;
			}

			// 法向量定义的圆面正交基：e1 在 (0,0,1) 时精确对齐 +F，e2 对齐 +L，消除 90° 相位偏移
			CoordStruct norm = Data->TargetOffsetNormal.IsEmpty() ? CoordStruct{ 0, 0, 1 } : Data->TargetOffsetNormal;
			double fwF = static_cast<double>(norm.X);
			double fwL = static_cast<double>(norm.Y);
			double fwH = static_cast<double>(norm.Z);
			double lenFL = std::sqrt(fwF * fwF + fwL * fwL);
			double facing = lenFL > 1e-6 ? std::atan2(fwL, fwF) : 0.0;
			double tilt = lenFL > 1e-6 ? std::atan2(fwH, lenFL) : (fwH >= 0.0 ? M_PI / 2.0 : -M_PI / 2.0);
			double cosF = std::cos(facing), sinF = std::sin(facing);
			double cosT = std::cos(tilt), sinT = std::sin(tilt);
			double r1 = radius * std::cos(flhAngle);
			double r2 = radius * std::sin(flhAngle);
			_randomTargetOffset.X = static_cast<int>(std::lround(r1 * (cosF * sinT) + r2 * (-sinF)));
			_randomTargetOffset.Y = static_cast<int>(std::lround(r1 * (sinF * sinT) + r2 * cosF));
			_randomTargetOffset.Z = static_cast<int>(std::lround(r1 * (-cosT)));
			_randomTargetOffset.Z += SampleDualRangeInt(
				Data->TargetOffsetHMin, Data->TargetOffsetHMax,
				Data->TargetOffsetHMin2, Data->TargetOffsetHMax2, 0);
		}
	}
	else
	{
		_randomTargetOffset.X = SampleDualRangeInt(Data->TargetOffsetFMin, Data->TargetOffsetFMax, Data->TargetOffsetFMin2, Data->TargetOffsetFMax2, 0);
		_randomTargetOffset.Y = SampleDualRangeInt(Data->TargetOffsetLMin, Data->TargetOffsetLMax, Data->TargetOffsetLMin2, Data->TargetOffsetLMax2, 0);
		_randomTargetOffset.Z = SampleDualRangeInt(Data->TargetOffsetHMin, Data->TargetOffsetHMax, Data->TargetOffsetHMin2, Data->TargetOffsetHMax2, 0);
	}
}

void VectorEffect::ParseOriginOffset()
{
	CoordStruct offset{};
	if (Data->OriginOffsetFMin < Data->OriginOffsetFMax)
		offset.X = Random::RandomRanged(Data->OriginOffsetFMin, Data->OriginOffsetFMax);
	if (Data->OriginOffsetLMin < Data->OriginOffsetLMax)
		offset.Y = Random::RandomRanged(Data->OriginOffsetLMin, Data->OriginOffsetLMax);
	if (Data->OriginOffsetHMin < Data->OriginOffsetHMax)
		offset.Z = Random::RandomRanged(Data->OriginOffsetHMin, Data->OriginOffsetHMax);
	_randomOriginOffset = GetFLHAbsoluteCoords(CoordStruct::Empty, offset, DirStruct{});
}

void VectorEffect::ParseArcParams()
{
	_motion.arcRotation = Data->ArcRotation;
	if (Data->ArcRandomRotationMax > Data->ArcRandomRotationMin)
		_motion.arcRotation = Data->ArcRandomRotationMin + (Data->ArcRandomRotationMax - Data->ArcRandomRotationMin) * Random::RandomDouble();

	_motion.arcHeight = static_cast<double>(Data->ArcHeight);
	if (Data->ArcRandomHeightMax > Data->ArcRandomHeightMin)
		_motion.arcHeight = static_cast<double>(Random::RandomRanged(Data->ArcRandomHeightMin, Data->ArcRandomHeightMax));

	_motion.arcPeakPercent = Data->ArcPeakPercent / 100.0;
	if (Data->ArcPeakRandomPercentMax > Data->ArcPeakRandomPercentMin)
	{
		double rndPct = Data->ArcPeakRandomPercentMin
			+ (Data->ArcPeakRandomPercentMax - Data->ArcPeakRandomPercentMin) * Random::RandomDouble();
		_motion.arcPeakPercent = rndPct / 100.0;
	}
	if (_motion.arcPeakPercent <= 0.0 || _motion.arcPeakPercent >= 1.0)
		_motion.arcPeakPercent = 0.5;
}

void VectorEffect::ParseSpeed()
{
	_motion.speed = 0.0;
	if (Data->LinearSpeed >= 0)
	{
		_motion.speed = static_cast<double>(Data->LinearSpeed);
	}
	else if (pTechno)
	{
		TechnoTypeClass* pType = pTechno->GetTechnoType();
		_motion.speed = (GetLocoType(pTechno) == LocoType::Jumpjet) ? pType->JumpjetSpeed : pType->Speed;
	}
	else if (pBullet)
	{
		_motion.speed = pBullet->Speed;
	}
	if (Data->RandomSpeedMax > Data->RandomSpeedMin)
	{
		_motion.speed = static_cast<double>(Random::RandomRanged(Data->RandomSpeedMin, Data->RandomSpeedMax));
	}
}

void VectorEffect::InitOrigin()
{
	AttachEffectScript* ownerAE = ResolveOwnerAE();
	if (pBullet)
	{
		_pLauncher = pBullet->Owner;
		if (ownerAE && ownerAE->pSource)
			_pSource = ownerAE->pSource;
	}
	else if (pTechno)
	{
		_pLauncher = (ownerAE && ownerAE->pSource) ? static_cast<ObjectClass*>(ownerAE->pSource) : static_cast<ObjectClass*>(pTechno);
		if (ownerAE && ownerAE->pSource)
			_pSource = ownerAE->pSource;
	}

	CacheTargetNow();

	CoordStruct curPos = GetCurrentPos();
	_originPointValid = false;

	switch (Data->Origin)
	{
	case VectorData::VectorOrigin::Target:
		if (GetTargetPosFromChain(_lastPoint, true))
			_originPointValid = true;
		break;

	case VectorData::VectorOrigin::Launcher:
		if (_pLauncher && !IsDeadOrInvisible(_pLauncher))
		{
			_lastPoint = _pLauncher->GetCoords();
			_originPointValid = true;
		}
		else
		{
			_lastPoint = curPos;
			_originPointValid = true;
		}
		break;

	case VectorData::VectorOrigin::Source:
		if (_pSource && !IsDeadOrInvisible(_pSource))
		{
			_lastPoint = _pSource->GetCoords();
			_originPointValid = true;
		}
		else
		{
			_lastPoint = curPos;
			_originPointValid = true;
		}
		break;

	case VectorData::VectorOrigin::Self:
	default:
		_lastPoint = curPos;
		_originPointValid = true;
		if (pBullet)
			_fAxisDir = Facing(pBullet);
		else if (pTechno)
			_fAxisDir = GetUnitFacing(pTechno, Data->OriginIsOnTurret);
		_fAxisRad = _fAxisDir.GetRadian();
		break;
	}
}

void VectorEffect::LockFacing()
{
	bool hasExplicitNormal = !Data->NormalVector.IsEmpty();
	bool hasRandomNormal = Data->NormalRandomF.Y > Data->NormalRandomF.X
		|| Data->NormalRandomL.Y > Data->NormalRandomL.X
		|| Data->NormalRandomH.Y > Data->NormalRandomH.X;
	bool hasNormal = hasExplicitNormal || hasRandomNormal;

	if (hasNormal)
	{
		_motion.normalX = static_cast<double>(Data->NormalVector.X);
		_motion.normalY = static_cast<double>(Data->NormalVector.Y);
		_motion.normalZ = static_cast<double>(Data->NormalVector.Z);
		// 按规格表：随机分量叠加（+=）到 NormalVector
		if (Data->NormalRandomF.Y > Data->NormalRandomF.X)
			_motion.normalX += Random::RandomRanged(Data->NormalRandomF.X, Data->NormalRandomF.Y);
		if (Data->NormalRandomL.Y > Data->NormalRandomL.X)
			_motion.normalY += Random::RandomRanged(Data->NormalRandomL.X, Data->NormalRandomL.Y);
		if (Data->NormalRandomH.Y > Data->NormalRandomH.X)
			_motion.normalZ += Random::RandomRanged(Data->NormalRandomH.X, Data->NormalRandomH.Y);
		if (_motion.normalX == 0.0 && _motion.normalY == 0.0 && _motion.normalZ == 0.0)
			_motion.normalZ = 1.0;
	}
	else
	{
		_motion.normalX = 0.0;
		_motion.normalY = 0.0;
		_motion.normalZ = 1.0;
	}

	_motion.normalStepF = ResolveAngleStep(Data->NormalFAnglePerStep, Data->NormalFAngleRMin, Data->NormalFAngleRMax, Data->NormalFAngleRMin2, Data->NormalFAngleRMax2);
	_motion.normalStepL = ResolveAngleStep(Data->NormalLAnglePerStep, Data->NormalLAngleRMin, Data->NormalLAngleRMax, Data->NormalLAngleRMin2, Data->NormalLAngleRMax2);
	_motion.normalStepH = ResolveAngleStep(Data->NormalHAnglePerStep, Data->NormalHAngleRMin, Data->NormalHAngleRMax, Data->NormalHAngleRMin2, Data->NormalHAngleRMax2);
	_motion.lissajousStep = Data->Lissajous;
	_motion.normalWorldValid = false;
	_motion.normalLissajousF = 0.0;
	_motion.normalLissajousL = 0.0;
	_motion.normalLissajousH = 0.0;

	CoordStruct curPos = GetCurrentPos();
	if (Data->Origin != VectorData::VectorOrigin::Self)
	{
		if (TechnoClass* pOriginTechno = FindOriginTechno())
		{
			_fAxisDir = Data->IsOnOrigin
				? GetUnitFacing(pOriginTechno, Data->OriginIsOnTurret)
				: Point2Dir(pOriginTechno->GetCoords(), curPos);
		}
		else if (_originPointValid)
		{
			_fAxisDir = Point2Dir(_lastPoint, curPos);
		}
	}
	if (!hasNormal)
		_fAxisRad = _fAxisDir.GetRadian();

	if (!Data->OriginFLH.IsEmpty() && _originPointValid && Data->OriginUseVector.empty())
	{
		_lastPoint = ResolveOriginTilting(_lastPoint, curPos);
	}

	if ((!Data->TargetOffsetNormalOnOrigin || Data->OriginIsOnWorld || Data->TargetIsOnWorld) && _targetOffsetActive)
	{
		_randomTargetOffset = GetFLHAbsoluteCoords(CoordStruct::Empty, _randomTargetOffset, DirStruct{});
	}
}

void VectorEffect::InitOriginUseVector()
{
	_pOriginVector = nullptr;
	if (Data->OriginUseVector.empty() || !IsNotNone(Data->OriginUseVector))
		return;

	if (_useVectorDepth >= MaxUseVectorDepth)
	{
		Debug::Log("[Vector] Origin.UseVector='%s' exceeded max recursion depth (%d).\n",
			Data->OriginUseVector.c_str(), MaxUseVectorDepth);
		return;
	}
	for (Component* anc = this; anc; anc = anc->GetParent())
	{
		if (auto* ancVec = dynamic_cast<VectorEffect*>(anc))
		{
			if (!ancVec->_sectionName.empty() && ancVec->_sectionName == Data->OriginUseVector)
			{
				Debug::Log("[Vector] Origin.UseVector cycle detected at section '%s'.\n",
					Data->OriginUseVector.c_str());
				return;
			}
		}
	}

	INIBufferReader* secReader = INI::GetSection(INI::Rules, Data->OriginUseVector.c_str());
	if (!secReader)
		return;

	VectorData childData{};
	childData.Read(secReader, "Vector.");
	if (!childData.Enable)
	{
		Debug::Log("[Vector] Origin.UseVector section '%s' has no active Vector configuration.\n",
			Data->OriginUseVector.c_str());
		return;
	}

	int childDur = -1;
	bool hasExplicitDur = secReader->TryGet("Duration", childDur);
	bool childHold = secReader->Get("HoldDuration", !hasExplicitDur || childDur == -1);
	int resolvedDur = hasExplicitDur ? (childHold ? -1 : childDur) : GetEffectiveDurationFrames();

	Component* created = AddComponent(VectorEffect::ScriptName);
	VectorEffect* child = dynamic_cast<VectorEffect*>(created);
	if (!child)
		return;

	_virtualCenterPos = GetCurrentPos();
	child->_isVirtualCenter = true;
	child->_useVectorDepth = _useVectorDepth + 1;
	child->_overrideDuration = resolvedDur;
	child->_sectionName = Data->OriginUseVector;
	child->_virtualHostPos = _virtualCenterPos;
	child->_ae = ResolveOwnerAE();
	child->AEData.Vector = childData;
	child->EnsureAwaked();
	child->Activate();
	child->Start();

	// 若子运动为非 Self 的 MoveTo 模式，虚拟圆心起点对齐子 Vector 的初始解算原点（支持跟随移动宿主抬升/平移）
	if (!childData.Freeze && !childData.IsCircleMode() && childData.IsMoveToMode()
		&& childData.Origin != VectorData::VectorOrigin::Self && child->_originPointValid)
	{
		_virtualCenterPos = child->_lastPoint + child->_randomOriginOffset;
		child->_virtualHostPos = _virtualCenterPos;
		child->_firstFramePos = _virtualCenterPos;
	}

	_pOriginVector = child;
	// 外层若在 Origin.UseVector 之上还配了 OriginNoUpdate=yes + OriginFLH，需在虚拟圆心外延迟冻结偏移
	if (!Data->OriginFLH.IsEmpty() && Data->OriginNoUpdate)
		_originPointValid = false;
}

void VectorEffect::OnStart()
{
	if (!_isVirtualCenter && pTechno && pTechno->WhatAmI() == AbstractType::Building)
	{
		Deactivate();
		return;
	}

	if (_sectionName.empty())
	{
		if (AttachEffectScript* ownerAE = ResolveOwnerAE())
			_sectionName = ownerAE->AEData.Name;
	}

	ParseCommon();
	InitOrigin();
	ParseTargetOffset();
	ParseOriginOffset();
	ParseArcParams();
	ParseSpeed();
	LockFacing();
	InitOriginUseVector();

	// OriginNoUpdate=yes：在 Vector AE 生效瞬间一并定格目标点快照，确保 DisabledFrames 期间宿主被挪移/旋转后仍精确返回生效瞬间的记录点
	if (Data->OriginNoUpdate && _originPointValid && Data->OriginUseVector.empty())
	{
		_lockedTargetValid = false;
		ResolveTargetPoint(_lastPoint, _fAxisDir, GetCurrentPos());
	}
}

// ============================================================================
// 主执行入口
// ============================================================================

VectorResult VectorEffect::StepVirtualCenter(const CoordStruct& virtualPos)
{
	_virtualHostPos = virtualPos;
	_totalActiveFrames++;
	return GetVectorResult();
}

VectorResult VectorEffect::GetVectorResult()
{
	VectorResult result = ComputeVectorResult();
	ApplySetToGroundHeight(result);
	return result;
}

void VectorEffect::ApplySetToGroundHeight(VectorResult& result)
{
	if (!Data->SetToGroundHeight || !result.Active)
		return;

	CoordStruct currentPos = GetCurrentPos();
	CoordStruct predicted = currentPos + result.MoveDisp;
	int floorHeight = MapClass::Instance->GetCellFloorHeight(predicted);
	if (!_isVirtualCenter && pObject && pObject->OnBridge)
	{
		if (CellClass* pCell = MapClass::Instance->TryGetCellAt(predicted))
		{
			if (pCell->ContainsBridge())
				floorHeight = pCell->GetCoordsWithBridge().Z;
		}
	}

	if (predicted.Z >= floorHeight)
		return;

	// 纯位移钳位（不在此越权调用 SetLocation，统一交给 BulletStatus / TechnoStatus 一次落位）
	predicted.Z = floorHeight;
	result.MoveDisp = predicted - currentPos;
}

VectorResult VectorEffect::ComputeVectorResult()
{
	VectorResult result{};

	if (!_started)
		return result;

	// DisabledFrames：不产生位移，不强制锁位（Force=false），允许引擎/其他 AE 正常移动，不计入运动帧数；
	// 抛射体宿主在此期间仍视为挂有活跃 Vector（Active=true, Force=false），避免因无目标安全高度/返回近炸而中途自爆
	if (_disabledElapsed < Data->DisabledFrames)
	{
		_disabledElapsed++;
		if (pBullet && !_isVirtualCenter)
		{
			result.Active = true;
			result.SubjectToCliffs = Data->SubjectToCliffs;
		}
		return result;
	}

	// 进入正式运动期：首个运动帧仅记录当前运动起点（供弧线/影子从挪移后的当前位置起飞），绝不覆盖 OnStart 已记录的 Origin 快照
	CoordStruct currentPos = GetCurrentPos();
	if (!_firstMoveInitialized)
	{
		_firstMoveInitialized = true;
		_firstFramePos = currentPos;
		_motion.shadowX = static_cast<double>(currentPos.X);
		_motion.shadowY = static_cast<double>(currentPos.Y);
		_motion.shadowZ = static_cast<double>(currentPos.Z);
		_motion.shadowTraveled = 0.0;
		_motion.prevCurvePos = currentPos;
		_motion.prevCurvePosValid = true;

		_motion.circleSpeed = static_cast<double>(Data->CircleSpeed);
		if (_motion.circleSpeed == 0.0)
		{
			if (pBullet)
				_motion.circleSpeed = pBullet->Speed;
			else if (pTechno)
				_motion.circleSpeed = pTechno->GetTechnoType()->Speed;
		}
		_motion.circleAngle = SampleDualRangeDouble(
			Data->CircleRandomAngleMin, Data->CircleRandomAngleMax,
			Data->CircleRandomAngleMin2, Data->CircleRandomAngleMax2,
			Data->CircleAnglePerStep);
		_motion.circleRadius = static_cast<double>(Data->CircleRadius);
		if (Data->CircleRandomRadiusMax > Data->CircleRandomRadiusMin)
			_motion.circleRadius = static_cast<double>(Random::RandomRanged(Data->CircleRandomRadiusMin, Data->CircleRandomRadiusMax));
	}

	// 激活期通用标志（含 TimeStep 跳帧期间保持 Active=true，防止 TechnoStatus 误判 Vector 结束）
	result.Active = true;
	result.SubjectToCliffs = Data->SubjectToCliffs;
	result.Force = Data->Force;
	result.AllowFallingDestroy = Data->AllowFallingDestroy;
	result.FallingDestroyHeight = Data->FallingDestroyHeight;
	result.AllowRotateUnit = Data->SyncFacing || Data->SyncFacing3D;
	result.SyncFacing3D = Data->SyncFacing3D;

	if (Data->RemoveOnUnderground)
	{
		int floorHeight = MapClass::Instance->GetCellFloorHeight(currentPos);
		if (currentPos.Z < floorHeight - Data->RemoveOnUndergroundTolerance)
		{
			result.Active = false;
			result.Force = false;
			Deactivate();
			return result;
		}
	}

	CacheTargetNow();

	// ========================================================================
	// 模式 0：Freeze（最高优先级）
	// ========================================================================
	if (Data->Freeze)
	{
		result.Freeze = true;
		result.Force = true;
		result.FrozenPos = _firstFramePos;
		result.MoveDisp = result.FrozenPos - currentPos;
		AdvanceFrame();
		return result;
	}

	// ========================================================================
	// TimeStep 闸门（跳帧期间 _elapsedFrames 按规格表持续递增，result.Active 保持 true）
	// ========================================================================
	if (!ShouldMoveThisFrame())
	{
		AdvanceFrame();
		return result;
	}
	_movementFrames++;
	_motion.normalRotF += _motion.lissajousStep;

	bool hasNormal = !Data->NormalVector.IsEmpty()
		|| Data->NormalRandomF.Y > Data->NormalRandomF.X
		|| Data->NormalRandomL.Y > Data->NormalRandomL.X
		|| Data->NormalRandomH.Y > Data->NormalRandomH.X;

	CoordStruct startPoint = ResolveOriginPoint(currentPos);

	double effectiveFacing = _fAxisRad;
	double effectiveTilt = 0.0;
	DirStruct fAxisDir = UpdateFAxis(currentPos, startPoint, hasNormal, effectiveFacing);

	// ========================================================================
	// 模式 1：Circle（圆周运动，圆心可由 Origin 或 Origin.UseVector 驱动）
	// ========================================================================
	if (Data->IsCircleMode())
	{
		// 圆面法线三轴矩阵仅由 Circle 模式消费，与其他运动模式解耦
		UpdateNormalField(hasNormal, effectiveFacing, effectiveTilt);

		CoordStruct circleCenter = startPoint;
		if (_hasDynamicOriginZDelta)
			circleCenter.Z += _dynamicOriginZDelta;
		else if (_circleBaseHeightValid)
			circleCenter.Z = _circleBaseHeight;

		CoordStruct centerDelta{};
		bool useCenterTracking = false;
		if (_prevCenterValid)
		{
			centerDelta = circleCenter - _prevCenter;
			if (Data->Lissajous <= 0.0)
				useCenterTracking = true;
		}
		_prevCenter = circleCenter;
		_prevCenterValid = true;

		circleCenter += _randomOriginOffset;

		// CircleDynamic 进入帧采样（圆高在首帧立即生效，使用真实 Position.Z，含桥高与 Jumpjet 高度）
		if (Data->CircleDynamic && !_circleDynamicSampled)
		{
			_circleDynamicSampled = true;
			if (Data->CircleHeightDynamic)
			{
				if (!Data->OriginFLH.IsEmpty() || _pOriginVector != nullptr)
				{
					bool originAlive = (Data->Origin == VectorData::VectorOrigin::Self)
						|| (_pOriginVector != nullptr && _pOriginVector->IsActive())
						|| (FindOriginTechno() != nullptr);
					if (!Data->OriginNoUpdate && originAlive)
					{
						_hasDynamicOriginZDelta = true;
						_dynamicOriginZDelta = currentPos.Z - (circleCenter.Z - _randomOriginOffset.Z);
					}
					else
					{
						_lastPoint.Z += currentPos.Z - (circleCenter.Z - _randomOriginOffset.Z);
					}
					circleCenter.Z = currentPos.Z;
					_prevCenter.Z = circleCenter.Z - _randomOriginOffset.Z;
				}
				else
				{
					_circleBaseHeight = currentPos.Z;
					_circleBaseHeightValid = true;
					circleCenter.Z = _circleBaseHeight + _randomOriginOffset.Z;
					_prevCenter.Z = _circleBaseHeight;
				}
			}
		}

		if (!_circlePosValid)
		{
			_circlePos = currentPos;
			_circlePosValid = true;
		}
		CoordStruct trackPos = _circlePos;
		if (useCenterTracking)
			trackPos += centerDelta;

		double dx = static_cast<double>(trackPos.X - circleCenter.X);
		double dy = static_cast<double>(trackPos.Y - circleCenter.Y);
		double dz = static_cast<double>(trackPos.Z - circleCenter.Z);

		bool useTiltPlane = hasNormal || effectiveTilt != 0.0;
		double cosF = 1.0, sinF = 0.0, cosT = 1.0, sinT = 0.0;
		double dL = 0.0, dH = 0.0, currentDist = 0.0;
		if (useTiltPlane)
		{
			cosF = std::cos(effectiveFacing);
			sinF = std::sin(effectiveFacing);
			cosT = std::cos(effectiveTilt);
			sinT = std::sin(effectiveTilt);
			dL = dx * (-sinF) + dy * cosF;
			dH = dx * (-cosF * sinT) + dy * (-sinF * sinT) + dz * cosT;
			currentDist = std::sqrt(dL * dL + dH * dH);
		}
		else
		{
			currentDist = std::sqrt(dx * dx + dy * dy);
		}

		if (Data->CircleDynamic && Data->CircleRadiusDynamic && _movementFrames == 1)
		{
			double dynRadius = std::sqrt(dx * dx + dy * dy);
			if (dynRadius < 1.0)
				dynRadius = Data->CircleRadius > 0 ? static_cast<double>(Data->CircleRadius) : 648.0;
			_motion.circleRadius = dynRadius;
		}
		else if (_movementFrames == 1 && _motion.circleRadius <= 0.0)
		{
			_motion.circleRadius = currentDist >= 1.0 ? currentDist : 1.0;
		}

		if (currentDist < 1.0)
			currentDist = 1.0;

		_motion.circleRadius += Data->CircleRadiusGrow;
		double targetRadius = _motion.circleRadius;
		if (Data->CircleMaxRadius > 0 && targetRadius > Data->CircleMaxRadius)
			targetRadius = static_cast<double>(Data->CircleMaxRadius);
		if (Data->CircleMinRadius > 0 && targetRadius < Data->CircleMinRadius)
			targetRadius = static_cast<double>(Data->CircleMinRadius);

		// 线速度加速度：CircleSpeedAcceleration 为 0 时按规格表复用通用 Acceleration
		int speedAcc = Data->CircleSpeedAcceleration != 0 ? Data->CircleSpeedAcceleration : Data->Acceleration;
		_motion.circleSpeed += speedAcc;
		if (Data->CircleMaxSpeed != 0 && _motion.circleSpeed > Data->CircleMaxSpeed)
			_motion.circleSpeed = static_cast<double>(Data->CircleMaxSpeed);
		if (Data->CircleMinSpeed != 0 && _motion.circleSpeed < Data->CircleMinSpeed)
			_motion.circleSpeed = static_cast<double>(Data->CircleMinSpeed);

		_motion.circleAngle += Data->CircleAngleAcceleration;
		if (Data->CircleMaxAngle != 0.0 && _motion.circleAngle > Data->CircleMaxAngle)
			_motion.circleAngle = Data->CircleMaxAngle;
		if (Data->CircleMinAngle != 0.0 && _motion.circleAngle < Data->CircleMinAngle)
			_motion.circleAngle = Data->CircleMinAngle;

		double safeRadius = targetRadius >= 1.0 ? targetRadius : 1.0;
		double angleStep = _motion.circleAngle;
		if (angleStep == 0.0 && _motion.circleSpeed != 0.0)
			angleStep = Math::rad2deg(_motion.circleSpeed / safeRadius);

		double rad = Math::deg2rad(angleStep + _motion.normalRotF);
		double cosA = std::cos(rad), sinA = std::sin(rad);

		CoordStruct desiredPos{};
		if (useTiltPlane)
		{
			double ndL = 0.0, ndH = 0.0;
			if (std::fabs(dL) < 1e-3 && std::fabs(dH) < 1e-3)
			{
				ndL = targetRadius;
			}
			else
			{
				ndL = dL / currentDist * targetRadius;
				ndH = dH / currentDist * targetRadius;
			}
			double rL = ndL * cosA - ndH * sinA;
			double rH = ndL * sinA + ndH * cosA;
			desiredPos.X = circleCenter.X + static_cast<int>(std::lround(rL * (-sinF) + rH * (-cosF * sinT)));
			desiredPos.Y = circleCenter.Y + static_cast<int>(std::lround(rL * cosF + rH * (-sinF * sinT)));
			desiredPos.Z = circleCenter.Z + static_cast<int>(std::lround(rH * cosT));
		}
		else
		{
			double ndx = 0.0, ndy = 0.0;
			if (dx == 0.0 && dy == 0.0)
			{
				ndx = targetRadius;
			}
			else
			{
				ndx = dx / currentDist * targetRadius;
				ndy = dy / currentDist * targetRadius;
			}
			double rx = ndx * cosA - ndy * sinA;
			double ry = ndx * sinA + ndy * cosA;
			desiredPos.X = circleCenter.X + static_cast<int>(std::lround(rx));
			desiredPos.Y = circleCenter.Y + static_cast<int>(std::lround(ry));
			desiredPos.Z = (Data->OriginFLH.IsEmpty() && !_circleBaseHeightValid && !_pOriginVector && _randomOriginOffset.Z == 0)
				? (Data->Force ? currentPos.Z : _circlePos.Z)
				: circleCenter.Z;
		}

		// Force=yes：自愈式绝对圆周差值；Force=no：纯圆弧步长增量（可叠加在原弹道或地面碰撞移动上）
		result.MoveDisp = Data->Force ? (desiredPos - currentPos) : (desiredPos - _circlePos);
		_circlePos = desiredPos;

		if (Data->CircleEndOnMaxRadius && Data->CircleMaxRadius > 0 && _motion.circleRadius >= Data->CircleMaxRadius)
			Deactivate();
		if (Data->CircleEndOnMinRadius && Data->CircleMinRadius > 0 && _motion.circleRadius <= Data->CircleMinRadius)
			Deactivate();

		AdvanceFrame();
		return result;
	}

	// ========================================================================
	// 模式 2：MoveTo（纯 FLH 位移 + GrowRate，与通用 FrameAxesResolver 连线系一致）
	// ========================================================================
	if (Data->IsMoveToMode())
	{
		DirStruct moveDir = fAxisDir;
		double tiltAngle = 0.0;
		bool hasTilt = false;

		// 通用连线系（Origin != Self 且 OriginIsOnVectorOrigin=no 且非世界坐标）：
		// F 轴统一为 startPoint → currentPos，CoordinateTilt=yes 时计入三维连线高低仰角
		if (!Data->OriginIsOnWorld && Data->Origin != VectorData::VectorOrigin::Self && !Data->IsOnOrigin)
		{
			double tdx = static_cast<double>(currentPos.X - startPoint.X);
			double tdy = static_cast<double>(currentPos.Y - startPoint.Y);
			double tdz = static_cast<double>(currentPos.Z - startPoint.Z);
			double tLenXY = std::sqrt(tdx * tdx + tdy * tdy);
			if (tLenXY > 1e-6 && Data->CoordinateTilt)
			{
				tiltAngle = std::atan2(tdz, tLenXY);
				hasTilt = true;
			}
		}

		if (Data->AnglePerStep != 0.0)
		{
			if (_movementFrames == 1)
				_motion.angle = 0.0;
			_motion.angle += Data->AnglePerStep;
			moveDir.SetRadian(moveDir.GetRadian() + Math::deg2rad(_motion.angle));
		}

		int growSteps = _movementFrames - 1;
		CoordStruct grow{
			Data->GrowRate.X * growSteps,
			Data->GrowRate.Y * growSteps,
			Data->GrowRate.Z * growSteps
		};
		CoordStruct moveFlh = Data->MoveTo + grow;

		// 统一走 ResolveTilting（含引擎 Y 镜像修正；世界直摆时忽略角度）
		PoseParams pose;
		pose.worldDirect = Data->OriginIsOnWorld;
		pose.facing = moveDir;
		pose.tilt = hasTilt ? tiltAngle : 0.0;
		result.MoveDisp = ResolveTilting(CoordStruct::Empty, moveFlh, pose);

		// 作为虚拟圆心且参考移动实体（Origin!=Self, OriginNoUpdate=no）时，叠加基准点移动增量
		if (_isVirtualCenter && Data->Origin != VectorData::VectorOrigin::Self)
		{
			CoordStruct anchorBase = startPoint + _randomOriginOffset;
			if (_prevMoveToOriginValid && !Data->OriginNoUpdate)
				result.MoveDisp += (anchorBase - _prevMoveToOrigin);
			_prevMoveToOrigin = anchorBase;
			_prevMoveToOriginValid = true;
		}

		AdvanceFrame();
		return result;
	}

	// ========================================================================
	// TargetFinder：解析 Speed / ReachTarget 目标点
	// ========================================================================
	CoordStruct targetPoint = ResolveTargetPoint(startPoint, fAxisDir, currentPos);

	CoordStruct dirVec = targetPoint - currentPos;
	double dirLen = std::sqrt(
		static_cast<double>(dirVec.X) * dirVec.X
		+ static_cast<double>(dirVec.Y) * dirVec.Y
		+ static_cast<double>(dirVec.Z) * dirVec.Z);

	if (!_isVirtualCenter && pTechno)
	{
		if (auto* rLoco = dynamic_cast<RocketLocomotionClass*>(
			abstract_cast<FootClass*, true>(pTechno)->Locomotor.get()))
		{
			double lenXY = std::sqrt(static_cast<double>(dirVec.X) * dirVec.X + static_cast<double>(dirVec.Y) * dirVec.Y);
			rLoco->CurrentPitch = static_cast<float>(std::atan2(static_cast<double>(dirVec.Z), lenXY));
		}
	}

	// ========================================================================
	// 模式 3：ReachTarget（剩余步数强制到达）
	// ========================================================================
	int rawDurFrames = GetEffectiveDurationFrames();
	if (Data->ReachTarget && rawDurFrames > 0)
	{
		int effectiveSteps = (rawDurFrames - Data->DisabledFrames) / _effectiveTimeStep;
		if (effectiveSteps < 1)
			effectiveSteps = 1;
		int remainingFrames = effectiveSteps - _movementFrames + 1;

		if (dirLen <= 1e-6)
			result.ZeroVelocity = true;

		if (Data->ReachTargetEarlyEnd > 0 && Data->ReachTargetEarlyEnd < effectiveSteps
			&& remainingFrames <= Data->ReachTargetEarlyEnd)
		{
			Deactivate();
			AdvanceFrame();
			return result;
		}

		if (remainingFrames <= 1)
		{
			if (Data->Force)
			{
				result.MoveDisp = targetPoint - currentPos;
				result.ZeroVelocity = true;
			}
			Deactivate();
			AdvanceFrame();
			return result;
		}

		if (dirLen > 1e-6)
		{
			double preDist = std::sqrt(
				(static_cast<double>(targetPoint.X) - _motion.shadowX) * (static_cast<double>(targetPoint.X) - _motion.shadowX)
				+ (static_cast<double>(targetPoint.Y) - _motion.shadowY) * (static_cast<double>(targetPoint.Y) - _motion.shadowY)
				+ (static_cast<double>(targetPoint.Z) - _motion.shadowZ) * (static_cast<double>(targetPoint.Z) - _motion.shadowZ));
			double step = preDist / (remainingFrames > 1 ? (remainingFrames - 1) : 1);
			double t = 0.0;
			AdvanceShadowToward(_motion, targetPoint, step, t);
			double arcOffset = (_motion.arcHeight != 0.0)
				? CalcArcOffsetAt(_motion.arcHeight, _motion.arcPeakPercent, t)
				: 0.0;
			result.MoveDisp = ComputeShadowCurveDisp(currentPos, targetPoint - _firstFramePos, arcOffset);
		}

		AdvanceFrame();
		return result;
	}

	// ========================================================================
	// 模式 4：Speed（直线/弧线追踪 + 加速度 + 越过目标锁定方向续飞）
	// ========================================================================
	if (Data->IsSpeedMode())
	{
		if (_movementFrames > 1 && Data->Acceleration != 0)
			_motion.speed += Data->Acceleration;
		if (Data->MinSpeed >= 0 && _motion.speed < Data->MinSpeed)
			_motion.speed = static_cast<double>(Data->MinSpeed);
		if (Data->MaxSpeed >= 0 && _motion.speed > Data->MaxSpeed)
			_motion.speed = static_cast<double>(Data->MaxSpeed);

		double speed = _motion.speed;

		if (!Data->SpeedEndOnReach)
		{
			// SpeedEndOnReach=no：抵达/越过目标瞬间锁定飞行方向向量，沿该方向继续直飞，不回头、不抽搐
			if (!_overshootLocked)
			{
				if (dirLen > 1e-6)
				{
					_overshootDirX = dirVec.X / dirLen;
					_overshootDirY = dirVec.Y / dirLen;
					_overshootDirZ = dirVec.Z / dirLen;
				}
				else if (_overshootDirX == 0.0 && _overshootDirY == 0.0 && _overshootDirZ == 0.0)
				{
					CoordStruct fwd = GetFLHAbsoluteOffset(CoordStruct{ 1000, 0, 0 }, fAxisDir);
					double fLen = std::sqrt(static_cast<double>(fwd.X) * fwd.X + static_cast<double>(fwd.Y) * fwd.Y);
					_overshootDirX = fLen > 1e-6 ? (fwd.X / fLen) : 1.0;
					_overshootDirY = fLen > 1e-6 ? (fwd.Y / fLen) : 0.0;
					_overshootDirZ = 0.0;
				}
				if (dirLen <= speed)
					_overshootLocked = true;
			}
			_motion.shadowX += _overshootDirX * speed;
			_motion.shadowY += _overshootDirY * speed;
			_motion.shadowZ += _overshootDirZ * speed;
			result.MoveDisp = ComputeShadowCurveDisp(currentPos, CoordStruct::Empty, 0.0);
			AdvanceFrame();
			return result;
		}

		// SpeedEndOnReach=yes：抵达目标点（真实距离或弧影子距离 <= speed）即精确落位并结束 Vector
		double sdx = static_cast<double>(targetPoint.X) - _motion.shadowX;
		double sdy = static_cast<double>(targetPoint.Y) - _motion.shadowY;
		double sdz = static_cast<double>(targetPoint.Z) - _motion.shadowZ;
		double shadowDist = std::sqrt(sdx * sdx + sdy * sdy + sdz * sdz);

		if (dirLen <= speed || shadowDist <= speed)
		{
			result.MoveDisp = targetPoint - currentPos;
			result.ZeroVelocity = true;
			Deactivate();
			AdvanceFrame();
			return result;
		}

		if (shadowDist > 1e-6)
		{
			double t = 0.0;
			AdvanceShadowToward(_motion, targetPoint, speed, t);
			double arcOffset = (_motion.arcHeight != 0.0)
				? CalcArcOffsetAt(_motion.arcHeight, _motion.arcPeakPercent, t)
				: 0.0;
			result.MoveDisp = ComputeShadowCurveDisp(currentPos, targetPoint - _firstFramePos, arcOffset);
		}

		AdvanceFrame();
		return result;
	}

	AdvanceFrame();
	return result;
}
