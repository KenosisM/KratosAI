#include "OriginalSidebar.h"

#include <algorithm>
#include <GameClasses.h>
#include <Helpers/Macro.h>
#include <SidebarClass.h>
#include <ScenarioClass.h>
#include <Surface.h>
#include <WWMouseClass.h>
#include <ToolTipManager.h>
#include <CCToolTip.h>
#include <Utilities/Macro.h>

#include <Ext/Skill/CommandUI.h>
#include <Ext/Skill/SkillUI.h>
#include <Ext/Common/CommonStatus.h>
#include <Ext/Helper/Scripts.h>
#include <Ext/EffectType/AttachEffectScript.h>
#include <Ext/EffectType/Effect/InfoEffect.h>
#include <Extension/TechnoExt.h>
#include <Unsorted.h>
#include <Utilities/Debug.h>

namespace OriginalSidebar
{

	namespace
	{
		std::array<TabState, 4> Tabs{};
		bool SidebarDirty = true;
		bool PendingSidebarBackgroundRedraw = true;
		int LastAnimatedCheckLogicFrame = -1;

		struct SidebarToolTipSnapshot
		{
			bool Active = false;
			unsigned int GadgetID = 0;
			RectangleStruct Dimension{};
			uint64_t TextHash = 0;
		};
		SidebarToolTipSnapshot LastDrawnSidebarToolTip{};

		uint64_t HashWideText(const wchar_t* text)
		{
			uint64_t h = 14695981039346656037ULL;
			if (!text)
			{
				return h;
			}
			while (*text)
			{
				h ^= static_cast<uint64_t>(*text++);
				h *= 1099511628211ULL;
			}
			return h;
		}

		struct CameoGeometry
		{
			int OriginX = 0;
			int OriginY = 0;
			int ColumnPitch = 64;
			int RowPitch = 50;
			int Rows = 1;
		};

		CameoGeometry QueryCameoGeometry()
		{
			const RectangleStruct sidebar = DSurface::SidebarBounds();
			const int side = ScenarioClass::Instance
				? ScenarioClass::Instance->PlayerSideIndex : 1;

			const int engineOriginX = Make_Global<int>(0xB0B4F4);
			const int engineOriginY = Make_Global<int>(0xB0B4F8);
			const int engineColPitch = Make_Global<int>(0xB0B4FC);
			const int engineRowPitch = Make_Global<int>(0xB0B500);
			const int engineAreaHeight = Make_Global<int>(0xB0B504);

			CameoGeometry geom{};
			geom.OriginX = engineOriginX > 0 ? engineOriginX : (sidebar.X + 22);
			geom.OriginY = engineOriginY > 0 ? engineOriginY : (sidebar.Y + 69);
			geom.ColumnPitch = engineColPitch > 0 ? engineColPitch : (side == 0 ? 63 : 64);
			geom.RowPitch = engineRowPitch > 0 ? engineRowPitch : 50;

			if (engineAreaHeight > 0 && geom.RowPitch > 0)
			{
				geom.Rows = std::clamp(engineAreaHeight / geom.RowPitch, 1, 30);
			}
			else
			{
				const int reserved = (side == 0) ? 0x1A : 0x12;
				const int available = sidebar.Y - geom.OriginY - reserved + sidebar.Height - 7;
				geom.Rows = std::clamp(available / geom.RowPitch, 1, 30);
			}
			return geom;
		}

		const CommandSetData* DynamicSetOf(const SkillPanel& panel)
		{
			return panel.Set && (panel.Set->Collector || panel.Set->ShowPassengers)
				? panel.Set : nullptr;
		}

		int ResolveTab(const SkillPanel& panel, const CommandButtonData* button)
		{
			if (button && button->OverrideGoTo >= 0 && button->OverrideGoTo < 4)
			{
				return button->OverrideGoTo;
			}
			const CommandSetData* dynamicSet = DynamicSetOf(panel);
			if (dynamicSet && dynamicSet->OriginalTab >= 0 && dynamicSet->OriginalTab < 4)
			{
				return dynamicSet->OriginalTab;
			}
			const SkillGroupData* group = SkillGroupRegistry::Find(panel.Group);
			if (group && group->OriginalTab >= 0 && group->OriginalTab < 4)
			{
				return group->OriginalTab;
			}
			return 0;
		}

