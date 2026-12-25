#pragma once
// ============================================================================
// VectorData — 数据层（统一管线版：圆心运动通过 Vector.Origin.UseVector 复用同一套 VectorData）
// ============================================================================

#include <string>
#include <vector>
#include <cmath>

#include <GeneralStructures.h>

#include <Ext/EffectType/Effect/EffectData.h>
#include <Ext/Helper/CastEx.h>
#include <Ext/Helper/StringEx.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

class VectorData : public EffectData
{
public:
	EFFECT_DATA(Vector);

	// ========================================================================
	// 通用设定
	// ========================================================================

	int TimeStep = 1;
	int DisabledFrames = 0;              // 启动后前 N 帧不产生位移、不强制锁位（Force=false），不计入运动帧数
	bool SyncFacing = false;             // yes=抛射体朝运动方向/单位平面转向运动方向，no=保持原朝向
	bool SyncFacing3D = false;           // yes=VXL 单位沿每帧三维运动切线做 360° 连续筋斗姿态追踪（结束后平滑衰减回正）
	bool OriginIsOnWorld = false;        // yes=OriginFLH 锁定世界坐标系（朝北），无视单位/弹体朝向
	bool OriginIsOnTurret = true;        // yes=挂炮塔（TurretFacing，默认），no=挂车身（PrimaryFacing）
	bool SubjectToCliffs = false;        // Vector 接管期是否受悬崖/撞地影响（默认 no=免疫地下引爆）

	bool RemoveOnUnderground = false;      // 宿主沉入地下超过容差时结束本 Vector
	int RemoveOnUndergroundTolerance = 384;

	bool SetToGroundHeight = false;        // 预测下一帧低于地面时钳位到地面高度（不结束 Vector）

	enum class VectorOrigin : int
	{
		Self = 0, Launcher = 1, Target = 2, Source = 3,
	};
	VectorOrigin Origin = VectorOrigin::Self;
	CoordStruct OriginFLH{};
	bool OriginNoUpdate = false;
	std::string OriginUseVector{};       // INI: Vector.Origin.UseVector — 引用另一段落的 Vector.* 驱动虚拟原点/圆心

	bool Force = true;                   // yes=SetLocation 接管，no=叠加引擎移动/单位路径校验
	bool Freeze = false;

	bool IsOnOrigin = false;             // INI: Vector.OriginIsOnVectorOrigin（TargetFLH 参考系：yes=Origin 单位朝向，no=Origin→宿主连线）
	bool IsNormalOnOrigin = true;        // 圆面法向量：yes=跟随 Origin 单位姿态，no=世界固定
	bool CoordinateTilt = false;         // 连线坐标系 F 轴：yes=真实 3D 连线（含高低差），no=水平投影

	// ========================================================================
	// NormalVector 圆面法线
	// ========================================================================

	CoordStruct NormalVector{};          // 圆面法向量（FLH 分量）
	bool NormalIsOnTurret = true;        // 法向量随动（IsNormalOnOrigin=yes）姿态源：yes=随炮塔（默认），no=随车身
	CoordStruct NormalRandomF{};         // F 分量随机范围 .X=Min .Y=Max（叠加到 NormalVector）
	CoordStruct NormalRandomL{};         // L 分量随机范围
	CoordStruct NormalRandomH{};         // H 分量随机范围
	double NormalFAnglePerStep = 0.0;
	double NormalLAnglePerStep = 0.0;
	double NormalHAnglePerStep = 0.0;
	double NormalFAngleRMin = 0.0, NormalFAngleRMax = 0.0;
	double NormalFAngleRMin2 = 0.0, NormalFAngleRMax2 = 0.0;
	double NormalLAngleRMin = 0.0, NormalLAngleRMax = 0.0;
	double NormalLAngleRMin2 = 0.0, NormalLAngleRMax2 = 0.0;
	double NormalHAngleRMin = 0.0, NormalHAngleRMax = 0.0;
	double NormalHAngleRMin2 = 0.0, NormalHAngleRMax2 = 0.0;
	double NormalFLissajous = 0.0;
	double NormalLLissajous = 0.0;
	double NormalHLissajous = 0.0;
	double Lissajous = 0.0;              // 圆周相位角加速度（°/step）

