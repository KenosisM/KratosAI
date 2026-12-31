#include <GameClasses.h>
#include <BuildingClass.h>
#include <DisplayClass.h>
#include <EventClass.h>
#include <FootClass.h>
#include <InfantryClass.h>
#include <InputManagerClass.h>
#include <MouseClass.h>
#include <cstddef>
#include <Helpers/Macro.h>
#include <map>

#include <Common/EventSystems/EventSystem.h>
#include <Ext/Skill/CommandUI.h>
#include <Ext/Skill/SkillTypeData.h>
#include <Ext/Skill/SkillUI.h>
#include <Ext/Skill/OriginalSidebar.h>
#include <Ext/Skill/SkillStatus.h>
#include <Extension/TechnoExt.h>
#include <Utilities/Macro.h>

namespace
{
	void ClearSkillTypes(EventSystem* sender, Event e, void* args)
	{
		(void)sender;
		(void)e;
		(void)args;
		SkillUIManager::Instance.DetachReferences();
		SkillTypeRegistry::Clear();
		CommandSetRegistry::Clear();
	}

	using SetOwningHouseFn = bool(__thiscall*)(TechnoClass*, HouseClass*, bool);
	std::map<void*, SetOwningHouseFn> OwnerHookOriginals{};

	bool __fastcall SetOwningHouseEvent(TechnoClass* unit, void*,
		HouseClass* newOwner, bool announce)
	{
		if (!unit)
		{
			return false;
		}
		void* vtable = *reinterpret_cast<void***>(unit);
		auto original = OwnerHookOriginals.find(vtable);
		if (original == OwnerHookOriginals.end())
		{
			return false;
		}

		HouseClass* oldOwner = unit->Owner;
		const bool result = original->second(unit, newOwner, announce);
		if (result && unit->Owner != oldOwner)
		{
			if (SkillStatus* status = SkillStatus::From(unit))
			{
				status->OnOwnerChanged(oldOwner, unit->Owner);
			}
			SkillUIManager::NotifyHouseInventoryChanged(oldOwner);
			SkillUIManager::NotifyHouseInventoryChanged(unit->Owner);
			SkillUIManager::EnqueueSkillUiEvent(SkillUiEventType::UnitOwnerChanged,
				unit, oldOwner, unit->Owner);
		}
		return result;
	}
}

void SkillOwnerHook_Install(TechnoClass* unit)
{
	if (!unit)
	{
		return;
	}
	void** vtable = *reinterpret_cast<void***>(unit);
	if (!vtable || OwnerHookOriginals.find(vtable) != OwnerHookOriginals.end())
	{
		return;
	}

	// TechnoClass::SetOwningHouse is the virtual immediately before
	// vt_entry_3D8 in YRpp, i.e. vtable byte offset 0x3D4.
	void** slot = &vtable[0x3D4 / sizeof(void*)];
	SetOwningHouseFn original = reinterpret_cast<SetOwningHouseFn>(*slot);
	if (!original || original == reinterpret_cast<SetOwningHouseFn>(&SetOwningHouseEvent))
	{
		return;
	}

	DWORD oldProtect = 0;
	if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldProtect))
	{
		return;
	}
	OwnerHookOriginals.emplace(vtable, original);
	*slot = reinterpret_cast<void*>(&SetOwningHouseEvent);
	VirtualProtect(slot, sizeof(void*), oldProtect, &oldProtect);
}

class SkillUIHook
{
public:
	SkillUIHook()
	{
		EventSystems::Render.AddHandler(Events::GScreenRenderEvent, SkillUIManager::OnGScreenRender);
		EventSystems::General.AddHandler(Events::ObjectUnInitEvent, SkillUIManager::OnObjectUnInit);
		EventSystems::General.AddHandler(Events::ScenarioClearClassesEvent, ClearSkillTypes);
		EventSystems::SaveLoad.AddHandler(Events::LoadGameEvent, SkillUIManager::OnLoadGame);
	}
};

static SkillUIHook _skillUIHook;

DEFINE_HOOK(0x6A5082, SidebarClass_InitClear_SkillUI, 0x5)
{
	SkillUIManager::Instance.InitClear();
	return 0;
}

