#include "InfoEffect.h"

#include <JumpjetLocomotionClass.h>

#include <Extension/WarheadTypeExt.h>

#include <Ext/Helper/FLH.h>
#include <Ext/Helper/Scripts.h>
#include <Ext/Helper/Status.h>

#include <Ext/Common/PrintTextManager.h>

#include "CounterEffect.h"
#include "../AttachEffectScript.h"

void InfoEffect::UpdateLocationOffset(CoordStruct offset)
{
	_offset = offset;
}

void InfoEffect::OnGScreenRenderEnd(CoordStruct location)
{
	if (!pObject->InLimbo)
	{
		AttachEffect* aem = AE->AEManager;
		HouseClass* pHouse = AE->pSourceHouse;
		ColorStruct houseColor = pHouse != nullptr ? pHouse->LaserColor : Colors::Empty;
		bool isPlayerControl = pHouse != nullptr && pHouse->IsInPlayerControl;
		bool isSelected = pObject->IsSelected;

		CoordStruct sourcePos = location;
		sourcePos += _offset;
		Point2D pos = ToClientPos(sourcePos);

		// 统一读取 AE 状态信息；世界内与按钮共用同一份
		const Snapshot snapshot = Resolve(aem, *Data);
		const bool showDuration = Data->Duration.Mode != InfoMode::NONE
			&& (Data->Duration.ShowEnemy || isPlayerControl)
			&& (!Data->Duration.OnlySelected || isSelected);
		const bool showInitDelay = Data->InitDelay.Mode != InfoMode::NONE
			&& (Data->InitDelay.ShowEnemy || isPlayerControl)
			&& (!Data->InitDelay.OnlySelected || isSelected);
		const bool showCounter = Data->Counter.Mode != InfoMode::NONE
			&& (Data->Counter.ShowEnemy || isPlayerControl)
			&& (!Data->Counter.OnlySelected || isSelected);
		if (showDuration && snapshot.HasClock)
		{
			PrintInfoNumber(snapshot.ClockRemain, houseColor, pos, Data->Duration);
		}
		if (showInitDelay && snapshot.HasInitDelay)
		{
			PrintInfoNumber(snapshot.InitDelay, houseColor, pos, Data->InitDelay);
		}
		if (showCounter && snapshot.HasCounter)
		{
			PrintInfoNumber(static_cast<int>(snapshot.Counter), houseColor, pos, Data->Counter);
		}

		// 不需要遍历AE清单，可以直接从AE管理器获得的信息
		// 显示Delay
		if (Data->Delay.Mode != InfoMode::NONE && IsNotNone(Data->Delay.Watch) && (Data->Delay.ShowEnemy || isPlayerControl) && (!Data->Delay.OnlySelected || isSelected))
		{
			int delay = -1;
			auto it = aem->DisableDelayTimers.find(Data->Delay.Watch);
			if (it != aem->DisableDelayTimers.end())
			{
				TimerStruct timer = it->second;
				if (timer.InProgress())
				{
					delay = timer.GetTimeLeft();
				}
			}
			if (delay > -1)
			{
				// 显示delay
				PrintInfoNumber(delay, houseColor, pos, Data->Delay);
			}
		}
		// 显示Stack
		if (Data->Stack.Mode != InfoMode::NONE
			&& (Data->Stack.ShowEnemy || isPlayerControl)
			&& (!Data->Stack.OnlySelected || isSelected)
			&& snapshot.HasStack)
		{
			PrintInfoNumber(snapshot.Stack, houseColor, pos, Data->Stack);
		}

		// 显示附着对象的信息
		RectangleStruct bounds = DSurface::Temp->GetRect();
		bounds.Height -= 34;

		// 显示单位信息
		if (pTechno)
		{
			// 显示血量
			if (Data->Health.Mode != InfoMode::NONE && (Data->Health.ShowEnemy || isPlayerControl) && (!Data->Health.OnlySelected || isSelected))
			{
				int health = -1;
				if ((health = pTechno->Health) > 0)
				{
					PrintInfoNumber(health, houseColor, pos, Data->Health);
				}
			}
			// 显示弹药
			if (Data->Ammo.Mode != InfoMode::NONE && (Data->Ammo.ShowEnemy || isPlayerControl) && (!Data->Ammo.OnlySelected || isSelected))
			{
				int ammo = -1;
				if (pTechno->GetTechnoType()->Ammo > 0)
				{
					ammo = pTechno->Ammo;
				}
				if (ammo > 0)
				{
					PrintInfoNumber(ammo, houseColor, pos, Data->Ammo);
				}
			}
			// 显示装填时间
			if (Data->Reload.Mode != InfoMode::NONE && (Data->Reload.ShowEnemy || isPlayerControl) && (!Data->Reload.OnlySelected || isSelected))
			{
				int delay = -1;
				TimerStruct timer = pTechno->ReloadTimer;
				if (timer.InProgress())
				{
					delay = timer.GetTimeLeft();
				}
				if (delay > -1)
				{
					PrintInfoNumber(delay, houseColor, pos, Data->Ammo);
				}
			}
			// 显示ROF时间
			if (Data->ROF.Mode != InfoMode::NONE && (Data->ROF.ShowEnemy || isPlayerControl) && (!Data->ROF.OnlySelected || isSelected))
			{
				int delay = -1;
				TimerStruct timer = pTechno->ROFTimer;
				if (timer.InProgress())
				{
					delay = timer.GetTimeLeft();
				}
				if (delay > -1)
				{
					PrintInfoNumber(delay, houseColor, pos, Data->Ammo);
				}
			}

			// 写字
			// 显示Armor
			if (Data->Armor.Mode != InfoMode::NONE && (Data->Armor.ShowEnemy || isPlayerControl) && (!Data->Armor.OnlySelected || isSelected))
			{
				Armor armor = pObject->GetType()->Armor;
				std::string armorName = WarheadTypeExt::TypeData::GetArmorName(armor);
				PrintInfoText(armorName, houseColor, pos, Data->Armor);
			}
			// 显示Mission
			if (Data->Mission.Mode != InfoMode::NONE && (Data->Mission.ShowEnemy || isPlayerControl) && (!Data->Mission.OnlySelected || isSelected))
			{
				Mission mission = pObject->GetCurrentMission();
				std::string text = std::to_string((int)mission);
				for (auto it : MissionTypeStrings)
				{
					if (it.second == mission)
					{
						text = it.first;
						break;
					}
				}
				PrintInfoText(text, houseColor, pos, Data->Mission);
			}

			// 画线
			// 显示移动目标连线
			if (Data->Dest.Mode != InfoMode::NONE && (Data->Dest.ShowEnemy || isPlayerControl) && (!Data->Dest.OnlySelected || isSelected))
			{
				AbstractClass* pDest = nullptr;
				if (IsFoot() && (pDest = abstract_cast<FootClass*, true>(pTechno)->Destination) != nullptr)
				{
					CoordStruct targetPos = pDest->GetCoords();
					DrawDashedLine(DSurface::Temp, pos, ToClientPos(targetPos), Data->Dest.Color, bounds);
				}
			}
			// 显示单位朝向
			if (Data->BodyDir.Mode != InfoMode::NONE && (Data->BodyDir.ShowEnemy || isPlayerControl) && (!Data->BodyDir.OnlySelected || isSelected))
			{
				DirStruct dir = pTechno->PrimaryFacing.Current();
				DirStruct toDir = pTechno->PrimaryFacing.Desired();
				if (pTechno->GetTechnoType()->Locomotor == LocomotionClass::CLSIDs::Jumpjet)
				{
					FootClass* pFoot = abstract_cast<FootClass*, true>(pTechno);
					if (JumpjetLocomotionClass* jjLoco = dynamic_cast<JumpjetLocomotionClass*>(pFoot->Locomotor.get()))
					{
						dir = jjLoco->LocomotionFacing.Current();
						toDir = jjLoco->LocomotionFacing.Desired();
					}
				}
				CoordStruct flh{ 1024, 0, 0 };
				CoordStruct targetPos = GetFLHAbsoluteCoords(sourcePos, flh, dir);
				DrawLine(DSurface::Temp, pos, ToClientPos(targetPos), Data->BodyDir.Color, bounds);
				if (toDir != dir)
				{
					CoordStruct targetToPos = GetFLHAbsoluteCoords(sourcePos, flh, toDir);
					DrawDashedLine(DSurface::Temp, pos, ToClientPos(targetToPos), Data->BodyDir.Color, bounds);
				}
			}
			// 显示单位炮塔朝向
			if (Data->TurretDir.Mode != InfoMode::NONE && (Data->TurretDir.ShowEnemy || isPlayerControl) && (!Data->TurretDir.OnlySelected || isSelected))
			{
				DirStruct dir = pTechno->TurretFacing().Current();
				DirStruct toDir = pTechno->TurretFacing().Desired();
				CoordStruct flh{ 1024, 0, 0 };
				CoordStruct targetPos = GetFLHAbsoluteCoords(sourcePos, flh, dir);
				DrawLine(DSurface::Temp, pos, ToClientPos(targetPos), Data->TurretDir.Color, bounds);
				if (toDir != dir)
				{
					CoordStruct targetToPos = GetFLHAbsoluteCoords(sourcePos, flh, toDir);
					DrawDashedLine(DSurface::Temp, pos, ToClientPos(targetToPos), Data->BodyDir.Color, bounds);
				}
			}
		}

		// 写字
		// 显示ID
		if (Data->ID.Mode != InfoMode::NONE && (Data->ID.ShowEnemy || isPlayerControl) && (!Data->ID.OnlySelected || isSelected))
		{
			std::string id = pObject->GetType()->ID;
			PrintInfoText(id, houseColor, pos, Data->ID);
		}

		// 画线
		// 显示目标连线
		if (Data->Target.Mode != InfoMode::NONE && (Data->Target.ShowEnemy || isPlayerControl) && (!Data->Target.OnlySelected || isSelected))
		{
			AbstractClass* pTarget = nullptr;
			if (pTechno)
			{
				pTarget = pTechno->Target;
			}
			else if (pBullet)
			{
				pTarget = pBullet->Target;
			}
			if (pTarget)
			{
				CoordStruct sourceLocation = location;
				if (pTechno)
				{
					int weaponIdx = pTechno->SelectWeapon(pTarget);
					sourceLocation = pTechno->GetFLH(weaponIdx, CoordStruct::Empty);
				}
				CoordStruct targetLocation = pTarget->GetCoords();
				DrawTargetLaser(DSurface::Temp, sourceLocation, targetLocation, Data->Target.Color, bounds);
				if (Data->Target.Mode == InfoMode::TEXT && pTarget->AbstractFlags & AbstractFlags::Object)
				{
					Point2D targetPos = ToClientPos(targetLocation);
					std::string id = abstract_cast<ObjectClass*, true>(pTarget)->GetType()->ID;
					PrintInfoText(id, Data->Target.Color, targetPos, Data->Target);
				}
			}
		}

		// 显示单位位置
		if (Data->Location.Mode != InfoMode::NONE && (Data->Location.ShowEnemy || isPlayerControl) && (!Data->Location.OnlySelected || isSelected))
		{
			DrawCrosshair(DSurface::Temp, sourcePos, 128, Data->Location.Color, bounds, false);
		}
		// 显示单位所在的格子
		if (Data->Cell.Mode != InfoMode::NONE && (Data->Cell.ShowEnemy || isPlayerControl) && (!Data->Cell.OnlySelected || isSelected))
		{
			if (CellClass* pCell = MapClass::Instance()->TryGetCellAt(sourcePos))
			{
				CoordStruct targetPos = pCell->GetCoordsWithBridge();
				DrawCell(DSurface::Temp, targetPos, Data->Cell.Color, bounds, false);
				DrawLine(DSurface::Temp, pos, ToClientPos(targetPos), Data->Cell.Color, bounds);
				if (sourcePos.Z != targetPos.Z)
				{
					CoordStruct pos2 = sourcePos;
					pos2.Z = targetPos.Z;
					// 单位坐标和地面映射位置
					DrawDashedLine(DSurface::Temp, pos, ToClientPos(pos2), Data->Cell.Color, bounds);
					// 单位坐标地面映射和格子的差
					DrawDashedLine(DSurface::Temp, ToClientPos(targetPos), ToClientPos(pos2), Data->Cell.Color, bounds);
				}
			}
		}
		// 显示阴影位置
		if (Data->Shadow.Mode != InfoMode::NONE && (Data->Shadow.ShowEnemy || isPlayerControl) && (!Data->Shadow.OnlySelected || isSelected))
		{
			CoordStruct shadowPos = sourcePos;
			if (CellClass* pCell = MapClass::Instance()->TryGetCellAt(sourcePos))
			{
				CoordStruct targetPos = pCell->GetCoordsWithBridge();
				shadowPos.Z = targetPos.Z;
			}
			Point2D pos2 = ToClientPos(shadowPos);
			// 使用SHP绘制阴影位置
			if (Data->Shadow.UseSHP)
			{
				if (SHPStruct* pCustomSHP = FileSystem::LoadSHPFile(Data->Shadow.SHPFileName.c_str()))
				{
					// 显示对应的帧
					DSurface::Temp->DrawSHP(FileSystem::PALETTE_PAL.get(), pCustomSHP, Data->Shadow.ZeroFrameIndex, &pos2, &bounds);
				}
			}
			else if (Data->Shadow.Color)
			{
				DrawCrosshair(DSurface::Temp, shadowPos, 128, Data->Shadow.Color, bounds, false);
			}
			// 绘制线条
			if (Data->Shadow.Color)
			{
				DrawDashedLine(DSurface::Temp, pos, pos2, Data->Shadow.Color, bounds);
			}
		}
	}
}