	// ========================================================================
	// MoveTo 模式（纯 FLH 位移 + GrowRate）
	// ========================================================================

	CoordStruct MoveTo{};
	CoordStruct GrowRate{};
	double AnglePerStep = 0.0;

	// ========================================================================
	// Circle 模式（圆周运动，圆心 = Origin / Origin.UseVector）
	// ========================================================================

	int CircleRadius = -1;
	int CircleSpeed = 0;
	int CircleSpeedAcceleration = 0;
	int CircleMaxSpeed = 0;
	int CircleMinSpeed = 0;
	double CircleAnglePerStep = 0.0;
	double CircleAngleAcceleration = 0.0;
	double CircleMaxAngle = 0.0;
	double CircleMinAngle = 0.0;
	bool AllowOriginTilt = true;         // yes=OriginFLH 跟随单位完整 3D 倾斜姿态（默认），no=仅水平朝向
	int CircleRandomRadiusMin = 0;
	int CircleRandomRadiusMax = 0;
	double CircleRandomAngleMin = 0.0;
	double CircleRandomAngleMax = 0.0;
	double CircleRandomAngleMin2 = 0.0;
	double CircleRandomAngleMax2 = 0.0;
	int CircleRadiusGrow = 0;
	int CircleMaxRadius = 0;
	int CircleMinRadius = 0;
	bool CircleEndOnMaxRadius = false;
	bool CircleEndOnMinRadius = false;
	bool CircleDynamic = false;
	bool CircleHeightDynamic = true;
	bool CircleRadiusDynamic = true;

	int OriginOffsetFMin = 0, OriginOffsetFMax = 0;
	int OriginOffsetLMin = 0, OriginOffsetLMax = 0;
	int OriginOffsetHMin = 0, OriginOffsetHMax = 0;

	// ========================================================================
	// Speed & ReachTarget 模式（目标点 = TargetFLH + TargetOffset）
	// ========================================================================

	CoordStruct TargetFLH{};
	bool TargetIsOnTurret = false;       // 默认 no=对齐车身
	bool TargetSameTilt = true;          // 默认 yes=随单位倾斜
	bool TargetIsOnWorld = false;        // 默认 no

	double TargetOffsetFMin = 0.0, TargetOffsetFMax = 0.0;
	double TargetOffsetLMin = 0.0, TargetOffsetLMax = 0.0;
	double TargetOffsetHMin = 0.0, TargetOffsetHMax = 0.0;
	double TargetOffsetFMin2 = 0.0, TargetOffsetFMax2 = 0.0;
	double TargetOffsetLMin2 = 0.0, TargetOffsetLMax2 = 0.0;
	double TargetOffsetHMin2 = 0.0, TargetOffsetHMax2 = 0.0;

	double TargetOffsetRadiusMin = 0.0, TargetOffsetRadiusMax = 0.0;
	double TargetOffsetRadiusMin2 = 0.0, TargetOffsetRadiusMax2 = 0.0;
	bool TargetOffsetSphere = false;
	CoordStruct TargetOffsetNormal = CoordStruct{ 0, 0, 1 }; // 默认 (0,0,1) 垂直向上（0,0,0 法线无几何意义）
	bool TargetOffsetNormalOnOrigin = true;

	double TargetOffsetAngleMin = 0.0, TargetOffsetAngleMax = 0.0;
	double TargetOffsetAngleMin2 = 0.0, TargetOffsetAngleMax2 = 0.0;

	int LinearSpeed = -1;                // -1 = 读取宿主单位/弹体自身 Speed
	bool HasLinearSpeed = false;         // INI 是否显式写了 LinearSpeed（允许显式写 -1 激活 Speed 模式）
	int RandomSpeedMin = 0;
	int RandomSpeedMax = 0;
	int MaxSpeed = -1;
	int MinSpeed = -1;
	int Acceleration = 0;
	bool SpeedEndOnReach = true;         // yes=抵达目标点结束 Vector；no=越过目标沿锁定方向继续直飞