DEFINE_HOOK(0x5F44A0, SelectionClass_Deselect_SkillUI, 0xA)
{
	SkillUIManager::NotifySelectionChanged();
	return 0;
}

DEFINE_HOOK(0x5F4520, SelectionClass_Select_SkillUI, 0x6)
{
	SkillUIManager::NotifySelectionChanged();
	return 0;
}

DEFINE_HOOK(0x6A5839, SidebarClass_InitIO_SkillUI, 0x5)
{
	SkillUIManager::Instance.InitIO();
	return 0;
}


// 游戏缓存了“当前悬停 gadget”全局指针 0x8B3E94。动态删除按钮/面板时必须清掉，
// 否则下一次 GadgetClass::Input 会访问已释放对象。
DEFINE_HOOK_AGAIN(0x4E13B2, GadgetClass_DTOR_ClearCurrentOverGadget_SkillUI, 0x6)
DEFINE_HOOK(0x4E1A84, GadgetClass_DTOR_ClearCurrentOverGadget_SkillUI, 0x6)
{
	GadgetClass* const pThis = (R->Origin() == 0x4E1A84)
		? R->ESI<GadgetClass*>()
		: R->ECX<GadgetClass*>();

	GadgetClass*& current = Make_Global<GadgetClass*>(0x8B3E94);
	if (current == pThis)
	{
		current = nullptr;
	}
	SkillUIManager::Instance.ClearCurrentGadget(pThis);
	return 0;
}
DEFINE_HOOK(0x4AE51E, DisplayClass_GetToolTip_SkillUI, 0x6)
{
	enum { ApplyToolTip = 0x4AE69D };

	SkillButton* button = SkillUIManager::Instance.GetCurrentButton();
	if (button && button->Button && !button->SidebarSurface)
	{
		R->EAX(reinterpret_cast<unsigned int>(button->GetTooltipText()));
		return ApplyToolTip;
	}

	if (SkillUIManager::Instance.IsMouseOver() && !OriginalSidebar::IsCursorOverSidebar())
	{
		R->EAX(0);
		return ApplyToolTip;
	}

	return 0;
}
// ScrollClass::Message_Handler (0x6930A0) -> WM_LBUTTONDOWN branch, immediately
// after Resolve_Point (0x692300) succeeded. Skipping to 0x693408 prevents
// ScrollClass::IsMouseDown ([esi+0x555A]) from being set to 1, so the matching
// WM_LBUTTONUP will NOT call DisplayClass::Mouse_Left_Release (Active_Click move)
// after EndTargeting() / EndPlacement() resets Targeting on button press.
DEFINE_HOOK(0x69317D, ScrollClass_WM_LButtonDown_SkillUI, 0x8)
{
	enum { BreakSwitch = 0x693408 };

	if (SkillUIManager::Instance.IsMouseOver())
	{
		return BreakSwitch;
	}

	if (SkillUIManager::Instance.IsTargeting())
	{
		const CellStruct cell = R->Stack<CellStruct>(0x8);
		ObjectClass* const object = R->Stack<ObjectClass*>(0x2C);
		SkillUIManager::Instance.RecordResolvedTargetingClick(cell, object);
		return BreakSwitch;
	}

	return 0;
}

// ScrollClass::Message_Handler (0x6930A0) -> WM_RBUTTONDOWN branch, right after
// Resolve_Point succeeded. Skipping to 0x693408 when hovering an on-screen
// SkillPanel keeps ScrollClass::IsMouseDown false so nudging or releasing RMB
// off the button never coast-scrolls or runs Unselect_All().
DEFINE_HOOK(0x69330E, ScrollClass_WM_RButtonDown_SkillUI, 0x6)
{
	enum { BreakSwitch = 0x693408 };

	if (SkillUIManager::Instance.IsMouseOver())
	{
		return BreakSwitch;
	}

	return 0;
}

