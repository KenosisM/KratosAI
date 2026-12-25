#include "../TechnoStatus.h"

#include <AircraftTrackerClass.h>
#include <DisplayClass.h>
#include <FlyLocomotionClass.h>
#include <JumpjetLocomotionClass.h>

#include <Ext/Helper/FLH.h>
#include <Ext/Helper/Physics.h>
#include <Ext/Helper/Weapon.h>
#include <Ext/Helper/Scripts.h>
#include <Ext/ObjectType/AttachEffect.h>

void TechnoStatus::EnsureVectorLocomotor(FootClass* pFoot)
{
	if (!pFoot || _vectorPiggybackedJumpjet || IsAircraft())
		return;

	if (JumpjetLocomotionClass* existingJJ = dynamic_cast<JumpjetLocomotionClass*>(pFoot->Locomotor.get()))
	{
		// 若已有非我方挂载的 Jumpjet（原生 JJ 或外部挂载），不重复包裹
		(void)existingJJ;
		return;
	}

	// 严格对齐 TechnoClass::ImbueLocomotor (0x00710000)：
	// 挂载前先清掉原地面 Locomotor 的路径/目的地占格位与活跃 Track，防止半空残留地面占格
	pFoot->Locomotor->Mark_All_Occupation_Bits(0);
	pFoot->Locomotor->Force_Track(-1, CoordStruct::Empty);
	pTechno->UnmarkAllOccupationBits(pTechno->GetCoords());
	StopVectorUnitMotion(pFoot);

	LocomotionClass::ChangeLocomotorTo(pFoot, LocomotionClass::CLSIDs::Jumpjet);
	_vectorPiggybackedJumpjet = true;

	if (JumpjetLocomotionClass* jjLoco = dynamic_cast<JumpjetLocomotionClass*>(pFoot->Locomotor.get()))
	{
		// 保持 IsMoving = false + Grounded：
		// 1) Process() (0x0054AEC0) 不做自主飞行/摇晃，仅维护图层；
		// 2) 单位中途死亡触发 FootClass::Limbo -> Stop_Moving (0x0054B4D0) 时直接空操作返回，不触发 C4 自毁递归；
		// 3) 置 IsPiggyReady (unknown_91 = 1) 锁定 Is_Ok_To_End (0x0054DB00) 返回 false，
		//    阻止 FootClass::AI (0x004DA500) 在空中提前弹出 Jumpjet，且不影响开火与选中。
		jjLoco->IsMoving = false;
		jjLoco->State = JumpjetLocomotionClass::State::Grounded;
		jjLoco->unknown_91 = 1;
		jjLoco->LocomotionFacing.SetCurrent(pTechno->PrimaryFacing.Current());
		jjLoco->LocomotionFacing.SetDesired(pTechno->PrimaryFacing.Desired());
	}
}

void TechnoStatus::RestoreVectorLocomotor(FootClass* pFoot)
{
	if (!pFoot || !_vectorPiggybackedJumpjet)
		return;

	if (JumpjetLocomotionClass* jjLoco = dynamic_cast<JumpjetLocomotionClass*>(pFoot->Locomotor.get()))
	{
		jjLoco->unknown_91 = 0;
		LocomotionClass::End_Piggyback(pFoot->Locomotor);
	}
	_vectorPiggybackedJumpjet = false;
}

void TechnoStatus::StopVectorUnitMotion(FootClass* pFoot)
{
	if (!pFoot)
		return;

	pFoot->Locomotor->Mark_All_Occupation_Bits(0);
	pTechno->UnmarkAllOccupationBits(pTechno->GetCoords());

	// Rocket / MissileSpawn 为不可框选的子机导弹：保留其 NavCom 免触发 Enter_Idle_Mode 清目标，位置与朝向由帧首/帧尾强制接管
	if (IsRocket() || pTechno->GetTechnoType()->MissileSpawn)
		return;

	// 清除复合移动指令（等价 FootClass::ClearMegaMissionData 0x004DF1A0）与残余路径步，阻断 Attack-Move / Hover 余步继续推进
	pFoot->unknown_int_5C4 = static_cast<int>(Mission::None);
	pFoot->unknown_5C8 = 0;
	pFoot->unknown_5CC = 0;
	pFoot->unknown_bool_5D1 = false;
	pFoot->PathDirections[0] = -1;

	// 预先将 Jumpjet / Fly 的运动标志清零，防止原生 Stop_Moving (0x0054B4D0 / 0x004CCFD0) 反向调用 Move_To / Good_LZ 重开移动或无落点 C4 自毁
	if (JumpjetLocomotionClass* jjLoco = dynamic_cast<JumpjetLocomotionClass*>(pFoot->Locomotor.get()))
	{
		jjLoco->IsMoving = false;
		jjLoco->DestinationCoords = CoordStruct::Empty;
		jjLoco->CurrentSpeed = 0.0;
		jjLoco->MaxSpeed = 0.0;
	}
	else if (FlyLocomotionClass* fLoco = dynamic_cast<FlyLocomotionClass*>(pFoot->Locomotor.get()))
	{
		fLoco->HasMoveOrder = false;
		fLoco->MovingDestination = CoordStruct::Empty;
		fLoco->TargetSpeed = 0.0;
		fLoco->CurrentSpeed = 0.0;
	}

	ForceStopMoving(pFoot);
}

