#include <GameClasses.h>
#include <DisplayClass.h>
#include <EventClass.h>
#include <MouseClass.h>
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
	if (button && button->Button)
	{
		R->EAX(reinterpret_cast<unsigned int>(button->GetTooltipText()));
		return ApplyToolTip;
	}

	if (SkillUIManager::Instance.IsMouseOver())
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
	case EventType::SCATTER:
	case EventType::DEPLOY:
		techno = pEvent->Data.Target.Whom.As_Techno();
		break;
	default:
		return 0;
	}

	if (SkillStatus* status = SkillStatus::From(techno))
	{
		status->OnNewOrder();
	}
	return 0;
}