// Keyboard_Process (0x55DEE0) -> `if (plain == KN_ESC) Queue_Options();`.
// Cancel skill targeting / building placement (including Shift-repeat) on ESC
// without opening the pause/options dialog.
DEFINE_HOOK(0x55E07E, KeyboardProcess_EscCancelTargeting_SkillUI, 0x5)
{
	enum { SkipQueueOptions = 0x55E083 };
	static bool swallowNextEscRelease = false;

	const int* const pInput = R->EBP<const int*>();
	const bool isRelease = pInput && ((*pInput & 0x0800) != 0);
	if (isRelease)
	{
		if (swallowNextEscRelease)
		{
			swallowNextEscRelease = false;
			return SkipQueueOptions;
		}
		return 0;
	}

	if (SkillUIManager::Instance.IsTargeting())
	{
		swallowNextEscRelease = true;
		SkillUIManager::Instance.CancelActiveTargetingFromRightClick();
		if (MouseClass* mouse = MouseClass::Instance)
		{
			mouse->UpdateCursor(MouseCursorType::Default, false);
		}
		return SkipQueueOptions;
	}

	swallowNextEscRelease = false;
	return 0;
}

// GScreenClass::Render (0x4F4480) -> immediately after TacticalMap foreground
// and Sidebar blit, BEFORE GScreenClass::Buttons->Draw_All(false), chat messages,
// and tooltips so tactical overlays render beneath UI panels and tooltips.
DEFINE_HOOK(0x4F4547, GScreenClass_Render_BeforeButtons_SkillUI, 0x6)
{
	SkillUIManager::Instance.RenderTacticalOverlays();
	return 0;
}

DEFINE_HOOK(0x4AAE90, DisplayClass_MouseLeftUp_SkillUI, 0x8)
{
	enum { SkipHoverCursor = 0x4AB796 };

	if (SkillUIManager::Instance.IsTargeting())
	{
		return SkipHoverCursor;
	}

	if (SkillUIManager::Instance.IsMouseOver())
	{
		if (MouseClass* mouse = MouseClass::Instance)
		{
			mouse->UpdateCursor(MouseCursorType::Default, false);
		}
		return SkipHoverCursor;
	}

	return 0;
}

DEFINE_HOOK(0x4AB9B0, DisplayClass_MouseLeftRelease_SkillUI, 0x6)
{
	enum { SkipLeftRelease = 0x4AC2A7 };

	GET(DisplayClass*, pThis, ECX);
	const bool targeting = SkillUIManager::Instance.IsTargeting();
	const bool suppressed = SkillUIManager::Instance.ConsumeSuppressClick();
	if (targeting || suppressed)
	{
		if (pThis->DraggingRectangle)
		{
			reinterpret_cast<void(__thiscall*)(DisplayClass*)>(0x4AEAD0)(pThis);
		}
		pThis->unknown_bool_11D0 = false;
		return SkipLeftRelease;
	}

	if (SkillUIManager::Instance.IsMouseOver())
	{
		if (pThis->DraggingRectangle)
		{
			R->Stack<ObjectClass*>(0xC, nullptr);
			R->Stack<Action>(0x10, Action::None);
			return 0;
		}
		pThis->unknown_bool_11D0 = false;
		return SkipLeftRelease;
	}

	return 0;
}

