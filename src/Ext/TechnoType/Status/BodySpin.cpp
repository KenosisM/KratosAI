#include "../TechnoStatus.h"

#include <cmath>

#include <BuildingClass.h>
#include <BuildingTypeClass.h>
#include <FlyLocomotionClass.h>
#include <JumpjetLocomotionClass.h>
#include <RocketLocomotionClass.h>

#include <Ext/Helper/Scripts.h>
#include <Ext/EffectType/Effect/BodySpinData.h>

namespace VxlAttitudeMath
{
	constexpr float Pi = 3.14159265358979323846f;
	constexpr float TwoPi = 6.28318530717958647692f;
	constexpr float DegToRad = 0.01745329251994329577f;

	inline float ContinuousDirRad(const DirStruct& d)
	{
		const int raw = static_cast<int>(d.Raw);
		return static_cast<float>((raw - 16384) * (-6.28318530717958647692 / 65536.0));
	}

	inline float QuantizedDir32Rad(const DirStruct& d)
	{
		const int dir32 = (((static_cast<int>(d.Raw) >> 10) + 1) >> 1) & 0x1F;
		return static_cast<float>((dir32 - 8) * (-6.28318530717958647692 / 32.0));
	}

	inline DirStruct RadToDir(double rad)
	{
		while (rad > 3.14159265358979323846) rad -= 6.28318530717958647692;
		while (rad <= -3.14159265358979323846) rad += 6.28318530717958647692;
		int raw = static_cast<int>(std::lround(16384.0 - rad * (65536.0 / 6.28318530717958647692))) & 0xFFFF;
		return DirStruct(raw);
	}

	inline float WrapRad(float r)
	{
		while (r > Pi) r -= TwoPi;
		while (r <= -Pi) r += TwoPi;
		return r;
	}

	inline double WrapDeg(double d)
	{
		while (d >= 180.0) d -= 360.0;
		while (d < -180.0) d += 360.0;
		return d;
	}

	inline TechnoStatus::VxlAttitudeQuat NormalizeQuat(const TechnoStatus::VxlAttitudeQuat& q)
	{
		float n2 = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
		if (n2 < 1e-12f)
			return TechnoStatus::VxlAttitudeQuat{};
		float inv = 1.0f / std::sqrt(n2);
		TechnoStatus::VxlAttitudeQuat out{ q.w * inv, q.x * inv, q.y * inv, q.z * inv };
		if (out.w < 0.0f)
		{
			out.w = -out.w;
			out.x = -out.x;
			out.y = -out.y;
			out.z = -out.z;
		}
		return out;
	}

	inline TechnoStatus::VxlAttitudeQuat MulQuat(
		const TechnoStatus::VxlAttitudeQuat& a,
		const TechnoStatus::VxlAttitudeQuat& b)
	{
		return NormalizeQuat(TechnoStatus::VxlAttitudeQuat{
			a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
			a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
			a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
			a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w
		});
	}

	inline TechnoStatus::VxlAttitudeQuat AxisAngleQuat(float ax, float ay, float az, float rad)
	{
		const float half = rad * 0.5f;
		const float s = std::sin(half);
		const float c = std::cos(half);
		return NormalizeQuat(TechnoStatus::VxlAttitudeQuat{ c, ax * s, ay * s, az * s });
	}

	// Render Space FLH 局部旋转：+H = RotateZ(+radH), +L(抬头) = RotateY(-radL), +F(右倾) = RotateX(+radF)
	inline TechnoStatus::VxlAttitudeQuat FromFLHDegrees(double degF, double degL, double degH)
	{
		const float rF = static_cast<float>(degF) * DegToRad;
		const float rL = static_cast<float>(degL) * DegToRad;
		const float rH = static_cast<float>(degH) * DegToRad;
		const auto qz = AxisAngleQuat(0.0f, 0.0f, 1.0f, rH);
		const auto qy = AxisAngleQuat(0.0f, 1.0f, 0.0f, -rL);
		const auto qx = AxisAngleQuat(1.0f, 0.0f, 0.0f, rF);
		return MulQuat(MulQuat(qz, qy), qx);
	}