void TechnoStatus::SyncVectorAirTracker(FootClass* pFoot, bool forceRemove)
{
	if (!pFoot)
		return;

	// MapClass::DamageArea (0x00489280) 先扫 AircraftTracker 再扫地面 Cell_Occupier，且对 groups[] 不去重。
	// 因此单位处于 Layer::Ground（已在 Cell_Occupier 链表中）时绝对不能同时留在 AircraftTracker 中，
	// 只有处于非地面层（Layer::Air / Layer::Top）时才登记进 AircraftTracker，并以 LastJumpjetMapCoords 为唯一单实例凭据。
	const bool shouldTrackInAir = !forceRemove && (pTechno->InWhichLayer() != Layer::Ground);
	if (shouldTrackInAir)
	{
		const CellStruct curCell = pTechno->GetMapCoords();
		if (MapClass::Instance->CoordinatesLegal(curCell))
		{
			if (pFoot->LastJumpjetMapCoords == CellStruct::Empty)
			{
				AircraftTrackerClass::Instance->Add_Entry(pFoot);
			}
			else if (pFoot->LastJumpjetMapCoords != curCell)
			{
				AircraftTrackerClass::Instance->Update_Entry(pFoot, pFoot->LastJumpjetMapCoords, curCell);
			}
		}
	}
	else if (pFoot->LastJumpjetMapCoords != CellStruct::Empty)
	{
		AircraftTrackerClass::Instance->Remove_Entry(pFoot);
	}
}

CoordStruct TechnoStatus::RelocateVectorTechno(const CoordStruct& rawTargetPos, bool preserveBridge, bool explicitOnBridge)
{
	const CoordStruct currentPos = pTechno->GetCoords();
	CoordStruct targetPos = rawTargetPos;

	// 越界保护：避免非法格导致 CellClass / Limbo / DamageArea 越界崩溃
	const CellStruct destCell = CellClass::Coord2Cell(targetPos);
	if (!MapClass::Instance->CoordinatesLegal(destCell))
	{
		targetPos.X = currentPos.X;
		targetPos.Y = currentPos.Y;
	}

	const bool onBridge = preserveBridge ? pTechno->OnBridge : explicitOnBridge;

	// 严格遵循引擎原生 5 步重定位契约 (JumpjetLocomotionClass::Process_Crashing 0x0054CA90 / FlyLocomotionClass 0x004CD600)：
	// 1. 按旧 Layer 从 DisplayClass::Layer[] 移除
	// 2. 在旧坐标与旧 InWhichLayer() 下执行 Mark(MARK_UP)，确保离地前从旧地面格 OccupierPtr 干净摘除
	// 3. 更新 OnBridge 与坐标（含 OpenTopped 乘客同步）
	// 4. 在新坐标与新 InWhichLayer() 下执行 Mark(MARK_DOWN)（地面层入新格 OccupierPtr；空中层仅置 IsDown=true 不入地面格）
	// 5. 按新 InWhichLayer() 重新提交到 DisplayClass::Layer[]
	DisplayClass::Instance->Remove(pTechno);
	pTechno->UpdatePlacement(PlacementType::Remove);
	pTechno->OnBridge = onBridge;
	pTechno->SetLocation(targetPos);
	pTechno->UpdatePlacement(PlacementType::Put);
	DisplayClass::Instance->Submit(pTechno);

	if (FootClass* pFoot = abstract_cast<FootClass*>(pTechno))
	{
		SyncVectorAirTracker(pFoot, false);
	}

	return targetPos;
}