DEFINE_HOOK(0x4AAD30, DisplayClass_MouseRightRelease_SkillUI, 0xA)
{
	enum { SkipRightRelease = 0x4AAE84 };

	if (SkillUIManager::Instance.IsMouseOver()
		|| SkillUIManager::Instance.ConsumeSuppressRightRelease())
	{
		return SkipRightRelease;
	}

	if (SkillUIManager::Instance.IsTargeting())
	{
		SkillUIManager::Instance.CancelActiveTargetingFromRightClick();
		if (MouseClass* mouse = MouseClass::Instance)
		{
			mouse->UpdateCursor(MouseCursorType::Default, false);
		}
		return SkipRightRelease;
	}

	return 0;
}
// EventClass::Execute (0x4C6CB0, prologue `sub esp, 370h` = 6 bytes).
// Cancel pending / channeling skills deterministically on ALL peers when a
// synchronized player mission or unit control event executes, instead of
// mutating simulation state locally inside TechnoClass::ClickedMission.
DEFINE_HOOK(0x4C6CB0, EventClass_Execute_CancelPendingSkill, 0x6)
{
	GET(EventClass*, pEvent, ECX);
	if (!pEvent)
	{
		return 0;
	}

	TechnoClass* techno = nullptr;
	bool isStopIdle = false;
	switch (pEvent->Type)
	{
	case EventType::MEGAMISSION:
		if (pEvent->Data.MegaMission.IsPlanningEvent)
		{
			return 0;
		}
		techno = pEvent->Data.MegaMission.Whom.As_Techno();
		break;
	case EventType::MEGAMISSION_F:
		techno = pEvent->Data.MegaMission.Whom.As_Techno();
		break;
	case EventType::IDLE:
		isStopIdle = true;
		techno = pEvent->Data.Target.Whom.As_Techno();
		break;
	case EventType::SCATTER:
	case EventType::DEPLOY:
		techno = pEvent->Data.Target.Whom.As_Techno();
		break;
	default:
		return 0;
	}

	if (SkillStatus* status = SkillStatus::From(techno))
	{
		if (isStopIdle)
		{
			status->OnStopOrder();
		}
		else
		{
			status->OnNewOrder();
		}
	}
	else if (isStopIdle)
	{
		if (BuildingClass* bld = abstract_cast<BuildingClass*>(techno))
		{
			if (bld->IsAlive && !bld->InLimbo
				&& bld->CurrentMission != Mission::Construction
				&& bld->CurrentMission != Mission::Selling)
			{
				bld->SetTarget(nullptr);
				if (bld->CurrentMission == Mission::Attack
					|| bld->QueuedMission == Mission::Attack)
				{
					bld->QueueMission(Mission::Guard, false);
					bld->NextMission();
				}
			}
		}
	}
	return 0;
}

namespace
{
	static_assert(offsetof(TechnoClass, Passengers) == 0x114,
		"TechnoClass::Passengers offset must match gamemd.exe (0x114)");

	inline TechnoClass* TransportFromPassengers(PassengersClass* cargo)
	{
		return cargo
			? reinterpret_cast<TechnoClass*>(
				reinterpret_cast<uintptr_t>(cargo) - offsetof(TechnoClass, Passengers))
			: nullptr;
	}

	inline bool IsPassengerOf(PassengersClass* cargo, FootClass* candidate)
	{
		if (!cargo || !candidate)
		{
			return false;
		}
		for (const FootClass* p = cargo->FirstPassenger; p;
			p = abstract_cast<FootClass*>(p->NextObject))
		{
			if (p == candidate)
			{
				return true;
			}
		}
		return false;
	}
}

// CargoClass::Attach (0x4733A0, prologue `push esi; mov esi, [esp+8]` = 5 bytes)
DEFINE_HOOK(0x4733A0, PassengersClass_Attach_SkillUI, 0x5)
{
	GET(PassengersClass*, pCargo, ECX);
	GET_STACK(FootClass*, pPassenger, 0x4);
	if (TechnoClass* transport = TransportFromPassengers(pCargo))
	{
		if (pPassenger)
		{
			SkillStatus::OnContainerPassengerAttached(transport, pPassenger);
		}
		SkillUIManager::NotifyContainerMembersChanged(transport);
	}
	return 0;
}

// CargoClass::Detach_Object (0x473438, after `eax != nullptr` check = 6 bytes)
DEFINE_HOOK(0x473438, PassengersClass_DetachFirst_SkillUI, 0x6)
{
	GET(PassengersClass*, pCargo, ECX);
	GET(FootClass*, pPassenger, EAX);
	if (TechnoClass* transport = TransportFromPassengers(pCargo))
	{
		SkillStatus::OnContainerPassengerDetached(transport, pPassenger);
		SkillUIManager::NotifyContainerMembersChanged(transport);
	}
	return 0;
}