		int VisibleRows()
		{
			return QueryCameoGeometry().Rows;
		}

		void RequestNativeSidebarBackgroundRedraw()
		{
			SidebarDirty = true;
			PendingSidebarBackgroundRedraw = true;
			if (SidebarClass* sidebar = SidebarClass::Instance)
			{
				sidebar->SidebarBackgroundNeedsRedraw = true;
				sidebar->SidebarNeedsRedraw = true;
			}
		}
	}

	int LastRenderedActiveTab = -1;

	void MarkDirty()
	{
		SidebarDirty = true;
		LastAnimatedCheckLogicFrame = -1;
	}

	bool TabOverrideActive(int tab)
	{
		return tab >= 0 && tab < 4 && Tabs[tab].Active;
	}

	void ClearSidebarPanelLayout(const SkillPanel& panel)
	{
		if (panel.Bar)
		{
			panel.Bar->SidebarSurface = false;
			panel.Bar->SetUiHidden(true);
			SkillUIManager::SetGadgetInGScreen(panel.Bar, panel.Bar->InGScreen, false);
		}
		for (SkillButton* button : panel.Buttons)
		{
			if (button)
			{
				button->SidebarSurface = false;
				button->LayoutVisible = false;
				SkillUIManager::SetGadgetInGScreen(button, button->InGScreen, false);
			}
		}
	}

	void SetSidebarBarVisible(const SkillPanel& panel, bool visible)
	{
		if (panel.Bar)
		{
			panel.Bar->SidebarSurface = visible;
			panel.Bar->SetUiHidden(!visible);
			SkillUIManager::SetGadgetInGScreen(panel.Bar, panel.Bar->InGScreen, false);
		}
	}

	void ClearPanelSidebarFlags()
	{
		for (const SkillPanel& panel : SkillUIManager::Instance.GetPanels())
		{
			if (panel.Presentation == SkillPanelPresentation::Sidebar)
			{
				ClearSidebarPanelLayout(panel);
			}
		}
	}

	Slot* SlotAt(int tabIndex, int visibleSlot)
	{
		if (tabIndex < 0 || tabIndex >= 4 || visibleSlot < 0)
		{
			return nullptr;
		}
		const int rows = VisibleRows();
		if (visibleSlot >= rows * 2)
		{
			return nullptr;
		}
		const int slotIndex = Tabs[tabIndex].TopRow * 2 + visibleSlot;
		auto& slots = Tabs[tabIndex].Slots;
		return (slotIndex >= 0 && slotIndex < static_cast<int>(slots.size()))
			? &slots[slotIndex] : nullptr;
	}


	void RefreshLayout()
	{
		LayoutPanels();
	}

	void LayoutPanels()
	{
		if (!SidebarClass::Instance)
		{
			return;
		}

		const int activeTab = SidebarClass::Instance->ActiveTabIndex;
		if (activeTab < 0 || activeTab >= 4)
		{
			return;
		}

		ClearPanelSidebarFlags();

		const auto& slots = Tabs[activeTab].Slots;
		if (slots.empty())
		{
			return;
		}

		const CameoGeometry geom = QueryCameoGeometry();
		Tabs[activeTab].Rect = {
			geom.OriginX,
			geom.OriginY,
			geom.ColumnPitch + 60,
			geom.Rows * geom.RowPitch };
		const RectangleStruct& tabRect = Tabs[activeTab].Rect;

		for (int i = 0; i < static_cast<int>(slots.size()); ++i)
		{
			const Slot& slot = slots[i];
			SkillButton* button = slot.Button;
			if (!button || !button->Button)
			{
				continue;
			}
			SkillPanel* panel = SkillUIManager::Instance.FindPanelById(slot.PanelId);
			if (panel && panel->Bar && !panel->Bar->SidebarSurface)
			{
				SetSidebarBarVisible(*panel, true);
				panel->Bar->X = tabRect.X;
				panel->Bar->Y = tabRect.Y;
				panel->Bar->Width = tabRect.Width;
				panel->Bar->Height = tabRect.Height;
			}

			const int row = i / 2 - Tabs[activeTab].TopRow;
			if (row < 0 || row >= geom.Rows)
			{
				continue;
			}
			const int column = i % 2;
			button->SidebarSurface = true;
			button->X = geom.OriginX + column * geom.ColumnPitch;
			button->Y = geom.OriginY + row * geom.RowPitch + 1;
			button->LayoutVisible = true;
			if (!button->InGScreen)
			{
				SkillUIManager::SetGadgetInGScreen(button, button->InGScreen, true);
			}
		}
		SidebarDirty = true;
	}