void TechnoStatus::VectorCancel()
{
	AbstractClass* savedTarget = pTechno->Target;
	AbstractClass* savedFocus = pTechno->Focus;
	FootClass* pFoot = abstract_cast<FootClass*>(pTechno);

	if (!IsBuilding() && !IsDeadOrInvisible(pTechno) && pFoot)
	{
		pFoot->Locomotor->Unlock();

		// 先摘除旧图层与占格，再通过 End_Piggyback 恢复原地面 Locomotor，随后按恢复后的 Locomotor 重新提交图层与占格
		DisplayClass::Instance->Remove(pTechno);
		pTechno->UpdatePlacement(PlacementType::Remove);
		RestoreVectorLocomotor(pFoot);
		pTechno->UpdatePlacement(PlacementType::Put);
		DisplayClass::Instance->Submit(pTechno);

		// 原生飞行器若仍在空中层则保留其 AircraftTracker 索引，其余地面/坠落单位从 AircraftTracker 摘除
		const bool keepAirTracker = pTechno->GetTechnoType()->ConsideredAircraft
			&& (pTechno->InWhichLayer() != Layer::Ground);
		SyncVectorAirTracker(pFoot, !keepAirTracker);

		if (_lostControl)
		{
			pFoot->ForceMission(Mission::Guard);
		}

		int fallingDestroyHeight = 0;
		if (_vectorAllowFallingDestroy)
		{
			fallingDestroyHeight = _vectorFallingDestroyHeight;
		}
		if (pTechno->IsInAir() && pTechno->GetTechnoType()->ConsideredAircraft)
		{
			FallingExceptAircraft(pTechno, fallingDestroyHeight, false);
		}
		else
		{
			// 已由 5 步重定位原子绑定新格与图层，直接走 FallingDown 判定高空坠落/水面下沉/摔毁，不再调用贴地 Scatter 破坏落点
			FallingDown(pTechno, fallingDestroyHeight, false);
		}
	}
	else
	{
		_vectorPiggybackedJumpjet = false;
	}

	VectorActive = false;
	VectorForced = false;
	VectorPendingFall = false;
	VectorFreezeActive = false;
	_vectorAllowFallingDestroy = false;
	_vectorFallingDestroyHeight = 2 * Unsorted::LevelHeight;
	_vectorHasDesiredFacing = false;
	_vectorDesiredFacing.SetValue(0);
	_sync3DActive = false;
	_sync3DBasisValid = false;
	_vectorDesiredPos = CoordStruct::Empty;
	_vectorLastRevealCell = CellStruct::Empty;
	_vectorResult = {};
	_savedVectorTarget = nullptr;
	_vectorCachedTarget = nullptr;
	_vectorCachedCell = {};
	_vectorCachedCellValid = false;

	if (!IsBuilding() && !IsDeadOrInvisible(pTechno))
	{
		if (savedTarget && !IsDeadOrInvisible(abstract_cast<ObjectClass*>(savedTarget)))
		{
			pTechno->SetTarget(savedTarget);
			pTechno->QueueMission(Mission::Attack, false);
		}
		else if (savedFocus && !IsDeadOrInvisible(abstract_cast<ObjectClass*>(savedFocus)))
		{
			pTechno->SetFocus(savedFocus);
		}
	}
}