// CargoClass::Detach (0x4734B0, prologue `push esi; mov esi, [esp+8]` = 5 bytes)
DEFINE_HOOK(0x4734B0, PassengersClass_DetachSpecific_SkillUI, 0x5)
{
	GET(PassengersClass*, pCargo, ECX);
	GET_STACK(FootClass*, pPassenger, 0x4);
	if (pPassenger && IsPassengerOf(pCargo, pPassenger))
	{
		if (TechnoClass* transport = TransportFromPassengers(pCargo))
		{
			SkillStatus::OnContainerPassengerDetached(transport, pPassenger);
			SkillUIManager::NotifyContainerMembersChanged(transport);
		}
	}
	return 0;
}

// InfantryClass::EnterGarrison (0x52293B, right before `building->Occupants.Add(this)` = 6 bytes)
DEFINE_HOOK(0x52293B, InfantryClass_EnterOccupiable_SkillUI, 0x6)
{
	GET(InfantryClass*, pInfantry, ESI);
	GET(BuildingClass*, pBuilding, EBP);
	if (pBuilding && pInfantry)
	{
		SkillStatus::OnContainerOccupantEntering(pBuilding, pInfantry);
		SkillUIManager::NotifyContainerMembersChanged(pBuilding);
	}
	return 0;
}

// BuildingClass::EvacuateOccupants (0x457DE0 = 6 bytes) & KillOccupants (0x4585C0 = 5 bytes)
DEFINE_HOOK(0x457DE0, BuildingClass_EvacuateOccupants_SkillUI, 0x6)
{
	GET(BuildingClass*, pBuilding, ECX);
	if (pBuilding && pBuilding->Occupants.Count > 0)
	{
		if (SkillStatus* status = SkillStatus::From(pBuilding))
		{
			status->RemoveSkillInstancesByChannelSource(SkillChannelSource::Occupant);
		}
		SkillUIManager::NotifyContainerMembersChanged(pBuilding);
	}
	return 0;
}

DEFINE_HOOK(0x4585C0, BuildingClass_KillOccupants_SkillUI, 0x5)
{
	GET(BuildingClass*, pBuilding, ECX);
	if (pBuilding && pBuilding->Occupants.Count > 0)
	{
		if (SkillStatus* status = SkillStatus::From(pBuilding))
		{
			status->RemoveSkillInstancesByChannelSource(SkillChannelSource::Occupant);
		}
		SkillUIManager::NotifyContainerMembersChanged(pBuilding);
	}
	return 0;
}

// BuildingClass::PointerExpired (0x44EAC2, right before `Occupants.Delete(target)` = 6 bytes)
DEFINE_HOOK(0x44EAC2, BuildingClass_PointerExpired_Occupant_SkillUI, 0x6)
{
	GET(BuildingClass*, pBuilding, ESI);
	GET(AbstractClass*, pExpired, EBP);
	if (pBuilding && pExpired && pBuilding->Occupants.Count > 0)
	{
		for (int i = 0; i < pBuilding->Occupants.Count; ++i)
		{
			InfantryClass* occ = pBuilding->Occupants.Items[i];
			if (occ == pExpired)
			{
				if (SkillStatus* status = SkillStatus::From(pBuilding))
				{
					status->RemoveSkillInstancesBySourceUnit(occ->UniqueID);
				}
				SkillUIManager::NotifyContainerMembersChanged(pBuilding);
				break;
			}
		}
	}
	return 0;
}

// Suppress normalized vanilla OccupyWeapon firing for occupants that use Occupy.Skills:
// 1) BuildingClass::CanOccupyFire (0x458DD0 = 6 bytes) returns false when NO occupant uses native fire.
// 2) BuildingClass::GetWeapon (0x452752 = 6 bytes) returns empty WeaponStruct for skill-based occupants
//    when mixed inside the same building with native-firing occupants.
DEFINE_HOOK(0x458DD0, BuildingClass_CanOccupyFire_SkillUI, 0x6)
{
	enum { ReturnFalse = 0x458DFC };
	GET(BuildingClass*, pBuilding, ECX);
	if (pBuilding && pBuilding->Occupants.Count > 0
		&& !SkillStatus::BuildingHasAnyNativeFireOccupant(pBuilding))
	{
		return ReturnFalse;
	}
	return 0;
}