	namespace
	{
		Point2D PendingPoint{};
		GadgetFlag PendingFlags = GadgetFlag::LeftPress;
		int PendingTab = -1;
		bool HasPendingClick = false;
	}

	bool IsCursorOverSidebar()
	{
		if (!SkillUIManager::IsGameplayMouseAllowed()
			|| !SidebarClass::Instance
			|| !SidebarClass::Instance->IsSidebarActive
			|| !TabOverrideActive(SidebarClass::Instance->ActiveTabIndex))
		{
			return false;
		}
		Point2D clientPoint{};
		if (WWMouseClass::Instance && WWMouseClass::Instance->GetCoords(&clientPoint))
		{
			const RectangleStruct bounds = DSurface::SidebarBounds();
			return clientPoint.X >= bounds.X && clientPoint.X < bounds.X + bounds.Width
				&& clientPoint.Y >= bounds.Y && clientPoint.Y < bounds.Y + bounds.Height;
		}
		HWND hwnd = Game::hWnd;
		POINT point{};
		if (!hwnd || !GetCursorPos(&point) || !ScreenToClient(hwnd, &point))
		{
			return false;
		}
		const RectangleStruct bounds = DSurface::SidebarBounds();
		return point.x >= bounds.X && point.x < bounds.X + bounds.Width
			&& point.y >= bounds.Y && point.y < bounds.Y + bounds.Height;
	}

	void ScrollActiveTab(int delta)
	{
		if (!SidebarClass::Instance)
		{
			return;
		}
		const int tab = SidebarClass::Instance->ActiveTabIndex;
		if (!TabOverrideActive(tab))
		{
			return;
		}
		const int rows = VisibleRows();
		const int maxTop = std::max(0,
			(static_cast<int>(Tabs[tab].Slots.size()) + 1) / 2 - rows);
		const int next = std::clamp(Tabs[tab].TopRow + delta, 0, maxTop);
		if (next == Tabs[tab].TopRow)
		{
			return;
		}
		Tabs[tab].TopRow = next;
		RefreshLayout();
		RequestNativeSidebarBackgroundRedraw();
		if (CCToolTip* toolTip = CCToolTip::Instance)
		{
			if (toolTip->IsActive && toolTip->CurrentToolTip
				&& toolTip->CurrentToolTip->GadgetID >= 1000
				&& toolTip->CurrentToolTip->GadgetID < 1060)
			{
				toolTip->Process();
			}
		}
	}

	SkillButton* ButtonAt(int tab, const Point2D& point)
	{
		if (!TabOverrideActive(tab))
		{
			return nullptr;
		}
		for (const Slot& slot : Tabs[tab].Slots)
		{
			SkillButton* button = slot.Button;
			if (button && button->Button && button->LayoutVisible
				&& point.X >= button->X && point.X < button->X + button->Width
				&& point.Y >= button->Y && point.Y < button->Y + button->Height)
			{
				return button;
			}
		}
		return nullptr;
	}

	bool HitTest(const Point2D& point)
	{
		if (!SidebarClass::Instance)
		{
			return false;
		}
		return ButtonAt(SidebarClass::Instance->ActiveTabIndex, point) != nullptr;
	}