InfoEffect::Snapshot InfoEffect::Resolve(AttachEffect* aem, const InfoData& data)
{
	Snapshot result{};
	if (!aem)
	{
		return result;
	}
	auto nameEquals = [](const std::string& a, const std::string& b)
	{
		return a.size() == b.size()
			&& std::equal(a.begin(), a.end(), b.begin(),
				[](char x, char y) { return std::toupper(static_cast<unsigned char>(x))
					== std::toupper(static_cast<unsigned char>(y)); });
	};
	if (data.Counter.Mode != InfoMode::NONE && IsNotNone(data.Counter.Watch))
	{
		aem->ForeachChild([&](Component* child)
			{
				if (result.HasCounter)
				{
					return;
				}
				AttachEffectScript* ae = dynamic_cast<AttachEffectScript*>(child);
				if (!ae || !nameEquals(ae->AEData.Name, data.Counter.Watch)
					|| !ae->AEData.Counter.Enable)
				{
					return;
				}
				ae->ForeachChild([&](Component* cc)
					{
						if (CounterEffect* counter = dynamic_cast<CounterEffect*>(cc))
						{
							result.HasCounter = true;
							result.Counter = counter->CountNum;
							counter->Break();
						}
					});
				if (result.HasCounter)
				{
					ae->Break();
				}
			});
	}
	if (data.InitDelay.Mode != InfoMode::NONE && IsNotNone(data.InitDelay.Watch))
	{
		const std::string watch = data.InitDelay.Watch;
		aem->ForeachChild([&](Component* child)
			{
				AttachEffectScript* ae = dynamic_cast<AttachEffectScript*>(child);
				if (!ae || !nameEquals(ae->AEData.Name, watch))
				{
					return;
				}
				int remain = -1;
				if (!ae->TryGetInitDelayTimeLeft(remain))
				{
					return;
				}
				switch (data.InitDelay.Sort)
				{
				case SortType::MIN:
					if (!result.HasInitDelay || remain < result.InitDelay) { result.HasInitDelay = true; result.InitDelay = remain; }
					break;
				case SortType::MAX:
					if (!result.HasInitDelay || remain > result.InitDelay) { result.HasInitDelay = true; result.InitDelay = remain; }
					break;
				default:
					if (!result.HasInitDelay) { result.HasInitDelay = true; result.InitDelay = remain; }
					break;
				}
			});
	}
	if (data.Stack.Mode != InfoMode::NONE && IsNotNone(data.Stack.Watch))
	{
		auto it = aem->AEStacks.find(data.Stack.Watch);
		if (it != aem->AEStacks.end())
		{
			result.HasStack = true;
			result.Stack = it->second;
		}
	}
	if (data.Duration.Mode != InfoMode::NONE && IsNotNone(data.Duration.Watch))
	{
		const std::string watch = data.Duration.Watch;
		aem->ForeachChild([&](Component* child)
			{
				AttachEffectScript* ae = dynamic_cast<AttachEffectScript*>(child);
				if (!ae || !nameEquals(ae->AEData.Name, watch))
				{
					return;
				}
				int remain = -1;
				if (!ae->TryGetDurationTimeLeft(remain))
				{
					return;
				}
				const int total = ae->GetDurationTotal();
				if (total <= 0)
				{
					return;
				}
				if (!result.HasClock)
				{
					result.HasClock = true;
					result.ClockRemain = remain;
					result.ClockDuration = total;
					return;
				}
				switch (data.Duration.Sort)
				{
				case SortType::MIN:
					if (remain < result.ClockRemain) { result.ClockRemain = remain; result.ClockDuration = total; }
					break;
				case SortType::MAX:
					if (remain > result.ClockRemain) { result.ClockRemain = remain; result.ClockDuration = total; }
					break;
				default:
					break;
				}
			});
	}
	return result;
}

