#pragma once
// ============================================================================
// VectorEffect — 统一管线逻辑层
//
// 管线结构（主 Vector 与 Vector.Origin.UseVector 子虚拟圆心完全共用同一套管线）：
//   1. OriginFinder      : ResolveOriginObject / GetTargetPosFromChain / ResolveOriginPoint
//   2. FrameAxesResolver : UpdateFAxis / GetNormalFrameAxes（纯旋转提取，剥离 TurretOffset 平移）
//   3. TargetFinder      : ResolveTargetPoint（TargetFLH + TargetOffset + 死亡停更冻结）
//   4. MotionSolver      : Freeze / Circle / MoveTo / ReachTarget / Speed（纯位移输出，不越权写坐标）
// ============================================================================

#include <string>
#include <vector>

#include <GeneralDefinitions.h>

#include "../EffectScript.h"
#include "VectorData.h"

class VectorEffect : public EffectScript
{
public:
	EFFECT_SCRIPT(Vector);

	static constexpr int MaxUseVectorDepth = 4;

	// ========================================================================
	// 生命周期
	// ========================================================================

	virtual void Awake() override;
	virtual void Destroy() override;
	virtual void Clean() override;
	virtual void OnStart() override;

	void OnTechnoDelete(EventSystem* sender, Event e, void* args)
	{
		if (args == _pLauncher)
			_pLauncher = nullptr;
		if (args == _pSource)
			_pSource = nullptr;
		if (args == _myCachedTarget)
			_myCachedTarget = nullptr;
	}

	// ========================================================================
	// 入口：主宿主调用 GetVectorResult；父 Vector 推进虚拟圆心调用 StepVirtualCenter
	// ========================================================================
	VectorResult GetVectorResult();
	VectorResult StepVirtualCenter(const CoordStruct& virtualPos);

private:
	AttachEffectScript* ResolveOwnerAE();
	CoordStruct GetCurrentPos();
	int GetEffectiveDurationFrames();

	VectorResult ComputeVectorResult();
	void ApplySetToGroundHeight(VectorResult& result);

	// ========================================================================
	// OnStart 初始化子步骤
	// ========================================================================
	void ParseCommon();
	void ParseTargetOffset();
	void ParseOriginOffset();
	void ParseArcParams();
	void ParseSpeed();
	void InitOrigin();
	void LockFacing();
	void InitOriginUseVector();

	// ========================================================================
	// 1. OriginFinder & 2. FrameAxesResolver
	// ========================================================================
	void CacheTargetNow();
	ObjectClass* ResolveOriginObject(VectorData::VectorOrigin origin);
	TechnoClass* FindOriginTechno();
	bool GetTargetPosFromChain(CoordStruct& out, bool preferCache = true);
	static DirStruct GetUnitFacing(TechnoClass* pUnit, bool onTurret);

	struct PoseParams
	{
		TechnoClass* anchor = nullptr;
		bool useUnitPose = false;
		bool onTurret = true;
		bool worldDirect = false;
		DirStruct facing{};
		double tilt = 0.0;
	};
	static CoordStruct ResolveTilting(const CoordStruct& base, CoordStruct flh, PoseParams pose);
	static CoordStruct RotateVectorByUnitPose(TechnoClass* pUnit, bool onTurret, CoordStruct flh);
	bool GetNormalFrameAxes(ObjectClass* pAnchor, bool onTurret,
		CoordStruct& axisF, CoordStruct& axisL, CoordStruct& axisH);

	CoordStruct ResolveOriginTilting(const CoordStruct& base, const CoordStruct& currentPos);
	CoordStruct ResolveOriginPoint(const CoordStruct& currentPos);
	DirStruct UpdateFAxis(const CoordStruct& currentPos, const CoordStruct& startPoint,
		bool hasNormal, double& effectiveFacing);
	void UpdateNormalField(bool hasNormal, double& effectiveFacing, double& effectiveTilt);

	// ========================================================================
	// 3. TargetFinder
	// ========================================================================
	DirStruct GetTargetOffsetConsumerDir(DirStruct fAxisDir);
	CoordStruct ResolveTargetPoint(const CoordStruct& startPoint, DirStruct fAxisDir,
		const CoordStruct& currentPos);