	void QueueClick(const Point2D& point, GadgetFlag flags)
	{
		PendingPoint = point;
		PendingFlags = flags;
		PendingTab = SidebarClass::Instance
			? SidebarClass::Instance->ActiveTabIndex : -1;
		HasPendingClick = true;
	}

	void ProcessPendingClick()
	{
		if (!HasPendingClick)
		{
			return;
		}
		HasPendingClick = false;
		if (!SidebarClass::Instance
			|| PendingTab != SidebarClass::Instance->ActiveTabIndex)
		{
			return;
		}
		HandleClickAt(PendingPoint, PendingFlags);
	}

	bool UpdateHover()
	{
		if (!SidebarClass::Instance || !WWMouseClass::Instance)
		{
			return false;
		}
		Point2D point{};
		if (!WWMouseClass::Instance->GetCoords(&point))
		{
			return false;
		}
		if (SkillButton* button = ButtonAt(SidebarClass::Instance->ActiveTabIndex, point))
		{
			SkillUIManager::Instance.SetCurrentButton(button);
			return true;
		}
		return false;
	}

	bool HandleClickAt(const Point2D& point, GadgetFlag flags)
	{
		if (!SidebarClass::Instance)
		{
			return false;
		}
		if (SkillButton* button = ButtonAt(SidebarClass::Instance->ActiveTabIndex, point))
		{
			button->Action(flags, nullptr, KeyModifier::None);
			return true;
		}
		return false;
	}

	bool HandleClick()
	{
		if (!SidebarClass::Instance || !WWMouseClass::Instance)
		{
			return false;
		}
		Point2D point{};
		if (!WWMouseClass::Instance->GetCoords(&point))
		{
			return false;
		}
		const GadgetFlag flags = SkillInputSnapshot::IsRightMouseDownNow()
			? GadgetFlag::RightPress : GadgetFlag::LeftPress;
		return HandleClickAt(point, flags);
	}

	void Reset()
	{
		for (TabState& tab : Tabs)
		{
			tab = {};
		}
		LastRenderedActiveTab = -1;
		HasPendingClick = false;
		PendingTab = -1;
		SidebarDirty = true;
		LastAnimatedCheckLogicFrame = -1;
	}

	void Invalidate()
	{
		Reset();
		RequestNativeSidebarBackgroundRedraw();
	}

	void Rebuild()
	{
		std::array<int, 4> prevTopRows{};
		std::array<size_t, 4> prevSlotCounts{};
		std::array<bool, 4> prevActive{};
		std::array<uint64_t, 4> prevSlotHashes{};
		auto computeSlotHash = [](const std::vector<Slot>& slots) -> uint64_t
		{
			uint64_t h = 14695981039346656037ULL;
			for (const Slot& slot : slots)
			{
				const uintptr_t ptrVal = reinterpret_cast<uintptr_t>(slot.Data);
				h ^= static_cast<uint64_t>(ptrVal);
				h *= 1099511628211ULL;
				const uint64_t disabledBit = (slot.Button && slot.Button->CastDisabled) ? 1ULL : 0ULL;
				h ^= disabledBit;
				h *= 1099511628211ULL;
			}
			return h;
		};
		for (int i = 0; i < 4; ++i)
		{
			prevTopRows[i] = Tabs[i].TopRow;
			prevSlotCounts[i] = Tabs[i].Slots.size();
			prevActive[i] = Tabs[i].Active;
			prevSlotHashes[i] = computeSlotHash(Tabs[i].Slots);
		}

		Reset();
		ClearPanelSidebarFlags();
		HasPendingClick = false;
		for (const SkillPanel& panel : SkillUIManager::Instance.GetPanels())
		{
			if (panel.Presentation != SkillPanelPresentation::Sidebar)
			{
				continue;
			}
			const SkillGroupData* group = SkillGroupRegistry::Find(panel.Group);
			if (group && group->HasNonGlobalMember && !DynamicSetOf(panel))
			{
				continue;
			}
			for (SkillButton* button : panel.Buttons)
			{
				if (!button || !button->Button
					|| (button->Button->Action != CommandAction::CastSkill
						&& button->Button->Action != CommandAction::EjectPassenger))
				{
					continue;
				}
				const int tabIndex = ResolveTab(panel, button->Button);
				if (tabIndex < 0 || tabIndex >= 4)
				{
					continue;
				}
				Tabs[tabIndex].Active = true;
				Tabs[tabIndex].Slots.push_back(Slot{
					button->Button->SkillId, panel.Id, button->Button, button, tabIndex });
			}
		}

		const int rows = VisibleRows();
		for (int t = 0; t < 4; ++t)
		{
			const int maxTop = std::max(0,
				(static_cast<int>(Tabs[t].Slots.size()) + 1) / 2 - rows);
			Tabs[t].TopRow = std::clamp(prevTopRows[t], 0, maxTop);
		}

		LayoutPanels();

		if (SidebarClass* sidebar = SidebarClass::Instance)
		{
			const int activeTab = sidebar->ActiveTabIndex;
			if (activeTab >= 0 && activeTab < 4
				&& (prevActive[activeTab] != Tabs[activeTab].Active
					|| prevSlotCounts[activeTab] != Tabs[activeTab].Slots.size()
					|| prevTopRows[activeTab] != Tabs[activeTab].TopRow
					|| prevSlotHashes[activeTab] != computeSlotHash(Tabs[activeTab].Slots)))
			{
				RequestNativeSidebarBackgroundRedraw();
				if (CCToolTip* toolTip = CCToolTip::Instance)
				{
					if (toolTip->IsActive && toolTip->CurrentToolTip
						&& toolTip->CurrentToolTip->GadgetID >= 1000
						&& toolTip->CurrentToolTip->GadgetID < 1060)
					{
						toolTip->Process();
					}
				}
			}
		}
	}