	inline bool IsNonTrivialQuat(const TechnoStatus::VxlAttitudeQuat& q)
	{
		return (q.x * q.x + q.y * q.y + q.z * q.z) > 1e-6f;
	}

	// Shepperd 法从正交标架列向量 [F, L, H] 提取单位四元数（180° 倒飞无奇点）
	inline TechnoStatus::VxlAttitudeQuat FromBasis(
		const Vector3D<float>& F,
		const Vector3D<float>& L,
		const Vector3D<float>& H)
	{
		const float m00 = F.X, m01 = L.X, m02 = H.X;
		const float m10 = F.Y, m11 = L.Y, m12 = H.Y;
		const float m20 = F.Z, m21 = L.Z, m22 = H.Z;
		const float tr = m00 + m11 + m22;
		TechnoStatus::VxlAttitudeQuat q{};
		if (tr > 0.0f)
		{
			const float s = std::sqrt(tr + 1.0f) * 2.0f;
			q.w = 0.25f * s;
			q.x = (m21 - m12) / s;
			q.y = (m02 - m20) / s;
			q.z = (m10 - m01) / s;
		}
		else if (m00 > m11 && m00 > m22)
		{
			const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
			q.w = (m21 - m12) / s;
			q.x = 0.25f * s;
			q.y = (m01 + m10) / s;
			q.z = (m02 + m20) / s;
		}
		else if (m11 > m22)
		{
			const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
			q.w = (m02 - m20) / s;
			q.x = (m01 + m10) / s;
			q.y = 0.25f * s;
			q.z = (m12 + m21) / s;
		}
		else
		{
			const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
			q.w = (m10 - m01) / s;
			q.x = (m02 + m20) / s;
			q.y = (m12 + m21) / s;
			q.z = 0.25f * s;
		}
		return NormalizeQuat(q);
	}

	inline Matrix3D QuatToMatrix3D(const TechnoStatus::VxlAttitudeQuat& rawQ)
	{
		const auto q = NormalizeQuat(rawQ);
		const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
		const float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
		const float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
		return Matrix3D(
			1.0f - 2.0f * (yy + zz), 2.0f * (xy - wz),        2.0f * (xz + wy),        0.0f,
			2.0f * (xy + wz),        1.0f - 2.0f * (xx + zz), 2.0f * (yz - wx),        0.0f,
			2.0f * (xz - wy),        2.0f * (yz + wx),        1.0f - 2.0f * (xx + yy), 0.0f
		);
	}

	// 四元数测地线平滑衰减回正（15% 指数阻尼 + ~2.6°/帧保底角速度，180° 倒扣回正同样无万向锁）
	inline void DecayQuatTowardIdentity(TechnoStatus::VxlAttitudeQuat& q, bool& hasOffset)
	{
		q = NormalizeQuat(q);
		const float sinHalf = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
		if (sinHalf < 0.002f)
		{
			q = {};
			hasOffset = false;
			return;
		}
		const float angle = 2.0f * std::atan2(sinHalf, q.w);
		const float newAngle = angle * 0.85f - 0.045f;
		if (newAngle <= 0.0035f)
		{
			q = {};
			hasOffset = false;
			return;
		}
		const float inv = 1.0f / sinHalf;
		q = AxisAngleQuat(q.x * inv, q.y * inv, q.z * inv, newAngle);
		hasOffset = true;
	}