	// ========================================================================
	// 4. 运动求解与公共数学工具
	// ========================================================================
	struct MotionState
	{
		double speed = 0.0;
		double angle = 0.0;
		double circleRadius = 0.0;
		double circleSpeed = 0.0;
		double circleAngle = 0.0;

		double normalRotF = 0.0;
		double normalStepF = 0.0;
		double normalStepL = 0.0;
		double normalStepH = 0.0;
		double normalLissajousF = 0.0;
		double normalLissajousL = 0.0;
		double normalLissajousH = 0.0;
		double normalX = 0.0, normalY = 0.0, normalZ = 1.0;
		double normalWorldX = 0.0, normalWorldY = 0.0, normalWorldZ = 1.0;
		bool normalWorldValid = false;
		CoordStruct normalAxisF{};
		CoordStruct normalAxisL{};
		CoordStruct normalAxisH{};
		double lissajousStep = 0.0;

		double arcHeight = 0.0;
		double arcPeakPercent = 0.5;
		double arcRotation = 0.0;

		double shadowX = 0.0;
		double shadowY = 0.0;
		double shadowZ = 0.0;
		double shadowTraveled = 0.0;
		CoordStruct prevCurvePos{};
		bool prevCurvePosValid = false;

		template <typename T>
		bool Process(T& stream)
		{
			return stream
				.Process(this->speed)
				.Process(this->angle)
				.Process(this->circleRadius)
				.Process(this->circleSpeed)
				.Process(this->circleAngle)
				.Process(this->normalRotF)
				.Process(this->normalStepF)
				.Process(this->normalStepL)
				.Process(this->normalStepH)
				.Process(this->normalLissajousF)
				.Process(this->normalLissajousL)
				.Process(this->normalLissajousH)
				.Process(this->normalX)
				.Process(this->normalY)
				.Process(this->normalZ)
				.Process(this->normalWorldX)
				.Process(this->normalWorldY)
				.Process(this->normalWorldZ)
				.Process(this->normalWorldValid)
				.Process(this->normalAxisF)
				.Process(this->normalAxisL)
				.Process(this->normalAxisH)
				.Process(this->lissajousStep)
				.Process(this->arcHeight)
				.Process(this->arcPeakPercent)
				.Process(this->arcRotation)
				.Process(this->shadowX)
				.Process(this->shadowY)
				.Process(this->shadowZ)
				.Process(this->shadowTraveled)
				.Process(this->prevCurvePos)
				.Process(this->prevCurvePosValid)
				.Success();
		}
	};

public:
	static double CalcArcOffsetAt(double height, double peakPercent, double t);
	struct ArcDelta3D { double x, y, z; };
	static ArcDelta3D RotateArcDelta(const CoordStruct& D, double rotDeg, double arcOffset);

private:
	static double AdvanceShadowToward(MotionState& m, const CoordStruct& target, double step, double& outT);
	CoordStruct ComputeShadowCurveDisp(const CoordStruct& currentPos, const CoordStruct& totalArcSpan, double arcOffset);

	static void RotateNormal3D(double& nx, double& ny, double& nz, double stepF, double stepL, double stepH);
	static double SampleDualRangeDouble(double m1, double M1, double m2, double M2, double fallback = 0.0);
	static int SampleDualRangeInt(double m1, double M1, double m2, double M2, int fallback = 0);
	static double ResolveAngleStep(double perStep, double m1, double M1, double m2, double M2);

	bool ShouldMoveThisFrame() const
	{
		return (_moveFrame % _effectiveTimeStep) == 0;
	}
	void AdvanceFrame()
	{
		_elapsedFrames++;
		_moveFrame++;
	}

	// ========================================================================
	// 运行时状态
	// ========================================================================

	// --- 虚拟圆心（Vector.Origin.UseVector）状态 ---
	bool _isVirtualCenter = false;
	int _useVectorDepth = 0;
	int _overrideDuration = -1;
	int _totalActiveFrames = 0;
	std::string _sectionName{};
	CoordStruct _virtualHostPos{};
	CoordStruct _virtualCenterPos{};
	VectorEffect* _pOriginVector = nullptr;

	// --- 计时/帧 ---
	int _disabledElapsed = 0;
	int _elapsedFrames = 0;
	int _moveFrame = 0;
	int _movementFrames = 0;
	int _effectiveTimeStep = 1;
	int _totalDuration = 0;