	bool ReachTarget = false;
	int ReachTargetEarlyEnd = 0;
	int ArcHeight = 0;
	double ArcPeakPercent = 50.0;
	double ArcPeakRandomPercentMin = 0.0;
	double ArcPeakRandomPercentMax = 0.0;
	int ArcRandomHeightMin = 0;
	int ArcRandomHeightMax = 0;
	double ArcRotation = 0.0;
	double ArcRandomRotationMin = 0.0;
	double ArcRandomRotationMax = 0.0;
	bool AllowFallingDestroy = false;
	int FallingDestroyHeight = 2 * Unsorted::LevelHeight;

	// ========================================================================
	// 统一模式激活判定（VectorData::Enable 与 VectorEffect 分派唯一判据）
	// ========================================================================

	bool IsCircleMode() const
	{
		return (CircleRadius > 0)
			|| (CircleSpeed != 0)
			|| (CircleAnglePerStep != 0.0)
			|| (CircleRandomRadiusMax > CircleRandomRadiusMin)
			|| (CircleRandomAngleMax > CircleRandomAngleMin)
			|| (CircleRandomAngleMax2 > CircleRandomAngleMin2)
			|| CircleDynamic;
	}

	bool IsMoveToMode() const
	{
		return (MoveTo.X != 0 || MoveTo.Y != 0 || MoveTo.Z != 0)
			|| (GrowRate.X != 0 || GrowRate.Y != 0 || GrowRate.Z != 0);
	}

	bool IsSpeedMode() const
	{
		return HasLinearSpeed || (RandomSpeedMax > RandomSpeedMin);
	}

	VectorData() : EffectData()
	{
		AffectBuilding = false;
	}

	virtual void Read(INIBufferReader* reader) override
	{
		Read(reader, "Vector.");
	}