	inline double StepAxisDeg(double& accumDeg, int& sweepTime, bool& sweepFlip, double speedDeg, int axisPeriod, int globalPeriod)
	{
		if (speedDeg == 0.0)
			return accumDeg;

		int effPeriod = axisPeriod;
		if (effPeriod == 0 && globalPeriod > 0)
			effPeriod = globalPeriod;
		else if (effPeriod < 0)
			effPeriod = 0;

		if (effPeriod <= 0)
		{
			accumDeg = WrapDeg(accumDeg + speedDeg);
		}
		else
		{
			if (sweepTime > effPeriod) sweepTime = effPeriod;
			if (sweepTime < -effPeriod) sweepTime = -effPeriod;
			const double ratio = static_cast<double>(sweepTime) / static_cast<double>(effPeriod);
			accumDeg = WrapDeg(accumDeg + speedDeg * ratio);
			if (sweepFlip)
			{
				if (++sweepTime >= effPeriod)
					sweepFlip = false;
			}
			else
			{
				if (--sweepTime <= -effPeriod)
					sweepFlip = true;
			}
		}
		return accumDeg;
	}
}

bool TechnoStatus::IsBodyVoxel()
{
	if (!pTechno || IsBuilding() || IsInfantry())
		return false;
	TechnoTypeClass* pType = pTechno->GetTechnoType();
	return pType && pType->Voxel && pType->MainVoxel.VXL != nullptr;
}

bool TechnoStatus::IsTurretVoxel()
{
	if (!pTechno || IsInfantry())
		return false;
	if (IsBuilding())
	{
		const auto* pBld = abstract_cast<const BuildingClass*>(pTechno);
		return pBld && pBld->Type && (pBld->Type->TurretAnimIsVoxel || pBld->Type->BarrelAnimIsVoxel);
	}
	TechnoTypeClass* pType = pTechno->GetTechnoType();
	return pType && pType->Voxel;
}

TechnoStatus::VxlAttitudeQuat TechnoStatus::QuatFromFLHDegrees(double degF, double degL, double degH)
{
	return VxlAttitudeMath::FromFLHDegrees(degF, degL, degH);
}

bool TechnoStatus::IsNonTrivialAttitudeQuat(const VxlAttitudeQuat& q)
{
	return VxlAttitudeMath::IsNonTrivialQuat(q);
}

void TechnoStatus::DecayAttitudeQuat(VxlAttitudeQuat& q, bool& hasOffset)
{
	VxlAttitudeMath::DecayQuatTowardIdentity(q, hasOffset);
}

double TechnoStatus::StepSpinAxisDeg(double& accumDeg, int& sweepTime, bool& sweepFlip, double speedDeg, int axisPeriod, int globalPeriod)
{
	return VxlAttitudeMath::StepAxisDeg(accumDeg, sweepTime, sweepFlip, speedDeg, axisPeriod, globalPeriod);
}

void TechnoStatus::RefreshCompositeBody3DQuat()
{
	if (_bodySpinFrozen)
	{
		_body3DQuat = _bodySpinFrozenQuat;
		_body3DHasOffset = VxlAttitudeMath::IsNonTrivialQuat(_body3DQuat);
		return;
	}
	_body3DQuat = VxlAttitudeMath::MulQuat(_sync3DRelQuat, _bodySpinRelQuat);
	_body3DHasOffset = _sync3DHasOffset || _bodySpinHasOffset || VxlAttitudeMath::IsNonTrivialQuat(_body3DQuat);
}