	const std::array<TabState, 4>& GetTabs()
	{
		return Tabs;
	}

	namespace
	{
		uint64_t HashSlotInfoSnapshot(const SkillPanel& panel, const CommandButtonData& btnData)
		{
			TechnoClass* infoUnit = SkillUIManager::Instance.PanelRepresentative(panel.Group);
			if (!infoUnit || !infoUnit->IsAlive || infoUnit->InLimbo)
			{
				infoUnit = nullptr;
				auto groupIt = SkillUIManager::Instance.Groups.find(panel.Group);
				if (groupIt != SkillUIManager::Instance.Groups.end())
				{
					for (const UnitKey& key : groupIt->second.MemberOrder)
					{
						TechnoClass* candidate = key.Resolve();
						if (candidate && candidate->IsAlive && !candidate->InLimbo)
						{
							infoUnit = candidate;
							break;
						}
					}
				}
			}
			if (!infoUnit)
			{
				return 0x9E3779B97F4A7C15ULL;
			}
			AttachEffect* aem = GetAEManager<TechnoExt>(infoUnit);
			const InfoEffect::Snapshot snap = InfoEffect::Resolve(aem, btnData.Info);
			uint64_t h = 14695981039346656037ULL;
			auto mix = [&](uint64_t v)
			{
				h ^= v;
				h *= 1099511628211ULL;
			};
			mix(snap.HasCounter ? 1ULL : 0ULL);
			mix(static_cast<uint64_t>(static_cast<int>(snap.Counter)));
			mix(snap.HasStack ? 1ULL : 0ULL);
			mix(static_cast<uint64_t>(snap.Stack));
			mix(snap.HasInitDelay ? 1ULL : 0ULL);
			mix(static_cast<uint64_t>(snap.InitDelay));
			mix(snap.HasClock ? 1ULL : 0ULL);
			mix(static_cast<uint64_t>(snap.ClockRemain));
			mix(static_cast<uint64_t>(snap.ClockDuration));
			return h;
		}
	}