	virtual void Read(INIBufferReader* reader, std::string title) override
	{
		EffectData::Read(reader, title);

		// --- 通用 ---
		TimeStep = reader->Get(title + "TimeStep", 1);
		if (TimeStep < 1) TimeStep = 1;
		DisabledFrames = reader->Get(title + "DisabledFrames", 0);
		if (DisabledFrames < 0) DisabledFrames = 0;
		SyncFacing = reader->Get(title + "SyncFacing", SyncFacing);
		SyncFacing3D = reader->Get(title + "SyncFacing3D", SyncFacing3D);
		OriginIsOnWorld = reader->Get(title + "OriginIsOnWorld", OriginIsOnWorld);
		OriginIsOnTurret = reader->Get(title + "OriginIsOnTurret", OriginIsOnTurret);
		SubjectToCliffs = reader->Get(title + "SubjectToCliffs", SubjectToCliffs);
		RemoveOnUnderground = reader->Get(title + "RemoveOnUnderground", RemoveOnUnderground);
		RemoveOnUndergroundTolerance = reader->Get(title + "RemoveOnUndergroundTolerance", RemoveOnUndergroundTolerance);
		SetToGroundHeight = reader->Get(title + "SetToGroundHeight", SetToGroundHeight);

		std::string originStr = reader->Get(title + "Origin", std::string{ "Self" });
		if (originStr == "Launcher") Origin = VectorOrigin::Launcher;
		else if (originStr == "Target") Origin = VectorOrigin::Target;
		else if (originStr == "Source") Origin = VectorOrigin::Source;
		else Origin = VectorOrigin::Self;

		OriginFLH = reader->Get(title + "OriginFLH", OriginFLH);
		OriginNoUpdate = reader->Get(title + "OriginNoUpdate", OriginNoUpdate);
		OriginUseVector = reader->Get(title + "Origin.UseVector", OriginUseVector);
		if (!IsNotNone(OriginUseVector))
			OriginUseVector.clear();

		Force = reader->Get(title + "Force", Force);
		Freeze = reader->Get(title + "Freeze", Freeze);
		IsOnOrigin = reader->Get(title + "OriginIsOnVectorOrigin",
			Origin == VectorOrigin::Launcher || Origin == VectorOrigin::Self);
		IsNormalOnOrigin = reader->Get(title + "IsNormalOnOrigin", IsNormalOnOrigin);
		CoordinateTilt = reader->Get(title + "CoordinateTilt", CoordinateTilt);

		// --- 法向量 ---
		NormalVector = reader->Get(title + "NormalVector", NormalVector);
		NormalIsOnTurret = reader->Get(title + "NormalIsOnTurret", NormalIsOnTurret);
		ReadRange2Int(reader, title + "NormalRandomF", NormalRandomF.X, NormalRandomF.Y);
		ReadRange2Int(reader, title + "NormalRandomL", NormalRandomL.X, NormalRandomL.Y);
		ReadRange2Int(reader, title + "NormalRandomH", NormalRandomH.X, NormalRandomH.Y);
		NormalFAnglePerStep = reader->Get(title + "NormalFAnglePerStep", 0.0);
		NormalLAnglePerStep = reader->Get(title + "NormalLAnglePerStep", 0.0);
		NormalHAnglePerStep = reader->Get(title + "NormalHAnglePerStep", 0.0);
		ReadRange4Double(reader, title + "NormalFAngleRanges", NormalFAngleRMin, NormalFAngleRMax, NormalFAngleRMin2, NormalFAngleRMax2);
		ReadRange4Double(reader, title + "NormalLAngleRanges", NormalLAngleRMin, NormalLAngleRMax, NormalLAngleRMin2, NormalLAngleRMax2);
		ReadRange4Double(reader, title + "NormalHAngleRanges", NormalHAngleRMin, NormalHAngleRMax, NormalHAngleRMin2, NormalHAngleRMax2);
		Lissajous = reader->Get(title + "Lissajous", 0.0);
		NormalFLissajous = reader->Get(title + "NormalFLissajous", 0.0);
		NormalLLissajous = reader->Get(title + "NormalLLissajous", 0.0);
		NormalHLissajous = reader->Get(title + "NormalHLissajous", 0.0);

		// --- MoveTo ---
		MoveTo = reader->Get(title + "MoveTo", MoveTo);
		GrowRate = reader->Get(title + "GrowRate", GrowRate);
		AnglePerStep = reader->Get(title + "AnglePerStep", 0.0);

		// --- Circle ---
		CircleRadius = reader->Get(title + "CircleRadius", -1);
		CircleSpeed = reader->Get(title + "CircleSpeed", 0);
		CircleSpeedAcceleration = reader->Get(title + "CircleSpeedAcceleration", 0);
		CircleMaxSpeed = reader->Get(title + "CircleMaxSpeed", 0);
		CircleMinSpeed = reader->Get(title + "CircleMinSpeed", 0);
		CircleAnglePerStep = reader->Get(title + "CircleAnglePerStep", 0.0);
		CircleAngleAcceleration = reader->Get(title + "CircleAngleAcceleration", 0.0);
		ReadRange2Int(reader, title + "CircleRandomRadius", CircleRandomRadiusMin, CircleRandomRadiusMax);
		ReadRange2Double(reader, title + "CircleRandomAngle", CircleRandomAngleMin, CircleRandomAngleMax);
		ReadRange4Double(reader, title + "CircleRandomAngleRanges", CircleRandomAngleMin, CircleRandomAngleMax, CircleRandomAngleMin2, CircleRandomAngleMax2);
		CircleMaxAngle = reader->Get(title + "CircleMaxAngle", 0.0);
		CircleMinAngle = reader->Get(title + "CircleMinAngle", 0.0);
		AllowOriginTilt = reader->Get(title + "AllowOriginTilt", AllowOriginTilt);
		CircleRadiusGrow = reader->Get(title + "CircleRadiusGrow", 0);
		CircleMaxRadius = reader->Get(title + "CircleMaxRadius", 0);
		CircleMinRadius = reader->Get(title + "CircleMinRadius", 0);
		CircleEndOnMaxRadius = reader->Get(title + "CircleEndOnMaxRadius", false);
		CircleEndOnMinRadius = reader->Get(title + "CircleEndOnMinRadius", false);
		CircleDynamic = reader->Get(title + "CircleDynamic", false);
		CircleHeightDynamic = reader->Get(title + "CircleHeightDynamic", true);
		CircleRadiusDynamic = reader->Get(title + "CircleRadiusDynamic", true);
		ReadRange2Int(reader, title + "OriginOffsetF", OriginOffsetFMin, OriginOffsetFMax);
		ReadRange2Int(reader, title + "OriginOffsetL", OriginOffsetLMin, OriginOffsetLMax);
		ReadRange2Int(reader, title + "OriginOffsetH", OriginOffsetHMin, OriginOffsetHMax);

		// --- Speed / ReachTarget ---
		TargetFLH = reader->Get(title + "TargetFLH", TargetFLH);
		TargetIsOnTurret = reader->Get(title + "TargetIsOnTurret", TargetIsOnTurret);
		TargetSameTilt = reader->Get(title + "TargetSameTilt", TargetSameTilt);
		TargetIsOnWorld = reader->Get(title + "TargetIsOnWorld", TargetIsOnWorld);

		// 先读两参版，再读四参版（四参有效时覆盖区间1并写入区间2）
		ReadRange2Double(reader, title + "TargetOffsetF", TargetOffsetFMin, TargetOffsetFMax);
		ReadRange2Double(reader, title + "TargetOffsetL", TargetOffsetLMin, TargetOffsetLMax);
		ReadRange2Double(reader, title + "TargetOffsetH", TargetOffsetHMin, TargetOffsetHMax);
		ReadRange2Double(reader, title + "TargetOffsetRadius", TargetOffsetRadiusMin, TargetOffsetRadiusMax);
		ReadRange4Double(reader, title + "TargetOffsetFRanges", TargetOffsetFMin, TargetOffsetFMax, TargetOffsetFMin2, TargetOffsetFMax2);
		ReadRange4Double(reader, title + "TargetOffsetLRanges", TargetOffsetLMin, TargetOffsetLMax, TargetOffsetLMin2, TargetOffsetLMax2);
		ReadRange4Double(reader, title + "TargetOffsetHRanges", TargetOffsetHMin, TargetOffsetHMax, TargetOffsetHMin2, TargetOffsetHMax2);
		ReadRange4Double(reader, title + "TargetOffsetRadiusRanges", TargetOffsetRadiusMin, TargetOffsetRadiusMax, TargetOffsetRadiusMin2, TargetOffsetRadiusMax2);
		ReadRange4Double(reader, title + "TargetOffsetAngles", TargetOffsetAngleMin, TargetOffsetAngleMax, TargetOffsetAngleMin2, TargetOffsetAngleMax2);

		TargetOffsetSphere = reader->Get(title + "TargetOffsetSphere", TargetOffsetSphere);
		TargetOffsetNormal = reader->Get(title + "TargetOffsetNormal", TargetOffsetNormal);
		if (TargetOffsetNormal.IsEmpty())
			TargetOffsetNormal = CoordStruct{ 0, 0, 1 };
		TargetOffsetNormalOnOrigin = reader->Get(title + "TargetOffsetNormalOnOrigin", TargetOffsetNormalOnOrigin);

		ReachTarget = reader->Get(title + "ReachTarget", ReachTarget);
		ReachTargetEarlyEnd = reader->Get(title + "ReachTargetEarlyEnd", ReachTargetEarlyEnd);
		ArcHeight = reader->Get(title + "ArcHeight", 0);
		ArcPeakPercent = reader->Get(title + "ArcPeakPercent", ArcPeakPercent);
		ReadRange2Double(reader, title + "RandomArcPeakPercent", ArcPeakRandomPercentMin, ArcPeakRandomPercentMax);
		ReadRange2Int(reader, title + "RandomArcHeight", ArcRandomHeightMin, ArcRandomHeightMax);
		ArcRotation = reader->Get(title + "ArcRotation", 0.0);
		ReadRange2Double(reader, title + "RandomArcRotation", ArcRandomRotationMin, ArcRandomRotationMax);
		AllowFallingDestroy = reader->Get(title + "AllowFallingDestroy", AllowFallingDestroy);
		FallingDestroyHeight = reader->Get(title + "FallingDestroyHeight", FallingDestroyHeight);

		// --- 速度 ---
		int parsedSpeed = LinearSpeed;
		if (reader->TryGet(title + "LinearSpeed", parsedSpeed))
		{
			LinearSpeed = parsedSpeed;
			HasLinearSpeed = true;
		}
		ReadRange2Int(reader, title + "RandomSpeed", RandomSpeedMin, RandomSpeedMax);
		MaxSpeed = reader->Get(title + "MaxSpeed", -1);
		MinSpeed = reader->Get(title + "MinSpeed", -1);
		Acceleration = reader->Get(title + "Acceleration", Acceleration);
		SpeedEndOnReach = reader->Get(title + "SpeedEndOnReach", SpeedEndOnReach);

		Enable = Freeze || IsCircleMode() || IsMoveToMode() || ReachTarget || IsSpeedMode();
	}

private:
	static void ReadRange2Int(INIBufferReader* reader, const std::string& key, int& minVal, int& maxVal)
	{
		std::vector<double> vals{};
		if (reader->TryGetList(key, vals) && !vals.empty())
		{
			minVal = static_cast<int>(std::lround(vals[0]));
			maxVal = vals.size() >= 2 ? static_cast<int>(std::lround(vals[1])) : minVal;
		}
	}