void TechnoStatus::StepSyncFacing3D(const CoordStruct& deltaWorld)
{
	using namespace VxlAttitudeMath;

	const DirStruct curDir = IsAircraft()
		? pTechno->SecondaryFacing.Current()
		: pTechno->PrimaryFacing.Current();

	if (!_sync3DBasisValid)
	{
		const float yaw0 = ContinuousDirRad(curDir);
		const float c = std::cos(yaw0);
		const float s = std::sin(yaw0);
		_sync3DF = { c, s, 0.0f };
		_sync3DL = { -s, c, 0.0f };
		_sync3DH = { 0.0f, 0.0f, 1.0f };
		_sync3DBasisValid = true;
	}

	// 世界位移换算到 Matrix3D 渲染右手系 (+X = World.X, +Y = -World.Y, +Z = World.Z)
	const float dx = static_cast<float>(deltaWorld.X);
	const float dy = static_cast<float>(-deltaWorld.Y);
	const float dz = static_cast<float>(deltaWorld.Z);
	const float len2 = dx * dx + dy * dy + dz * dz;

	if (len2 > 1e-2f)
	{
		const float invLen = 1.0f / std::sqrt(len2);
		const Vector3D<float> Fnew{ dx * invLen, dy * invLen, dz * invLen };

		// 1. 平行输运 (Parallel Transport)：将上一帧 Up 向量沿最小旋转弧搬运到新切线 Fnew，越过 90° 天顶平滑倒飞
		const float dot = _sync3DF.X * Fnew.X + _sync3DF.Y * Fnew.Y + _sync3DF.Z * Fnew.Z;
		const Vector3D<float> cross{
			_sync3DF.Y * Fnew.Z - _sync3DF.Z * Fnew.Y,
			_sync3DF.Z * Fnew.X - _sync3DF.X * Fnew.Z,
			_sync3DF.X * Fnew.Y - _sync3DF.Y * Fnew.X
		};
		const float crossLen = std::sqrt(cross.X * cross.X + cross.Y * cross.Y + cross.Z * cross.Z);

		Vector3D<float> Htrans = _sync3DH;
		if (crossLen > 1e-5f)
		{
			const float ax = cross.X / crossLen;
			const float ay = cross.Y / crossLen;
			const float az = cross.Z / crossLen;
			const float cosA = dot < -1.0f ? -1.0f : (dot > 1.0f ? 1.0f : dot);
			const float sinA = crossLen > 1.0f ? 1.0f : crossLen;
			const float aDotH = ax * _sync3DH.X + ay * _sync3DH.Y + az * _sync3DH.Z;
			const Vector3D<float> aCrossH{
				ay * _sync3DH.Z - az * _sync3DH.Y,
				az * _sync3DH.X - ax * _sync3DH.Z,
				ax * _sync3DH.Y - ay * _sync3DH.X
			};
			Htrans = {
				_sync3DH.X * cosA + aCrossH.X * sinA + ax * aDotH * (1.0f - cosA),
				_sync3DH.Y * cosA + aCrossH.Y * sinA + ay * aDotH * (1.0f - cosA),
				_sync3DH.Z * cosA + aCrossH.Z * sinA + az * aDotH * (1.0f - cosA)
			};
		}
		else if (dot < 0.0f)
		{
			// 瞬时 180° 反向：绕上一帧左右轴 _sync3DL 翻转俯仰，保持翼面不扭转
			Htrans = { -_sync3DH.X, -_sync3DH.Y, -_sync3DH.Z };
		}

		// Gram-Schmidt 正交归一化
		const float hDotF = Htrans.X * Fnew.X + Htrans.Y * Fnew.Y + Htrans.Z * Fnew.Z;
		Htrans = { Htrans.X - hDotF * Fnew.X, Htrans.Y - hDotF * Fnew.Y, Htrans.Z - hDotF * Fnew.Z };
		float hLen = std::sqrt(Htrans.X * Htrans.X + Htrans.Y * Htrans.Y + Htrans.Z * Htrans.Z);
		if (hLen < 1e-5f)
			Htrans = _sync3DH;
		else
			Htrans = { Htrans.X / hLen, Htrans.Y / hLen, Htrans.Z / hLen };

		// 2. 同半球翼面水平稳定（正飞保持肚皮朝下，筋斗上半圆倒飞保持肚皮朝天，消除三维曲线球面和乐漂移）
		const float fXY2 = Fnew.X * Fnew.X + Fnew.Y * Fnew.Y;
		const float absHz = std::abs(Htrans.Z);
		if (fXY2 > 0.02f && absHz > 0.08f)
		{
			const float hemi = Htrans.Z >= 0.0f ? 1.0f : -1.0f;
			Vector3D<float> Hlevel{
				-hemi * Fnew.Z * Fnew.X,
				-hemi * Fnew.Z * Fnew.Y,
				hemi - hemi * Fnew.Z * Fnew.Z
			};
			const float hlLen = std::sqrt(Hlevel.X * Hlevel.X + Hlevel.Y * Hlevel.Y + Hlevel.Z * Hlevel.Z);
			if (hlLen > 1e-5f)
			{
				Hlevel = { Hlevel.X / hlLen, Hlevel.Y / hlLen, Hlevel.Z / hlLen };
				const float hemiWeight = absHz < 0.25f ? (absHz / 0.25f) : 1.0f;
				const float blend = 0.18f * fXY2 * hemiWeight;
				Htrans = {
					Htrans.X * (1.0f - blend) + Hlevel.X * blend,
					Htrans.Y * (1.0f - blend) + Hlevel.Y * blend,
					Htrans.Z * (1.0f - blend) + Hlevel.Z * blend
				};
				const float hd = Htrans.X * Fnew.X + Htrans.Y * Fnew.Y + Htrans.Z * Fnew.Z;
				Htrans = { Htrans.X - hd * Fnew.X, Htrans.Y - hd * Fnew.Y, Htrans.Z - hd * Fnew.Z };
				hLen = std::sqrt(Htrans.X * Htrans.X + Htrans.Y * Htrans.Y + Htrans.Z * Htrans.Z);
				if (hLen > 1e-5f)
					Htrans = { Htrans.X / hLen, Htrans.Y / hLen, Htrans.Z / hLen };
			}
		}

		Vector3D<float> Lnew{
			Htrans.Y * Fnew.Z - Htrans.Z * Fnew.Y,
			Htrans.Z * Fnew.X - Htrans.X * Fnew.Z,
			Htrans.X * Fnew.Y - Htrans.Y * Fnew.X
		};
		const float lLen = std::sqrt(Lnew.X * Lnew.X + Lnew.Y * Lnew.Y + Lnew.Z * Lnew.Z);
		if (lLen > 1e-5f)
			Lnew = { Lnew.X / lLen, Lnew.Y / lLen, Lnew.Z / lLen };
		else
			Lnew = _sync3DL;

		const Vector3D<float> Hnew{
			Fnew.Y * Lnew.Z - Fnew.Z * Lnew.Y,
			Fnew.Z * Lnew.X - Fnew.X * Lnew.Z,
			Fnew.X * Lnew.Y - Fnew.Y * Lnew.X
		};

		_sync3DF = Fnew;
		_sync3DL = Lnew;
		_sync3DH = Hnew;
	}

	// 从左轴 L = (-sin(yaw), cos(yaw), *) 提取无奇点连续水平航向（整个 360° 竖直筋斗全程无 180° 跳变）
	float baseYaw = ContinuousDirRad(curDir);
	if (_sync3DL.X * _sync3DL.X + _sync3DL.Y * _sync3DL.Y > 1e-4f)
	{
		baseYaw = std::atan2(-_sync3DL.X, _sync3DL.Y);
	}

	const DirStruct newDir = RadToDir(baseYaw);
	_vectorHasDesiredFacing = true;
	_vectorDesiredFacing = newDir;

	if (!_bodySpinFrozen)
	{
		pTechno->PrimaryFacing.SetCurrent(newDir);
		pTechno->PrimaryFacing.SetDesired(newDir);
		if (FootClass* pFoot = abstract_cast<FootClass*>(pTechno))
		{
			if (JumpjetLocomotionClass* jjLoco = dynamic_cast<JumpjetLocomotionClass*>(pFoot->Locomotor.get()))
			{
				jjLoco->LocomotionFacing.SetCurrent(newDir);
				jjLoco->LocomotionFacing.SetDesired(newDir);
			}
			else if (IsAircraft())
			{
				pTechno->SecondaryFacing.SetCurrent(newDir);
				pTechno->SecondaryFacing.SetDesired(newDir);
			}
		}
		// 无攻击目标且无 TurretSpin 时让炮塔随车身航向同步，保证 360° 筋斗时炮口始终贴合车头
		if (!IsAircraft() && pTechno->HasTurret() && !pTechno->Target && !_turretSpinActive && !_turretSpinFrozen)
		{
			pTechno->SecondaryFacing.SetCurrent(newDir);
			pTechno->SecondaryFacing.SetDesired(newDir);
		}
	}

	const auto qFull = FromBasis(_sync3DF, _sync3DL, _sync3DH);
	const auto qYawInv = AxisAngleQuat(0.0f, 0.0f, 1.0f, -baseYaw);
	_sync3DRelQuat = MulQuat(qYawInv, qFull);
	_sync3DHasOffset = IsNonTrivialQuat(_sync3DRelQuat);
	RefreshCompositeBody3DQuat();
}