DEFINE_HOOK(0x452752, BuildingClass_GetOccupyWeapon_SkillUI, 0x6)
{
	enum { ReturnEax = 0x4527BC };
	GET(BuildingClass*, pBuilding, ESI);
	GET(int, occIdx, EAX);
	if (pBuilding && occIdx >= 0 && occIdx < pBuilding->Occupants.Count
		&& SkillStatus::OccupantSuppressesNativeFire(pBuilding, pBuilding->Occupants.Items[occIdx]))
	{
		for (int step = 1; step < pBuilding->Occupants.Count; ++step)
		{
			const int nextIdx = (occIdx + step) % pBuilding->Occupants.Count;
			if (!SkillStatus::OccupantSuppressesNativeFire(pBuilding, pBuilding->Occupants.Items[nextIdx]))
			{
				pBuilding->FiringOccupantIndex = nextIdx;
				R->EAX(nextIdx);
				return 0;
			}
		}
		static WeaponStruct s_EmptyWeapon{};
		R->EAX(reinterpret_cast<DWORD>(&s_EmptyWeapon));
		return ReturnEax;
	}
	return 0;
}

// Reuse native building manual attack command & target cursor for Occupy.Skills:
// 1) BuildingClass::What_Action(ObjectClass*, bool) epilogue at 0x44752C (6 bytes)
DEFINE_HOOK(0x44752C, BuildingClass_WhatActionObject_OccupantSkill, 0x6)
{
	GET(BuildingClass*, pBuilding, ESI);
	GET(ObjectClass*, pObject, EBP);
	GET(Action, currentAction, EBX);
	GET_STACK(bool, disallowForce, 0x24);
	if (pBuilding && pObject && pBuilding->Occupants.Count > 0)
	{
		const bool forceFireKey = SkillInputSnapshot::IsForceFireKeyDownNow();
		const Action next = SkillStatus::EvaluateBuildingOccupantWhatActionObject(
			pBuilding, pObject, disallowForce, currentAction, forceFireKey);
		if (next != currentAction)
		{
			R->EBX(static_cast<DWORD>(next));
		}
	}
	return 0;
}

// 2) BuildingClass::What_Action(Cell const&, bool, bool) epilogue at 0x44776D (5 bytes)
DEFINE_HOOK(0x44776D, BuildingClass_WhatActionCell_OccupantSkill, 0x5)
{
	GET(BuildingClass*, pBuilding, ESI);
	GET(Action, currentAction, EBX);
	GET_STACK(const CellStruct*, pCell, 0x1C);
	GET_STACK(bool, disallowForce, 0x24);
	if (pBuilding && pCell && pBuilding->Occupants.Count > 0)
	{
		const bool forceFireKey = SkillInputSnapshot::IsForceFireKeyDownNow();
		const Action next = SkillStatus::EvaluateBuildingOccupantWhatActionCell(
			pBuilding, *pCell, disallowForce, currentAction, forceFireKey);
		if (next != currentAction)
		{
			R->EBX(static_cast<DWORD>(next));
		}
	}
	return 0;
}

// 3) TechnoClass::In_Range(AbstractClass*, int) epilogue at 0x6F78BD (6 bytes)
//    Ensures DisplayClass::IsCloseEnoughToAttack shows the in-range attack cursor.
DEFINE_HOOK(0x6F78BD, TechnoClass_InRange_OccupantSkill, 0x6)
{
	if (!R->AL())
	{
		GET(TechnoClass*, pThis, ESI);
		GET(AbstractClass*, pTarget, EBX);
		if (BuildingClass* pBuilding = abstract_cast<BuildingClass*>(pThis))
		{
			if (pBuilding->Occupants.Count > 0
				&& SkillStatus::CanAnyOccupantSkillEngage(pBuilding, pTarget, true, true))
			{
				R->AL(1);
			}
		}
	}
	return 0;
}