	bool TabHasAnimatedVisibleSlots(int activeTab)
	{
		if (activeTab < 0 || activeTab >= 4)
		{
			return false;
		}
		const int currentFrame = static_cast<int>(Unsorted::CurrentFrame.get());
		if (currentFrame == LastAnimatedCheckLogicFrame)
		{
			return false;
		}
		LastAnimatedCheckLogicFrame = currentFrame;

		bool anyChanged = false;
		for (const Slot& slot : Tabs[activeTab].Slots)
		{
			SkillButton* button = slot.Button;
			if (!button || !button->Button || !button->LayoutVisible)
			{
				continue;
			}
			if (button->Button->Info.Enable)
			{
				if (SkillPanel* panel = SkillUIManager::Instance.FindPanelById(slot.PanelId))
				{
					const uint64_t hash = HashSlotInfoSnapshot(*panel, *button->Button);
					if (!slot.HasLastInfoHash || slot.LastInfoHash != hash)
					{
						slot.HasLastInfoHash = true;
						slot.LastInfoHash = hash;
						anyChanged = true;
					}
				}
			}
			if (anyChanged)
			{
				return true;
			}
			const SkillTypeData* skill = SkillTypeRegistry::Get(slot.SkillId);
			if (!skill)
			{
				continue;
			}
			ButtonRuntime* runtime = button->Runtime();
			const SkillAggregate* agg = runtime ? &runtime->Aggregate : nullptr;
			const SkillClockState clock = button->ComputeClock(agg, skill);
			if (clock.Remain > 0 || (clock.Production && clock.Remain >= 0))
			{
				return true;
			}
		}
		return anyChanged;
	}

	void DrawActiveTab(int activeTab)
	{
		if (activeTab < 0 || activeTab >= 4)
		{
			return;
		}
		const auto& slots = Tabs[activeTab].Slots;
		std::vector<uint64_t> drawnPanels{};
		drawnPanels.reserve(4);
		for (const Slot& slot : slots)
		{
			if (!slot.PanelId
				|| std::find(drawnPanels.begin(), drawnPanels.end(), slot.PanelId) != drawnPanels.end())
			{
				continue;
			}
			drawnPanels.push_back(slot.PanelId);
			SkillPanel* panel = SkillUIManager::Instance.FindPanelById(slot.PanelId);
			if (panel && panel->Bar && panel->Bar->SidebarSurface)
			{
				panel->Bar->DrawBackground();
			}
		}
		for (const Slot& slot : slots)
		{
			SkillButton* button = slot.Button;
			if (button && button->Button && button->LayoutVisible)
			{
				button->Draw(true);
			}
		}
	}
	SidebarToolTipSnapshot CaptureSidebarToolTipSnapshot()
	{
		SidebarToolTipSnapshot snap{};
		CCToolTip* toolTip = CCToolTip::Instance;
		if (!toolTip || !toolTip->IsActive || !toolTip->CurrentToolTip)
		{
			return snap;
		}
		const RectangleStruct sb = DSurface::SidebarBounds();
		const RectangleStruct& dim = toolTip->CurrentToolTipData.Dimension;
		if (dim.Width <= 0 || dim.Height <= 0)
		{
			return snap;
		}
		const bool overlapsSidebar = (sb.X > 0)
			? (dim.X + dim.Width > sb.X)
			: (dim.X < sb.X + sb.Width);
		if (!overlapsSidebar)
		{
			return snap;
		}
		snap.Active = true;
		snap.GadgetID = toolTip->CurrentToolTip->GadgetID;
		snap.Dimension = dim;
		snap.TextHash = HashWideText(toolTip->CurrentToolTipData.HelpText);
		return snap;
	}