void TechnoStatus::DecaySyncFacing3D()
{
	VxlAttitudeMath::DecayQuatTowardIdentity(_sync3DRelQuat, _sync3DHasOffset);
	RefreshCompositeBody3DQuat();
}

void TechnoStatus::ApplyBody3DToDrawMatrix(Matrix3D& mtx)
{
	if (!pTechno || !IsBodyVoxel())
		return;

	using namespace VxlAttitudeMath;
	const DirStruct bodyDir = IsAircraft()
		? pTechno->SecondaryFacing.Current()
		: pTechno->PrimaryFacing.Current();
	const float contYaw = ContinuousDirRad(bodyDir);

	if (_sync3DActive || _sync3DHasOffset || _bodySpinFrozen)
	{
		// SyncFacing3D 或冻结接管期间，直接从保留平移分量 + 连续航向 + 合成 3D 姿态四元数生成干净矩阵，
		// 避免 RocketLocomotion::CurrentPitch 或 FlyLocomotion::PitchAngle 重复叠加
		const float tx = mtx.row[0][3];
		const float ty = mtx.row[1][3];
		const float tz = mtx.row[2][3];
		mtx.MakeIdentity();
		mtx.Translate(tx, ty, tz);
		mtx.RotateZ(contYaw);
		if (_body3DHasOffset)
		{
			mtx *= QuatToMatrix3D(_body3DQuat);
		}
		return;
	}

	// 仅 BodySpin 激活/衰减期间：在原 Locomotor 矩阵（保留地面斜坡 Get_Slope_Matrix）之上修正 32 向抖动并右乘局部 3D 翻转
	const float quantYaw = QuantizedDir32Rad(bodyDir);
	const float yawFix = WrapRad(contYaw - quantYaw);
	if (std::abs(yawFix) > 1e-5f)
	{
		mtx.RotateZ(yawFix);
	}
	if (_body3DHasOffset)
	{
		mtx *= QuatToMatrix3D(_body3DQuat);
	}
}