// 4) BuildingClass::Can_Fire (0x447F10 = 5 bytes & 0x447FD9 = 6 bytes):
//    Returns FireError::BUSY while any Occupy.Skill can engage TarCom so native
//    BuildingClass::Mission_Attack retains TarCom without firing vanilla weapons.
DEFINE_HOOK(0x447F10, BuildingClass_CanFire_PureOccupantSkill, 0x5)
{
	enum { ReturnRet0C = 0x448062 };
	GET(BuildingClass*, pBuilding, ECX);
	if (pBuilding && pBuilding->Occupants.Count > 0
		&& !SkillStatus::BuildingHasAnyNativeFireOccupant(pBuilding)
		&& SkillStatus::BuildingHasAnyOccupantSkill(pBuilding))
	{
		GET_STACK(AbstractClass*, pTarget, 0x4);
		GET_STACK(bool, checkRange, 0xC);
		const FireError err = SkillStatus::EvaluateBuildingOccupantSkillCanFire(
			pBuilding, pTarget, checkRange);
		R->EAX(static_cast<DWORD>(err));
		return ReturnRet0C;
	}
	return 0;
}

DEFINE_HOOK(0x447FD9, BuildingClass_CanFire_MixedOccupantSkill, 0x6)
{
	GET(FireError, err, EAX);
	if (err == FireError::ILLEGAL || err == FireError::CANT
		|| err == FireError::RANGE || err == FireError::AMMO)
	{
		GET(BuildingClass*, pBuilding, ESI);
		GET(AbstractClass*, pTarget, EDI);
		GET_STACK(bool, checkRange, 0x18);
		if (pBuilding && pBuilding->Occupants.Count > 0
			&& SkillStatus::BuildingHasAnyOccupantSkill(pBuilding)
			&& SkillStatus::EvaluateBuildingOccupantSkillCanFire(
				pBuilding, pTarget, checkRange) == FireError::BUSY)
		{
			R->EAX(static_cast<DWORD>(FireError::BUSY));
		}
	}
	return 0;
}

// 5) BuildingClass::Is_Weapon_Equipped (0x458DB0, prologue `push esi; mov esi, ecx; mov eax, [esi]` = 5 bytes):
//    Allows multi-selection Best_Selected_Object, Mission_Guard, and AI threat checks to recognize
//    buildings armed via Occupy.Skills even when CanOccupyFire is suppressed.
DEFINE_HOOK(0x458DB0, BuildingClass_IsWeaponEquipped_OccupantSkill, 0x5)
{
	enum { ReturnAl = 0x458DC2 };
	GET(BuildingClass*, pBuilding, ECX);
	if (pBuilding && pBuilding->Occupants.Count > 0
		&& SkillStatus::BuildingHasAnyOccupantSkill(pBuilding))
	{
		R->AL(1);
		return ReturnAl;
	}
	return 0;
}

// 6) TechnoClass::Can_Player_Fire (0x7010D0, prologue `push esi; mov esi, ecx; mov al, [esi+1C8h]` = 9 bytes):
//    Enables Stop (`S` hotkey -> EventType::IDLE) on player-controlled buildings armed via Occupy.Skills.
DEFINE_HOOK(0x7010D0, TechnoClass_CanPlayerFire_OccupantSkill, 0x9)
{
	enum { ReturnAl = 0x701114 };
	GET(TechnoClass*, pThis, ECX);
	if (BuildingClass* pBuilding = abstract_cast<BuildingClass*>(pThis))
	{
		if (pBuilding->Occupants.Count > 0
			&& !pBuilding->Deactivated
			&& pBuilding->Owner
			&& pBuilding->Owner->IsControlledByCurrentPlayer()
			&& !pBuilding->IsUnderEMP()
			&& SkillStatus::BuildingHasAnyOccupantSkill(pBuilding))
		{
			R->AL(1);
			return ReturnAl;
		}
	}
	return 0;
}

// ----------------------------------------------------------------------------
// Real-time House Inventory & Building Upgrade Prerequisite Refresh Hooks
// ----------------------------------------------------------------------------

// HouseClass::AddTracking / Tracking_Add (0x4FF700, 6 bytes: `push ebx; push esi; mov esi, [esp+0Ch]`)
// Fires whenever Owned*Types (CountOwnedNow) increments for any techno.
DEFINE_HOOK(0x4FF700, HouseClass_AddTracking_SkillUI, 0x6)
{
	GET(HouseClass*, pHouse, ECX);
	SkillUIManager::NotifyHouseInventoryChanged(pHouse);
	return 0;
}