	void PrepareSidebarDraw(SidebarClass* sidebar)
	{
		if (!sidebar || !sidebar->IsSidebarActive)
		{
			LastDrawnSidebarToolTip = {};
			return;
		}

		const int tab = sidebar->ActiveTabIndex;
		const bool overrideActive = (tab >= 0 && tab < 4 && TabOverrideActive(tab));
		if (overrideActive && tab != LastRenderedActiveTab)
		{
			LastRenderedActiveTab = tab;
			RefreshLayout();
			PendingSidebarBackgroundRedraw = true;
		}
		else if (!overrideActive && LastRenderedActiveTab != -1)
		{
			LastRenderedActiveTab = -1;
			ClearPanelSidebarFlags();
			PendingSidebarBackgroundRedraw = true;
		}

		if (overrideActive)
		{
			if (CCToolTip* toolTip = CCToolTip::Instance)
			{
				if (toolTip->IsActive && toolTip->CurrentToolTip
					&& toolTip->CurrentToolTip->GadgetID >= 1000
					&& toolTip->CurrentToolTip->GadgetID < 1060)
				{
					const int visibleSlot = static_cast<int>(toolTip->CurrentToolTip->GadgetID) - 1000;
					const Slot* slot = SlotAt(tab, visibleSlot);
					const wchar_t* liveText = (slot && slot->Button && slot->Button->Button && slot->Button->LayoutVisible)
						? slot->Button->GetTooltipText() : nullptr;
					const uint64_t liveHash = HashWideText(liveText);
					if (liveHash != HashWideText(toolTip->CurrentToolTipData.HelpText))
					{
						toolTip->Process();
					}
				}
			}
		}

		if (PendingSidebarBackgroundRedraw)
		{
			PendingSidebarBackgroundRedraw = false;
			sidebar->SidebarBackgroundNeedsRedraw = true;
			sidebar->SidebarNeedsRedraw = true;
		}

		const SidebarToolTipSnapshot currentTip = CaptureSidebarToolTipSnapshot();
		if (LastDrawnSidebarToolTip.Active)
		{
			const bool tipChanged = !currentTip.Active
				|| currentTip.GadgetID != LastDrawnSidebarToolTip.GadgetID
				|| currentTip.Dimension.X != LastDrawnSidebarToolTip.Dimension.X
				|| currentTip.Dimension.Y != LastDrawnSidebarToolTip.Dimension.Y
				|| currentTip.Dimension.Width != LastDrawnSidebarToolTip.Dimension.Width
				|| currentTip.Dimension.Height != LastDrawnSidebarToolTip.Dimension.Height
				|| currentTip.TextHash != LastDrawnSidebarToolTip.TextHash;
			const bool cameosWillRedraw = overrideActive
				&& (SidebarDirty
					|| sidebar->SidebarNeedsRedraw
					|| TabHasAnimatedVisibleSlots(tab));
			if (tipChanged || cameosWillRedraw)
			{
				sidebar->SidebarBackgroundNeedsRedraw = true;
				sidebar->SidebarNeedsRedraw = true;
			}
		}
		LastDrawnSidebarToolTip = currentTip;
	}
}

// SidebarClass::Draw_It (0x6A6C30, 9 bytes: `sub esp, 24h; push ebx; mov eax, [0xB07DC8]`)
// Must run BEFORE `IsForceCompleteRedraw` (`SidebarBackgroundNeedsRedraw`) is checked at 0x6A6C70,
// because `SidebarClass::Draw_It` clears `SidebarBackgroundNeedsRedraw` to false at 0x6A70C0.
DEFINE_HOOK(0x6A6C30, SidebarClass_DrawIt_PrepareOriginalSidebar, 0x9)
{
	GET(SidebarClass*, sidebar, ECX);
	OriginalSidebar::PrepareSidebarDraw(sidebar);
	return 0;
}

// SidebarClass::StripClass::Help_Text (0x6A92E0, 7 bytes: `mov eax, [ecx+44h]; mov edx, [esp+4]`)
// Supplies tooltip text for native sidebar cameo slots (`GADGET_CAMEO + visibleSlot`, IDs 1000..1059)
// so `CCToolTip` draws on top of `OriginalSidebar` cameos and cleans up properly.
DEFINE_HOOK(0x6A92E0, StripClass_HelpText_OriginalSidebar, 0x7)
{
	enum { ReturnText = 0x6A93DF };
	SidebarClass* sidebar = SidebarClass::Instance;
	if (!sidebar || !OriginalSidebar::TabOverrideActive(sidebar->ActiveTabIndex))
	{
		return 0;
	}
	GET_STACK(int, visibleSlot, 0x4);
	const wchar_t* text = nullptr;
	if (OriginalSidebar::Slot* slot = OriginalSidebar::SlotAt(sidebar->ActiveTabIndex, visibleSlot))
	{
		if (slot->Button && slot->Button->Button && slot->Button->LayoutVisible)
		{
			text = slot->Button->GetTooltipText();
		}
	}
	R->EAX(reinterpret_cast<DWORD>(text));
	return ReturnText;
}