void TechnoStatus::ApplyTurret3DToDrawMatrix(Matrix3D& mtx, bool rebuildBuildingPivot)
{
	if (!pTechno || !IsTurretVoxel())
		return;

	using namespace VxlAttitudeMath;
	if (IsBuilding())
	{
		const DirStruct bDir = pTechno->PrimaryFacing.Current();
		if (rebuildBuildingPivot)
		{
			const auto* pBld = abstract_cast<const BuildingClass*>(pTechno);
			const float offsetPx = (pBld && pBld->Type)
				? static_cast<float>(pBld->Type->TurretOffset / 8)
				: 0.0f;
			mtx.MakeIdentity();
			mtx.RotateZ(ContinuousDirRad(bDir));
			if (offsetPx != 0.0f)
			{
				mtx.TranslateX(offsetPx);
			}
		}
		else
		{
			const float yawFix = WrapRad(ContinuousDirRad(bDir) - QuantizedDir32Rad(bDir));
			if (std::abs(yawFix) > 1e-5f)
			{
				mtx.RotateZ(yawFix);
			}
		}
	}
	else
	{
		const DirStruct tDir = pTechno->SecondaryFacing.Current();
		const DirStruct bDir = pTechno->PrimaryFacing.Current();
		const float contDelta = ContinuousDirRad(tDir) - ContinuousDirRad(bDir);
		const float quantDelta = QuantizedDir32Rad(tDir) - QuantizedDir32Rad(bDir);
		const float deltaFix = WrapRad(contDelta - quantDelta);
		if (std::abs(deltaFix) > 1e-5f)
		{
			mtx.RotateZ(deltaFix);
		}
	}

	if (_turret3DHasOffset)
	{
		mtx *= QuatToMatrix3D(_turret3DQuat);
	}
}