	// --- 快照/引用 ---
	CoordStruct _firstFramePos{};
	bool _firstMoveInitialized = false;
	CoordStruct _lastPoint{};
	bool _originPointValid = false;
	CoordStruct _lockedTargetPoint{};
	bool _lockedTargetValid = false;
	ObjectClass* _pLauncher = nullptr;
	ObjectClass* _pSource = nullptr;
	AbstractClass* _myCachedTarget = nullptr;
	CoordStruct _myCachedTargetPos{};
	bool _myCachedTargetValid = false;

	// --- 朝向与偏移 ---
	double _fAxisRad = 0.0;
	DirStruct _fAxisDir{};
	CoordStruct _randomTargetOffset{};
	bool _targetOffsetActive = false;
	CoordStruct _randomOriginOffset{};

	// --- Circle 状态 ---
	CoordStruct _prevCenter{};
	bool _prevCenterValid = false;
	CoordStruct _circlePos{};
	bool _circlePosValid = false;
	bool _circleDynamicSampled = false;
	bool _circleBaseHeightValid = false;
	int _circleBaseHeight = 0;
	bool _hasDynamicOriginZDelta = false;
	int _dynamicOriginZDelta = 0;

	// --- MoveTo 虚拟圆心基准跟随 ---
	CoordStruct _prevMoveToOrigin{};
	bool _prevMoveToOriginValid = false;

	// --- SpeedEndOnReach=no 越过目标锁定方向 ---
	bool _overshootLocked = false;
	double _overshootDirX = 0.0;
	double _overshootDirY = 0.0;
	double _overshootDirZ = 0.0;

	MotionState _motion{};

#pragma region Save/Load
	template <typename T>
	bool Serialize(T& stream)
	{
		stream
			.Process(this->_isVirtualCenter)
			.Process(this->_useVectorDepth)
			.Process(this->_overrideDuration)
			.Process(this->_totalActiveFrames)
			.Process(this->_sectionName)
			.Process(this->_virtualHostPos)
			.Process(this->_virtualCenterPos)
			.Process(this->_disabledElapsed)
			.Process(this->_elapsedFrames)
			.Process(this->_moveFrame)
			.Process(this->_movementFrames)
			.Process(this->_effectiveTimeStep)
			.Process(this->_totalDuration)
			.Process(this->_firstFramePos)
			.Process(this->_firstMoveInitialized)
			.Process(this->_lastPoint)
			.Process(this->_originPointValid)
			.Process(this->_lockedTargetPoint)
			.Process(this->_lockedTargetValid)
			.Process(this->_pLauncher)
			.Process(this->_pSource)
			.Process(this->_myCachedTarget)
			.Process(this->_myCachedTargetPos)
			.Process(this->_myCachedTargetValid)
			.Process(this->_fAxisRad)
			.Process(this->_fAxisDir)
			.Process(this->_randomTargetOffset)
			.Process(this->_targetOffsetActive)
			.Process(this->_randomOriginOffset)
			.Process(this->_prevCenter)
			.Process(this->_prevCenterValid)
			.Process(this->_circlePos)
			.Process(this->_circlePosValid)
			.Process(this->_circleDynamicSampled)
			.Process(this->_circleBaseHeightValid)
			.Process(this->_circleBaseHeight)
			.Process(this->_hasDynamicOriginZDelta)
			.Process(this->_dynamicOriginZDelta)
			.Process(this->_prevMoveToOrigin)
			.Process(this->_prevMoveToOriginValid)
			.Process(this->_overshootLocked)
			.Process(this->_overshootDirX)
			.Process(this->_overshootDirY)
			.Process(this->_overshootDirZ)
			.Process(this->_motion);
		return stream.Success();
	}

public:
	virtual bool Load(ExStreamReader& stream, bool registerForChange) override
	{
		bool ok = EffectScript::Load(stream, registerForChange);
		ok = ok && this->Serialize(stream);
		EventSystems::General.AddHandler(Events::ObjectUnInitEvent, this, &VectorEffect::OnTechnoDelete);
		_pOriginVector = !_children.empty() ? dynamic_cast<VectorEffect*>(_children[0]) : nullptr;
		return ok;
	}
	virtual bool Save(ExStreamWriter& stream) const override
	{
		EffectScript::Save(stream);
		return const_cast<VectorEffect*>(this)->Serialize(stream);
	}
#pragma endregion
};