	static void ReadRange2Double(INIBufferReader* reader, const std::string& key, double& minVal, double& maxVal)
	{
		std::vector<double> vals{};
		if (reader->TryGetList(key, vals) && !vals.empty())
		{
			minVal = vals[0];
			maxVal = vals.size() >= 2 ? vals[1] : minVal;
		}
	}

	static void ReadRange4Double(INIBufferReader* reader, const std::string& key,
		double& m1, double& M1, double& m2, double& M2)
	{
		std::vector<double> vals{};
		if (reader->TryGetList(key, vals) && vals.size() >= 4)
		{
			if (vals[0] < vals[1] || vals[2] < vals[3])
			{
				m1 = vals[0];
				M1 = vals[1];
				m2 = vals[2];
				M2 = vals[3];
			}
		}
	}

#pragma region save/load
	template <typename T>
	bool Serialize(T& stream)
	{
		stream
			.Process(this->TimeStep)
			.Process(this->DisabledFrames)
			.Process(this->SyncFacing)
			.Process(this->SyncFacing3D)
			.Process(this->OriginIsOnWorld)
			.Process(this->OriginIsOnTurret)
			.Process(this->SubjectToCliffs)
			.Process(this->RemoveOnUnderground)
			.Process(this->RemoveOnUndergroundTolerance)
			.Process(this->SetToGroundHeight)
			.Process(this->Origin)
			.Process(this->OriginFLH)
			.Process(this->OriginNoUpdate)
			.Process(this->OriginUseVector)
			.Process(this->Force)
			.Process(this->Freeze)
			.Process(this->IsOnOrigin)
			.Process(this->IsNormalOnOrigin)
			.Process(this->CoordinateTilt)
			.Process(this->NormalVector)
			.Process(this->NormalIsOnTurret)
			.Process(this->NormalRandomF)
			.Process(this->NormalRandomL)
			.Process(this->NormalRandomH)
			.Process(this->NormalFAnglePerStep)
			.Process(this->NormalLAnglePerStep)
			.Process(this->NormalHAnglePerStep)
			.Process(this->NormalFAngleRMin).Process(this->NormalFAngleRMax)
			.Process(this->NormalFAngleRMin2).Process(this->NormalFAngleRMax2)
			.Process(this->NormalLAngleRMin).Process(this->NormalLAngleRMax)
			.Process(this->NormalLAngleRMin2).Process(this->NormalLAngleRMax2)
			.Process(this->NormalHAngleRMin).Process(this->NormalHAngleRMax)
			.Process(this->NormalHAngleRMin2).Process(this->NormalHAngleRMax2)
			.Process(this->NormalFLissajous).Process(this->NormalLLissajous).Process(this->NormalHLissajous)
			.Process(this->Lissajous)
			.Process(this->MoveTo)
			.Process(this->GrowRate)
			.Process(this->AnglePerStep)
			.Process(this->CircleRadius)
			.Process(this->CircleSpeed)
			.Process(this->CircleSpeedAcceleration)
			.Process(this->CircleMaxSpeed)
			.Process(this->CircleMinSpeed)
			.Process(this->CircleAnglePerStep)
			.Process(this->CircleAngleAcceleration)
			.Process(this->CircleMaxAngle)
			.Process(this->CircleMinAngle)
			.Process(this->AllowOriginTilt)
			.Process(this->CircleRandomRadiusMin)
			.Process(this->CircleRandomRadiusMax)
			.Process(this->CircleRandomAngleMin)
			.Process(this->CircleRandomAngleMax)
			.Process(this->CircleRandomAngleMin2)
			.Process(this->CircleRandomAngleMax2)
			.Process(this->CircleRadiusGrow)
			.Process(this->CircleMaxRadius)
			.Process(this->CircleMinRadius)
			.Process(this->CircleEndOnMaxRadius)
			.Process(this->CircleEndOnMinRadius)
			.Process(this->CircleDynamic)
			.Process(this->CircleHeightDynamic)
			.Process(this->CircleRadiusDynamic)
			.Process(this->OriginOffsetFMin).Process(this->OriginOffsetFMax)
			.Process(this->OriginOffsetLMin).Process(this->OriginOffsetLMax)
			.Process(this->OriginOffsetHMin).Process(this->OriginOffsetHMax)
			.Process(this->TargetFLH)
			.Process(this->TargetIsOnTurret)
			.Process(this->TargetSameTilt)
			.Process(this->TargetIsOnWorld)
			.Process(this->TargetOffsetFMin).Process(this->TargetOffsetFMax)
			.Process(this->TargetOffsetLMin).Process(this->TargetOffsetLMax)
			.Process(this->TargetOffsetHMin).Process(this->TargetOffsetHMax)
			.Process(this->TargetOffsetFMin2).Process(this->TargetOffsetFMax2)
			.Process(this->TargetOffsetLMin2).Process(this->TargetOffsetLMax2)
			.Process(this->TargetOffsetHMin2).Process(this->TargetOffsetHMax2)
			.Process(this->TargetOffsetRadiusMin).Process(this->TargetOffsetRadiusMax)
			.Process(this->TargetOffsetRadiusMin2).Process(this->TargetOffsetRadiusMax2)
			.Process(this->TargetOffsetSphere)
			.Process(this->TargetOffsetNormal)
			.Process(this->TargetOffsetNormalOnOrigin)
			.Process(this->TargetOffsetAngleMin).Process(this->TargetOffsetAngleMax)
			.Process(this->TargetOffsetAngleMin2).Process(this->TargetOffsetAngleMax2)
			.Process(this->ReachTarget)
			.Process(this->ReachTargetEarlyEnd)
			.Process(this->ArcHeight)
			.Process(this->ArcPeakPercent)
			.Process(this->ArcPeakRandomPercentMin).Process(this->ArcPeakRandomPercentMax)
			.Process(this->ArcRandomHeightMin).Process(this->ArcRandomHeightMax)
			.Process(this->ArcRotation)
			.Process(this->ArcRandomRotationMin).Process(this->ArcRandomRotationMax)
			.Process(this->AllowFallingDestroy)
			.Process(this->FallingDestroyHeight)
			.Process(this->LinearSpeed)
			.Process(this->HasLinearSpeed)
			.Process(this->RandomSpeedMin).Process(this->RandomSpeedMax)
			.Process(this->MaxSpeed)
			.Process(this->MinSpeed)
			.Process(this->Acceleration)
			.Process(this->SpeedEndOnReach);
		return stream.Success();
	}

	virtual bool Load(ExStreamReader& stream, bool registerForChange) override
	{
		EffectData::Load(stream, registerForChange);
		return this->Serialize(stream);
	}
	virtual bool Save(ExStreamWriter& stream) const override
	{
		EffectData::Save(stream);
		return const_cast<VectorData*>(this)->Serialize(stream);
	}
#pragma endregion
};