void TechnoStatus::ApplyTurretLocalQuatOnly(Matrix3D& mtx)
{
	if (!pTechno || !IsTurretVoxel() || !_turret3DHasOffset)
		return;
	mtx *= VxlAttitudeMath::QuatToMatrix3D(_turret3DQuat);
}

void TechnoStatus::GetBody3DShadowAngles(float& outRoll, float& outPitch) const
{
	if (!_body3DHasOffset)
		return;
	const Matrix3D m = VxlAttitudeMath::QuatToMatrix3D(_body3DQuat);
	// F 轴高度分量反映俯仰缩短，L 轴高度分量反映侧翻缩短
	const float sinPitch = m.row[2][0] < -1.0f ? -1.0f : (m.row[2][0] > 1.0f ? 1.0f : m.row[2][0]);
	const float sinRoll = m.row[2][1] < -1.0f ? -1.0f : (m.row[2][1] > 1.0f ? 1.0f : m.row[2][1]);
	outPitch = std::asin(sinPitch);
	outRoll = std::asin(sinRoll);
}

static void SyncBodyFacingToTechno(TechnoClass* pTechno, bool isAircraft, const DirStruct& dir)
{
	pTechno->PrimaryFacing.SetCurrent(dir);
	pTechno->PrimaryFacing.SetDesired(dir);
	if (FootClass* pFoot = abstract_cast<FootClass*>(pTechno))
	{
		if (JumpjetLocomotionClass* jjLoco = dynamic_cast<JumpjetLocomotionClass*>(pFoot->Locomotor.get()))
		{
			jjLoco->LocomotionFacing.SetCurrent(dir);
			jjLoco->LocomotionFacing.SetDesired(dir);
		}
		else if (isAircraft)
		{
			pTechno->SecondaryFacing.SetCurrent(dir);
			pTechno->SecondaryFacing.SetDesired(dir);
		}
	}
}