void InfoEffect::PrintInfoNumber(int number, ColorStruct houseColor, Point2D location, InfoEntity data,
	DSurface* surface, RectangleStruct* bounds)
{
	// 调整锚点
	Point2D pos = location;
	pos.X += data.PrintOffset.X;
	pos.Y += data.PrintOffset.Y;

	if (!data.UseSHP)
	{
		OffsetAlign(pos, std::to_wstring(number), data);
	}
	DSurface* target = surface ? surface : DSurface::Temp;
	RectangleStruct rect = bounds ? *bounds : target->GetRect();
	PrintTextManager::Print(number, houseColor, data, pos, &rect, target, false);
}

void InfoEffect::PrintInfoText(std::string text, ColorStruct houseColor, Point2D location, InfoEntity data)
{
	// 调整锚点
	Point2D pos = location;
	pos.X += data.PrintOffset.X; // 锚点向右的偏移值
	pos.Y += data.PrintOffset.Y; // 锚点向下的偏移值

	// 修正锚点
	if (!data.UseSHP)
	{
		// 根据对其方式修正锚点
		OffsetAlign(pos, String2WString(text), data);
	}
	PrintTextManager::PrintText(text, houseColor, pos, data);
}

void InfoEffect::OffsetAlign(Point2D& pos, std::wstring text, InfoEntity data)
{
	// 使用文字显示数字，文字的锚点在左上角
	// 重新调整锚点位置，向上抬起半个字的高度
	pos.Y = pos.Y - PrintTextManager::GetFontSize().Y / 2; // 字是20格高，上4中9下7
	// 按照文字对齐方式修正X的偏移值
	RectangleStruct textRect = Drawing::GetTextDimensions(text.c_str(), { 0, 0 }, 0, 2, 0);
	int width = textRect.Width;
	switch (data.Align)
	{
	case PrintTextAlign::CENTER:
		pos.X -= width / 2;
		break;
	case PrintTextAlign::RIGHT:
		pos.X -= width;
		break;
	}
}