void TechnoStatus::OnUpdate_Vector()
{
	if (CaptureByBlackHole || IsBuilding() || IsDeadOrInvisible(pTechno))
		return;

	const bool wasVectorActive = VectorActive;
	const bool wasVectorForced = VectorForced;

	// 纠正上一帧引擎自主运动造成的偏离（仅 Force/Freeze 锁位模式下执行）
	if (wasVectorForced && !_vectorDesiredPos.IsEmpty())
	{
		if (pTechno->GetCoords() != _vectorDesiredPos)
		{
			RelocateVectorTechno(_vectorDesiredPos, true);
		}
	}

	AttachEffect* aem = AEManager();
	if (!aem)
		return;

	_vectorResult = aem->MarginVectorOffset();
	const bool hasActiveVector = _vectorResult.Active || !_vectorResult.MoveDisp.IsEmpty() || _vectorResult.Freeze;

	if (hasActiveVector)
	{
		VectorActive = true;
		VectorForced = _vectorResult.Force || _vectorResult.Freeze;
		VectorFreezeActive = _vectorResult.Freeze;
		VectorPendingFall = false;
		_vectorAllowFallingDestroy = _vectorResult.AllowFallingDestroy;
		_vectorFallingDestroyHeight = _vectorResult.FallingDestroyHeight;

		// 目标保活：
		// 1) 若其他脚本/AE 给单位赋予了新的非空目标，主动采纳新目标而非覆盖回去；
		// 2) 仅在引擎因地面单位被抬离原寻路分区且暂超射程 (TechnoClass::AI 0x006F9E50 -> 0x006FA790) 误清 Target 为空时，
		//    用引擎原生 GetFireErrorWithoutRange 校验旧目标仍合法（未死亡、未隐身、未进载具、未变友军）后优雅恢复。
		if (!wasVectorActive || (pTechno->Target && pTechno->Target != _savedVectorTarget))
		{
			_savedVectorTarget = pTechno->Target;
			if (_savedVectorTarget && abstract_cast<ObjectClass*>(_savedVectorTarget))
			{
				EnsureObjectUnInitRegistered();
			}
		}
		else if (!pTechno->Target && _savedVectorTarget)
		{
			ObjectClass* pTargetObj = abstract_cast<ObjectClass*>(_savedVectorTarget);
			bool canRestore = !(pTargetObj && IsDeadOrInvisible(pTargetObj));
			if (canRestore)
			{
				const int weaponIdx = pTechno->SelectWeapon(_savedVectorTarget);
				const FireError fireErr = pTechno->GetFireErrorWithoutRange(_savedVectorTarget, weaponIdx);
				if (fireErr == FireError::ILLEGAL || fireErr == FireError::CANT)
				{
					canRestore = false;
				}
			}
			if (canRestore)
			{
				pTechno->SetTarget(_savedVectorTarget);
			}
			else
			{
				_savedVectorTarget = nullptr;
			}
		}

		FootClass* pFoot = abstract_cast<FootClass*>(pTechno);
		if (!pFoot || IsDeadOrInvisible(pTechno))
		{
			VectorCancel();
			return;
		}

		if (VectorForced)
		{
			EnsureVectorLocomotor(pFoot);
		}

		const CoordStruct location = pTechno->GetCoords();

		// 立即打断单位自身移动指令（含 Attack-Move、原生 Jumpjet / Fly / Hover / 地面寻路），无视自身移动指令直接遵循 Vector
		StopVectorUnitMotion(pFoot);

		CoordStruct nextPos = (_vectorResult.Freeze && !_vectorResult.FrozenPos.IsEmpty())
			? _vectorResult.FrozenPos
			: (location + _vectorResult.MoveDisp);

		CoordStruct appliedPos = location;
		if (VectorForced)
		{
			appliedPos = RelocateVectorTechno(nextPos, true);
			_vectorDesiredPos = appliedPos;
		}
		else
		{
			_vectorDesiredPos = CoordStruct::Empty;
			if (nextPos != location)
			{
				bool onBridge = pTechno->OnBridge;
				CoordStruct nextCellPos = CoordStruct::Empty;
				const PassError passError = CanMoveTo(location, nextPos, _vectorResult.CanPassBuilding, nextCellPos, onBridge);
				switch (passError)
				{
				case PassError::HITWALL:
				case PassError::HITBUILDING:
				case PassError::UPBRIDEG:
					if (CellClass* pSourceCell = MapClass::Instance->TryGetCellAt(location))
					{
						const CoordStruct cellPos = pSourceCell->GetCoordsWithBridge();
						nextPos.X = cellPos.X;
						nextPos.Y = cellPos.Y;
						if (nextPos.Z < cellPos.Z)
						{
							nextPos.Z = cellPos.Z;
						}
					}
					break;
				case PassError::UNDERGROUND:
				case PassError::DOWNBRIDGE:
					nextPos.Z = nextCellPos.Z;
					break;
				default:
					break;
				}
				appliedPos = RelocateVectorTechno(nextPos, false, onBridge);
			}
		}

		// 仅在所在格变化时揭开黑幕（每格 1 对调用，消除原先每帧无条件 4 次调用的开销）
		const CellStruct revealCell = CellClass::Coord2Cell(appliedPos);
		if (revealCell != _vectorLastRevealCell && MapClass::Instance->CoordinatesLegal(revealCell))
		{
			_vectorLastRevealCell = revealCell;
			MapClass::Instance->RevealArea2(&appliedPos, pTechno->LastSightRange, pTechno->Owner, false, false, false, true, 0);
			MapClass::Instance->RevealArea2(&appliedPos, pTechno->LastSightRange, pTechno->Owner, false, false, false, true, 1);
		}

		if (_vectorResult.AllowCrawl && IsInfantry())
		{
			abstract_cast<InfantryClass*, true>(pTechno)->PlayAnim(Sequence::Crawl);
		}

		// 单位 SyncFacing / SyncFacing3D 朝向同步（同时覆盖原生 Jumpjet、Vector 挂载 Jumpjet、飞机与子机导弹）
		_vectorHasDesiredFacing = false;
		if (_vectorResult.SyncFacing3D && IsBodyVoxel())
		{
			_sync3DActive = true;
			StepSyncFacing3D(appliedPos - location);
		}
		else
		{
			if (_sync3DActive || _sync3DHasOffset)
			{
				_sync3DActive = false;
				_sync3DBasisValid = false;
				DecaySyncFacing3D();
			}
			if (_vectorResult.AllowRotateUnit)
			{
				if (appliedPos.X != location.X || appliedPos.Y != location.Y)
				{
					const DirStruct facingDir = Point2Dir(location, appliedPos);
					_vectorHasDesiredFacing = true;
					_vectorDesiredFacing = facingDir;
					pTechno->PrimaryFacing.SetDesired(facingDir);
					if (JumpjetLocomotionClass* jjLoco = dynamic_cast<JumpjetLocomotionClass*>(pFoot->Locomotor.get()))
					{
						jjLoco->LocomotionFacing.SetDesired(facingDir);
					}
					else if (IsAircraft())
					{
						pTechno->SecondaryFacing.SetDesired(facingDir);
					}
				}
			}
		}
	}
	else if (wasVectorActive)
	{
		// 延后 1 帧判定坠落，等待 Next= 链条衔接
		VectorPendingFall = true;
		VectorActive = false;
		VectorForced = false;
		_vectorHasDesiredFacing = false;
		_sync3DActive = false;
		_sync3DBasisValid = false;
		if (_sync3DHasOffset)
			DecaySyncFacing3D();
	}
	else if (VectorPendingFall)
	{
		VectorCancel();
		VectorPendingFall = false;
		if (_sync3DHasOffset)
			DecaySyncFacing3D();
	}
	else if (_sync3DHasOffset)
	{
		DecaySyncFacing3D();
	}
}