// HouseClass::RemoveTracking / Tracking_Remove (0x4FF550, 5 bytes: `push esi; mov esi, [esp+8]`)
// Fires whenever Owned*Types (CountOwnedNow) decrements for any techno.
DEFINE_HOOK(0x4FF550, HouseClass_RemoveTracking_SkillUI, 0x5)
{
	GET(HouseClass*, pHouse, ECX);
	SkillUIManager::NotifyHouseInventoryChanged(pHouse);
	return 0;
}

// HouseClass::RegisterGain / Tracking_Active_Add (0x502A80, 8 bytes: `sub esp, 10h; push esi; mov esi, [esp+18h]`)
// Fires inside TechnoClass::Unlimbo / SetOwningHouse whenever Active*Types (CountOwnedAndPresent) increments.
DEFINE_HOOK(0x502A80, HouseClass_RegisterGain_SkillUI, 0x8)
{
	GET(HouseClass*, pHouse, ECX);
	SkillUIManager::NotifyHouseInventoryChanged(pHouse);
	return 0;
}

// HouseClass::RegisterLoss / Tracking_Active_Remove (0x5025F0, 5 bytes: `sub esp, 14h; push ebx; push esi`)
// Fires inside TechnoClass::Limbo / SetOwningHouse whenever Active*Types (CountOwnedAndPresent) decrements.
DEFINE_HOOK(0x5025F0, HouseClass_RegisterLoss_SkillUI, 0x5)
{
	GET(HouseClass*, pHouse, ECX);
	SkillUIManager::NotifyHouseInventoryChanged(pHouse);
	return 0;
}

// BuildingClass::Unlimbo power-up upgrade attachment (0x4409E2, 7 bytes: `mov [edi+eax*4+5E8h], ecx`)
// Power-up upgrades attach to `building->Upgrades` and immediately Delete_Me() before BASECLASS::Unlimbo.
DEFINE_HOOK(0x4409E2, BuildingClass_Unlimbo_AttachUpgrade_SkillUI, 0x7)
{
	GET(BuildingClass*, pCoreBuilding, EDI);
	if (pCoreBuilding && pCoreBuilding->Owner)
	{
		SkillUIManager::NotifyHouseInventoryChanged(pCoreBuilding->Owner);
	}
	return 0;
}

// BuildingClass::Remove_Upgrade (0x451690, 10 bytes: `push ebx; push esi; mov esi, ecx; mov al, [esi+702h]`)
DEFINE_HOOK(0x451690, BuildingClass_RemoveUpgrade_SkillUI, 0xA)
{
	GET(BuildingClass*, pCoreBuilding, ECX);
	if (pCoreBuilding && pCoreBuilding->Owner)
	{
		SkillUIManager::NotifyHouseInventoryChanged(pCoreBuilding->Owner);
	}
	return 0;
}

// Prevent vanilla SuperWeapon SuperAnim startup/ticks from overriding buildings
// whose SuperAnim slots are actively driven by a Kratos building skill.
// 1) BuildingClass::Grand_Opening (0x4463F0, 6 bytes: `mov eax, [ebp+520h]`)
DEFINE_HOOK(0x4463F0, BuildingClass_GrandOpening_SkillSuperAnim, 0x6)
{
	enum { SkipVanillaSuperAnim = 0x446580 };
	GET(BuildingClass*, pBuilding, EBP);
	if (pBuilding && SkillStatus::BuildingControlsSuperAnim(pBuilding))
	{
		return SkipVanillaSuperAnim;
	}
	return 0;
}

// 2) BuildingClass::UpdateAnimations / Animation_AI (0x450F9E, 6 bytes: `mov eax, [esi+520h]`)
DEFINE_HOOK(0x450F9E, BuildingClass_UpdateAnimations_SkillSuperAnim, 0x6)
{
	enum { SkipVanillaSuperAnim = 0x451145 };
	GET(BuildingClass*, pBuilding, ESI);
	if (pBuilding && SkillStatus::BuildingControlsSuperAnim(pBuilding))
	{
		return SkipVanillaSuperAnim;
	}
	return 0;
}