void TechnoStatus::OnUpdate_BodySpin()
{
	if (!pTechno || IsDeadOrInvisible(pTechno))
	{
		_bodySpinActive = false;
		return;
	}

	AttachEffect* aem = AEManager();
	if (!aem)
	{
		_bodySpinActive = false;
		return;
	}

	BodySpinData* pData = nullptr;
	bool freeze = false;
	aem->ForeachChild([&pData, &freeze](Component* c) {
		auto ae = dynamic_cast<AttachEffectScript*>(c);
		if (ae && ae->RefreshAliveOnce() && !ae->IsPaused() && ae->AEData.BodySpin.Enable)
		{
			pData = &ae->AEData.BodySpin;
			freeze = freeze || ae->AEData.BodySpin.Freeze;
		}
	});

	if (!pData)
	{
		_bodySpinActive = false;
		_bodySpinFrozen = false;
		_bodySpin3D = {};
		if (_bodySpinHasOffset)
		{
			VxlAttitudeMath::DecayQuatTowardIdentity(_bodySpinRelQuat, _bodySpinHasOffset);
			RefreshCompositeBody3DQuat();
		}
		return;
	}

	_bodySpinActive = true;

	if (freeze)
	{
		if (!_bodySpinFrozen)
		{
			_bodySpinFrozenDir = IsAircraft()
				? pTechno->SecondaryFacing.Current()
				: pTechno->PrimaryFacing.Current();
			_bodySpinFrozenQuat = VxlAttitudeMath::MulQuat(_sync3DRelQuat, _bodySpinRelQuat);
			_bodySpinFrozen = true;
		}
		SyncBodyFacingToTechno(pTechno, IsAircraft(), _bodySpinFrozenDir);
		RefreshCompositeBody3DQuat();
		return;
	}
	_bodySpinFrozen = false;

	// 1. H 轴（水平航向）：同时兼容旧版 65536 分度 Speed 与新版度数制 HSpeed / HSweepPeriod
	DirStruct dir = IsAircraft()
		? pTechno->SecondaryFacing.Current()
		: pTechno->PrimaryFacing.Current();
	double bamVal = static_cast<double>(dir.GetValue()) + _bodySpin3D.subBamH;

	if (pData->Speed != 0)
	{
		const int period = pData->SweepPeriod;
		if (period <= 0)
		{
			bamVal += pData->Speed;
		}
		else
		{
			bamVal += _spinTime * pData->Speed;
			if (_spinFlip)
			{
				if (++_spinTime >= period)
					_spinFlip = false;
			}
			else
			{
				if (--_spinTime <= -period)
					_spinFlip = true;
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
			if (_bodySpin3D.timeH > effHPeriod) _bodySpin3D.timeH = effHPeriod;
			if (_bodySpin3D.timeH < -effHPeriod) _bodySpin3D.timeH = -effHPeriod;
			stepDeg = pData->HSpeed * (static_cast<double>(_bodySpin3D.timeH) / static_cast<double>(effHPeriod));
			if (_bodySpin3D.flipH)
			{
				if (++_bodySpin3D.timeH >= effHPeriod)
					_bodySpin3D.flipH = false;
			}
			else
			{
				if (--_bodySpin3D.timeH <= -effHPeriod)
					_bodySpin3D.flipH = true;
			}
		}
		// DirStruct 顺时针为正，HSpeed 正值统一为左旋/逆时针或与旧版 Speed 正向一致：
		// 旧版 bamVal += Speed 为顺时针增加 Raw，故 HSpeed 正值同样按 +stepDeg * (65536 / 360) 推进
		bamVal += stepDeg * (65536.0 / 360.0);
	}

	if (pData->Speed != 0 || pData->HSpeed != 0.0)
	{
		while (bamVal >= 32768.0) bamVal -= 65536.0;
		while (bamVal < -32768.0) bamVal += 65536.0;
		const short rounded = static_cast<short>(std::lround(bamVal));
		_bodySpin3D.subBamH = bamVal - static_cast<double>(rounded);
		dir.SetValue(rounded);
		SyncBodyFacingToTechno(pTechno, IsAircraft(), dir);
	}

	// 2. VXL 三轴（F 侧翻 / L 俯仰 / H 静态偏置）局部姿态
	if (IsBodyVoxel())
	{
		const double curF = pData->FAngle + VxlAttitudeMath::StepAxisDeg(
			_bodySpin3D.accumF, _bodySpin3D.timeF, _bodySpin3D.flipF,
			pData->FSpeed, pData->FSweepPeriod, pData->SweepPeriod);
		const double curL = pData->LAngle + VxlAttitudeMath::StepAxisDeg(
			_bodySpin3D.accumL, _bodySpin3D.timeL, _bodySpin3D.flipL,
			pData->LSpeed, pData->LSweepPeriod, pData->SweepPeriod);
		const double curH = -pData->HAngle; // 与 BAM 顺时针正方向一致

		_bodySpinRelQuat = VxlAttitudeMath::FromFLHDegrees(curF, curL, curH);
		_bodySpinHasOffset = VxlAttitudeMath::IsNonTrivialQuat(_bodySpinRelQuat);
		RefreshCompositeBody3DQuat();
	}
}

void TechnoStatus::OnUpdateEnd_BodySpin()
{
	if (_bodySpinFrozen && pTechno && !IsDeadOrInvisible(pTechno))
	{
		SyncBodyFacingToTechno(pTechno, IsAircraft(), _bodySpinFrozenDir);
	}
}

void TechnoStatus::OnLateLogicUpdate_Attitude()
{
	if (_isDead || !pTechno || IsDeadOrInvisible(pTechno))
		return;
	OnUpdateEnd_Vector();
	OnUpdateEnd_BodySpin();
	OnUpdateEnd_TurretSpin();
}