void TechnoStatus::OnUpdateEnd_Vector()
{
	if (IsBuilding() || IsDeadOrInvisible(pTechno))
		return;

	if ((VectorForced || VectorPendingFall) && !_vectorDesiredPos.IsEmpty())
	{
		if (pTechno->GetCoords() != _vectorDesiredPos)
		{
			RelocateVectorTechno(_vectorDesiredPos, true);
		}
	}

	// 帧尾补写期望朝向：防止 RocketLocomotion / AircraftClass 在帧中把 SyncFacing / SyncFacing3D 的朝向改回原目的地
	if (VectorActive && _vectorHasDesiredFacing && !_bodySpinFrozen)
	{
		if (_sync3DActive)
		{
			pTechno->PrimaryFacing.SetCurrent(_vectorDesiredFacing);
		}
		pTechno->PrimaryFacing.SetDesired(_vectorDesiredFacing);
		if (FootClass* pFoot = abstract_cast<FootClass*>(pTechno))
		{
			if (JumpjetLocomotionClass* jjLoco = dynamic_cast<JumpjetLocomotionClass*>(pFoot->Locomotor.get()))
			{
				if (_sync3DActive)
					jjLoco->LocomotionFacing.SetCurrent(_vectorDesiredFacing);
				jjLoco->LocomotionFacing.SetDesired(_vectorDesiredFacing);
			}
			else if (IsAircraft())
			{
				if (_sync3DActive)
					pTechno->SecondaryFacing.SetCurrent(_vectorDesiredFacing);
				pTechno->SecondaryFacing.SetDesired(_vectorDesiredFacing);
			}
		}
	}
}