DEFINE_HOOK(0x6AAD23, OriginalSidebar_NativeClickRelay, 0x6)
{
	if (!SidebarClass::Instance
		|| !OriginalSidebar::TabOverrideActive(SidebarClass::Instance->ActiveTabIndex))
	{
		return 0;
	}

	// SelectClass::Action(unsigned flags, KeyNumType& key, int modifier)
	// Prologue at 0x6AAD00 did `sub esp, 9Ch; push edi`, so `flags` is at [esp + 0xA4].
	// SelectButton includes LEFTUP (hover); only forward actual press events, and
	// always skip native SelectClass::Action while this tab is overridden.
	const int rawFlags = R->Stack<int>(0xA4);
	const int leftPress = static_cast<int>(GadgetFlag::LeftPress);
	const int rightPress = static_cast<int>(GadgetFlag::RightPress);
	if ((rawFlags & (leftPress | rightPress)) != 0 && WWMouseClass::Instance)
	{
		Point2D point{};
		if (WWMouseClass::Instance->GetCoords(&point))
		{
			const GadgetFlag pressFlag = (rawFlags & rightPress) != 0
				? GadgetFlag::RightPress : GadgetFlag::LeftPress;
			OriginalSidebar::HandleClickAt(point, pressFlag);
		}
	}
	return 0x6AAD14;
}

DEFINE_HOOK(0x6A6FDF, OriginalSidebar_SkipNativeStrip, 0x5)
{
	SidebarClass* sidebar = SidebarClass::Instance;
	if (!sidebar)
	{
		return 0;
	}

	const int tab = sidebar->ActiveTabIndex;
	if (tab < 0 || tab >= 4
		|| !OriginalSidebar::TabOverrideActive(tab))
	{
		if (OriginalSidebar::LastRenderedActiveTab != -1)
		{
			OriginalSidebar::LastRenderedActiveTab = -1;
			OriginalSidebar::ClearPanelSidebarFlags();
		}
		return 0;
	}

	// 原调用点 0x6A6FC4 push 的参数仍在栈顶。跳过原 call 时必须丢弃它。
	R->ESP(R->ESP() + 4);
	sidebar->Tabs[tab].NeedsRedraw = true;

	if (!sidebar->IsSidebarActive)
	{
		return 0x6A6FE4;
	}

	bool& isToBlitSidebar = Make_Global<bool>(0xB0B518);
	const bool shouldDraw = isToBlitSidebar
		|| sidebar->SidebarNeedsRedraw
		|| sidebar->SidebarBackgroundNeedsRedraw
		|| OriginalSidebar::SidebarDirty
		|| OriginalSidebar::TabHasAnimatedVisibleSlots(tab);
	if (shouldDraw)
	{
		OriginalSidebar::SidebarDirty = false;
		OriginalSidebar::DrawActiveTab(tab);
		isToBlitSidebar = true;
	}
	return 0x6A6FE4;
}

DEFINE_HOOK(0x777991, OriginalSidebar_WheelScroll, 0x7)
{
	const int wParam = R->ECX();
	const int delta = static_cast<short>(wParam >> 16);
	if (delta != 0 && SkillUIManager::IsGameplayMouseAllowed())
	{
		if (OriginalSidebar::IsCursorOverSidebar())
		{
			OriginalSidebar::ScrollActiveTab(delta > 0 ? -1 : 1);
			SkillUIManager::Instance.RefreshHoverButton();
		}
		else if (WWMouseClass::Instance)
		{
			Point2D point{};
			if (WWMouseClass::Instance->GetCoords(&point))
			{
				if (SkillUIManager::Instance.ScrollPanelAt(point, delta > 0 ? -1 : 1))
				{
					SkillUIManager::Instance.RefreshHoverButton();
				}
			}
		}
	}
	R->ECX(wParam);
	*reinterpret_cast<volatile BYTE*>(0xB73561) = 1;
	return 0;
}
