#include <GameClasses.h>
#include "SkillUI.h"
#include "SkillValidate.h"
#include "OriginalSidebar.h"
#include <Ext/Common/CommonStatus.h>

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <string>
#include <cwchar>
#include <cmath>
#include <chrono>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <Windows.h>
#include <utility>

#include <PCX.h>
#include <ObjectClass.h>
#include <BuildingClass.h>
#include <BuildingTypeClass.h>
#include <InfantryClass.h>
#include <DisplayClass.h>
#include <WWMouseClass.h>
#include <Drawing.h>
#include <MouseClass.h>
#include <Surface.h>
#include <StringTable.h>
#include <VocClass.h>
#include <VoxClass.h>
#include <CCToolTip.h>
#include <FileSystem.h>
#include <FileFormats/SHP.h>
#include <ScenarioClass.h>
#include <MessageListClass.h>
#include <Unsorted.h>

struct ResolvedClick
{
	Point2D MousePoint{ -1, -1 };
	CellStruct Cell{};
	CoordStruct Location{};
	ObjectClass* Object = nullptr;
	bool Valid = false;
	bool FromEngine = false;
};

static void InvalidateFrameResolvedClick();
static const ResolvedClick& GetFrameResolvedClick();
static CellStruct ResolveClickCellFromMouse();

#include <Common/INI/INI.h>
#include <Ext/Helper/CastEx.h>
#include <Ext/Helper/FLH.h>
#include <Ext/Helper/Scripts.h>
#include <Ext/Helper/StringEx.h>
#include <Ext/EffectType/AttachEffectScript.h>
#include <Ext/EffectType/Effect/CounterEffect.h>
#include <Ext/EffectType/Effect/InfoEffect.h>
#include <Ext/Skill/CommandUI.h>
#include <Ext/Common/PlacementManager.h>
#include <Common/INI/INI.h>
#include <Common/INI/INIBufferManager.h>
#include <Ext/Skill/SkillCastEvent.h>
#include <Ext/Skill/SkillStatus.h>
#include <Ext/Skill/SkillTypeData.h>
#include <Extension/TechnoExt.h>
#include <Extension/TechnoTypeExt.h>
#include <Utilities/Debug.h>
#include <Utilities/Macro.h>

SkillUIManager SkillUIManager::Instance{};
namespace
{
	ConvertClass* LookupPanelPalette(const std::string& name);
	constexpr int GadgetVtableSlots = 33;

	struct SkillPreviewResourceCache
	{
		std::string FileName{};
		SHPStruct* PreviewImage = nullptr;
		bool PreviewAttempted = false;
		const BuildingTypeClass* BuildupType = nullptr;
		SHPStruct* BuildupImage = nullptr;
		bool BuildupAttempted = false;
	};

	SkillPreviewResourceCache g_SkillPreviewResources{};

	void ClearSkillPreviewResourceCache()
	{
		g_SkillPreviewResources = {};
	}

	SHPStruct* GetSkillPreviewImage(const SkillStageData* stage)
	{
		if (!stage)
		{
			return nullptr;
		}
		const std::string& previewName = !stage->PreviewShards.empty()
			? stage->PreviewShards : stage->PreviewSHP;
		if (previewName.empty())
		{
			return nullptr;
		}
		if (g_SkillPreviewResources.FileName != previewName)
		{
			g_SkillPreviewResources.FileName = previewName;
			g_SkillPreviewResources.PreviewImage = nullptr;
			g_SkillPreviewResources.PreviewAttempted = false;
		}
		if (!g_SkillPreviewResources.PreviewAttempted)
		{
			g_SkillPreviewResources.PreviewAttempted = true;
			g_SkillPreviewResources.PreviewImage = FileSystem::LoadSHPFile(
				g_SkillPreviewResources.FileName.c_str());
		}
		return g_SkillPreviewResources.PreviewImage;
	}

	SHPStruct* GetSkillBuildupImage(BuildingTypeClass* type)
	{
		if (!type)
		{
			return nullptr;
		}
		if (g_SkillPreviewResources.BuildupType != type)
		{
			g_SkillPreviewResources.BuildupType = type;
			g_SkillPreviewResources.BuildupImage = nullptr;
			g_SkillPreviewResources.BuildupAttempted = false;
		}
		if (!g_SkillPreviewResources.BuildupAttempted)
		{
			g_SkillPreviewResources.BuildupAttempted = true;
			g_SkillPreviewResources.BuildupImage = type->LoadBuildup();
		}
		return g_SkillPreviewResources.BuildupImage;
	}

	void** GetEngineGadgetVtable()
	{
		static void** cached = nullptr;
		if (!cached)
		{
			GadgetClass* probe = GameCreate<GadgetClass>(
				0, 0, 1, 1, static_cast<GadgetFlag>(0), false);
			if (probe)
			{
				cached = *reinterpret_cast<void***>(probe);
				GameDelete(probe);
			}
		}
		return cached;
	}

	void InstallSkillGadgetVtable(void* self, bool bar)
	{
		void** engine = GetEngineGadgetVtable();
		if (!engine || !self)
		{
			return;
		}

		static void* buttonVtable[GadgetVtableSlots]{};
		static void* barVtable[GadgetVtableSlots]{};
		static bool buttonReady = false;
		static bool barReady = false;

		void** table = bar ? barVtable : buttonVtable;
		bool& ready = bar ? barReady : buttonReady;
		void** own = *reinterpret_cast<void***>(self);

		if (!ready)
		{
			for (int i = 0; i < GadgetVtableSlots; ++i)
			{
				table[i] = engine[i];
			}
			ready = true;
		}

		table[0] = own[0];
		table[27] = own[27]; // Draw
		table[28] = own[28]; // OnMouseEnter
		table[29] = own[29]; // OnMouseLeave
		if (bar)
		{
			table[32] = own[32]; // Clicked
		}
		else
		{
			table[31] = own[31]; // Action
		}

		*reinterpret_cast<void***>(self) = table;
	}

	bool CallEngineGadgetAction(GadgetClass* self, GadgetFlag flags,
		DWORD* key, KeyModifier modifier)
	{
		void** engine = GetEngineGadgetVtable();
		if (!engine)
		{
			return false;
		}
		using ActionFn = bool(__thiscall*)(GadgetClass*, GadgetFlag, DWORD*, KeyModifier);
		return reinterpret_cast<ActionFn>(engine[31])(self, flags, key, modifier);
	}
}

namespace
{
	struct RangeCircleArc
	{
		CoordStruct Center{};
		double From = 0.0;
		double To = 0.0;
	};

	struct RangeCircleCache
	{
		uint64_t SkillId = 0;
		int Radius = 0;
		int Cooldown = 0;
		std::vector<CoordStruct> Centers{};
		std::vector<RangeCircleArc> Arcs{};
	};

	RangeCircleCache g_RangeCircleCache{};

	struct RangeCircleGeometryCache
	{
		int Radius = -1;
		std::vector<CoordStruct> Offsets{};
	};

	std::array<RangeCircleGeometryCache, 4> g_RangeCircleGeometry{};
	size_t g_RangeCircleGeometryNext = 0;

	const std::vector<CoordStruct>& GetRangeCircleOffsets(int radius)
	{
		for (const auto& entry : g_RangeCircleGeometry)
		{
			if (entry.Radius == radius && !entry.Offsets.empty())
			{
				return entry.Offsets;
			}
		}
		RangeCircleGeometryCache& slot = g_RangeCircleGeometry[g_RangeCircleGeometryNext];
		g_RangeCircleGeometryNext = (g_RangeCircleGeometryNext + 1) % g_RangeCircleGeometry.size();
		slot.Radius = radius;
		slot.Offsets.clear();
		slot.Offsets.reserve(97);
		const double twoPi = 2.0 * 3.14159265358979323846;
		for (int i = 0; i <= 96; ++i)
		{
			const double angle = twoPi * static_cast<double>(i) / 96;
			slot.Offsets.push_back(CoordStruct{
				static_cast<int>(std::cos(angle) * radius),
				static_cast<int>(std::sin(angle) * radius), 0 });
		}
		return slot.Offsets;
	}

	bool ClipOverlayLine(Point2D& start, Point2D& end, const RectangleStruct& rect)
	{
		if (rect.Width <= 0 || rect.Height <= 0)
		{
			return false;
		}
		const double xmin = rect.X;
		const double xmax = rect.X + rect.Width - 1;
		const double ymin = rect.Y;
		const double ymax = rect.Y + rect.Height - 1;
		double x0 = start.X;
		double y0 = start.Y;
		double x1 = end.X;
		double y1 = end.Y;
		double t0 = 0.0;
		double t1 = 1.0;
		const double dx = x1 - x0;
		const double dy = y1 - y0;
		auto clip = [&](double p, double q) -> bool
		{
			if (p == 0.0)
			{
				return q >= 0.0;
			}
			const double r = q / p;
			if (p < 0.0)
			{
				if (r > t1)
				{
					return false;
				}
				if (r > t0)
				{
					t0 = r;
				}
			}
			else
			{
				if (r < t0)
				{
					return false;
				}
				if (r < t1)
				{
					t1 = r;
				}
			}
			return true;
		};
		if (!clip(-dx, x0 - xmin) || !clip(dx, xmax - x0)
			|| !clip(-dy, y0 - ymin) || !clip(dy, ymax - y0))
		{
			return false;
		}
		start.X = static_cast<int>(std::lround(x0 + t0 * dx));
		start.Y = static_cast<int>(std::lround(y0 + t0 * dy));
		end.X = static_cast<int>(std::lround(x0 + t1 * dx));
		end.Y = static_cast<int>(std::lround(y0 + t1 * dy));
		return true;
	}

	BlitterFlags PreviewBlitterFlags(int opacity)
	{
		BlitterFlags flags = BlitterFlags::Centered
			| BlitterFlags::Nonzero | BlitterFlags::MultiPass;
		switch (opacity)
		{
		case 0:
			break;
		case 25:
			flags |= BlitterFlags::TransLucent25;
			break;
		case 50:
			flags |= BlitterFlags::TransLucent50;
			break;
		case 75:
		default:
			flags |= BlitterFlags::TransLucent75;
			break;
		}
		return flags;
	}
}

namespace
{
	bool TryResolveScreenPosition(const CommandSetData* set, int width, int height, int& x, int& y)
	{
		if (!set)
		{
			return false;
		}
		const RectangleStruct& view = DSurface::ViewBounds.get();
		const std::string anchor = uppercase(set->ScreenAnchor);
		constexpr int TopAnchorOffsetY = 8;
		x = view.X + set->X;
		y = view.Y + set->Y;
		if (anchor == "TOPLEFT")
		{
			y += TopAnchorOffsetY;
			return true;
		}
		if (anchor == "TOPRIGHT")
		{
			x = view.X + view.Width + set->X - width;
			y += TopAnchorOffsetY;
			return true;
		}
		if (anchor == "BOTTOMLEFT")
		{
			y = view.Y + view.Height + set->Y - height;
			return true;
		}
		if (anchor == "BOTTOMRIGHT")
		{
			x = view.X + view.Width + set->X - width;
			y = view.Y + view.Height + set->Y - height;
			return true;
		}
		if (anchor == "TOPCENTER")
		{
			x = view.X + (view.Width - width) / 2 + set->X;
			y += TopAnchorOffsetY;
			return true;
		}
		if (anchor == "BOTTOMCENTER")
		{
			x = view.X + (view.Width - width) / 2 + set->X;
			y = view.Y + view.Height + set->Y - height;
			return true;
		}
		if (anchor == "MIDDLELEFT" || anchor == "LEFTMIDDLE")
		{
			x = view.X + set->X;
			y = view.Y + (view.Height - height) / 2 + set->Y;
			return true;
		}
		return false;
	}
	int ClampInt(int value, int minValue, int maxValue)
	{
		return std::max(minValue, std::min(value, maxValue));
	}


	using GScreenButtonFn = bool(__thiscall*)(GScreenClass*, GadgetClass*);
	static const GScreenButtonFn GScreenAddButton = reinterpret_cast<GScreenButtonFn>(0x4F4410);
	static const GScreenButtonFn GScreenRemoveButton = reinterpret_cast<GScreenButtonFn>(0x4F4450);

	void ClearGadgetReferences(GadgetClass* gadget)
	{
		if (!gadget)
		{
			return;
		}
		GadgetClass*& currentOver = *reinterpret_cast<GadgetClass**>(0x8B3E94);
		if (currentOver == gadget)
		{
			currentOver = nullptr;
		}
		SkillUIManager::Instance.ClearCurrentGadget(gadget);
	}
	MouseCursorType BuiltinCursor(const std::string& name)
	{
		static const std::map<std::string, MouseCursorType> names{
			{ "DEFAULT", MouseCursorType::Default },
			{ "MOVE", MouseCursorType::Move },
			{ "NOMOVE", MouseCursorType::NoMove },
			{ "SELECT", MouseCursorType::Select },
			{ "ATTACK", MouseCursorType::Attack },
			{ "ATTACKOUTOFRANGE", MouseCursorType::AttackOutOfRange },
			{ "ATTACKOUTOFRANGE2", MouseCursorType::AttackOutOfRange2 },
			{ "ENTER", MouseCursorType::Enter },
			{ "NOENTER", MouseCursorType::NoEnter },
			{ "DEPLOY", MouseCursorType::Deploy },
			{ "NODEPLOY", MouseCursorType::NoDeploy },
			{ "SELL", MouseCursorType::Sell },
			{ "SELLUNIT", MouseCursorType::SellUnit },
			{ "NOSELL", MouseCursorType::NoSell },
			{ "REPAIR", MouseCursorType::Repair },
			{ "ENGINEERREPAIR", MouseCursorType::EngineerRepair },
			{ "NOREPAIR", MouseCursorType::NoRepair },
			{ "DISGUISE", MouseCursorType::Disguise },
			{ "IVANBOMB", MouseCursorType::IvanBomb },
			{ "MINDCONTROL", MouseCursorType::MindControl },
			{ "CRUSH", MouseCursorType::Crush },
			{ "SPYTECH", MouseCursorType::SpyTech },
			{ "SPYPOWER", MouseCursorType::SpyPower },
			{ "PARADROP", MouseCursorType::ParaDrop },
			{ "LIGHTNINGSTORM", MouseCursorType::LightningStorm },
			{ "DETONATE", MouseCursorType::Detonate },
			{ "DEMOLISH", MouseCursorType::Demolish },
			{ "NUKE", MouseCursorType::Nuke },
			{ "IRONCURTAIN", MouseCursorType::IronCurtain },
			{ "CHRONOSPHERE", MouseCursorType::Chronosphere },
			{ "DISARM", MouseCursorType::Disarm },
			{ "FORCESHIELD", MouseCursorType::ForceShield },
			{ "NOFORCESHIELD", MouseCursorType::NoForceShield },
			{ "GENETICMUTATOR", MouseCursorType::GeneticMutator },
			{ "AIRSTRIKE", MouseCursorType::AirStrike },
			{ "PSYCHICDOMINATOR", MouseCursorType::PsychicDominator },
		};
		auto it = names.find(uppercase(name));
		return it != names.end() ? it->second : MouseCursorType::Default;
	}

	bool ParseCursorInt(const std::string& text, int& value)
	{
		if (text.empty())
		{
			return false;
		}
		char* end = nullptr;
		const long parsed = std::strtol(text.c_str(), &end, 10);
		if (end == text.c_str())
		{
			return false;
		}
		value = static_cast<int>(parsed);
		return true;
	}

	MouseCursor ParseCursorDef(const std::string& value)
	{
		MouseCursor cursor{};
		std::vector<std::string> parts{};
		std::string current{};
		for (char ch : value)
		{
			if (ch == ',')
			{
				parts.push_back(current);
				current.clear();
			}
			else
			{
				current.push_back(ch);
			}
		}
		parts.push_back(current);

		int frame = 0;
		int count = 1;
		int interval = 0;
		int miniFrame = -1;
		int miniCount = -1;
		if (parts.size() > 0) ParseCursorInt(parts[0], frame);
		if (parts.size() > 1) ParseCursorInt(parts[1], count);
		if (parts.size() > 2) ParseCursorInt(parts[2], interval);
		if (parts.size() > 3) ParseCursorInt(parts[3], miniFrame);
		if (parts.size() > 4) ParseCursorInt(parts[4], miniCount);

		cursor.Frame = frame;
		cursor.Count = count;
		cursor.Interval = interval;
		cursor.MiniFrame = miniFrame;
		cursor.MiniCount = miniCount;
		cursor.HotX = MouseHotSpotX::Center;
		cursor.HotY = MouseHotSpotY::Middle;

		if (parts.size() > 5)
		{
			if (_stricmp(parts[5].c_str(), "LEFT") == 0) cursor.HotX = MouseHotSpotX::Left;
			else if (_stricmp(parts[5].c_str(), "RIGHT") == 0) cursor.HotX = MouseHotSpotX::Right;
		}
		if (parts.size() > 6)
		{
			if (_stricmp(parts[6].c_str(), "TOP") == 0) cursor.HotY = MouseHotSpotY::Top;
			else if (_stricmp(parts[6].c_str(), "BOTTOM") == 0) cursor.HotY = MouseHotSpotY::Bottom;
		}
		return cursor;
	}

	std::map<std::string, MouseCursor>& CustomCursorsMap()
	{
		static std::map<std::string, MouseCursor> cursors{};
		return cursors;
	}

	bool& CustomCursorsLoadedFlag()
	{
		static bool loaded = false;
		return loaded;
	}

	void ResetCustomCursorsCache()
	{
		CustomCursorsMap().clear();
		CustomCursorsLoadedFlag() = false;
	}

	const std::map<std::string, MouseCursor>& CustomCursors()
	{
		auto& cursors = CustomCursorsMap();
		bool& loaded = CustomCursorsLoadedFlag();
		if (!loaded)
		{
			loaded = true;
			if (INIBufferReader* reader = INI::GetSection(INI::Rules, "MouseCursors"))
			{
				if (INILinkedBuffer* linked = reader->GetLinkedBuffer())
				{
					for (const auto& [key, value] : linked->GetAllUnparsed())
					{
						if (!key.empty() && !value.empty())
						{
							cursors[uppercase(key)] = ParseCursorDef(value);
						}
					}
				}
			}
		}
		return cursors;
	}

	MouseCursorType ResolveCursor(const std::string& name, MouseCursorType fallback)
	{
		if (name.empty())
		{
			return fallback;
		}

		const std::string key = uppercase(name);
		if (key == "ATTACK") return MouseCursorType::Attack;
		if (key == "ATTACKOUTOFRANGE") return MouseCursorType::AttackOutOfRange;
		if (key == "DEFAULT") return MouseCursorType::Default;
		if (key == "MOVE") return MouseCursorType::Move;
		if (key == "NOMOVE") return MouseCursorType::NoMove;
		if (key == "SELECT") return MouseCursorType::Select;
		if (key == "ENTER") return MouseCursorType::Enter;
		if (key == "NOENTER") return MouseCursorType::NoEnter;

		int numeric = 0;
		if (ParseCursorInt(name, numeric))
		{
			return static_cast<MouseCursorType>(numeric);
		}

		const auto& custom = CustomCursors();
		auto it = custom.find(key);
		if (it != custom.end())
		{
			MouseCursor* pCursor = const_cast<MouseCursor*>(&it->second);
			return reinterpret_cast<MouseCursorType&>(pCursor);
		}

		return BuiltinCursor(name) == MouseCursorType::Default ? fallback : BuiltinCursor(name);
	}

	void EnsureSkillCursorsResolved(const SkillTypeData* skill)
	{
		if (!skill || skill->CursorsResolved)
		{
			return;
		}
		skill->CursorsResolved = true;
		const MouseCursorType inRange = ResolveCursor(skill->CursorInRange, MouseCursorType::Attack);
		const MouseCursorType outOfRange = ResolveCursor(skill->CursorOutOfRange, MouseCursorType::AttackOutOfRange);
		const MouseCursorType noCast = ResolveCursor(skill->CursorNoCast, MouseCursorType::NoMove);
		skill->CachedCursorInRange = static_cast<uint32_t>(inRange);
		skill->CachedCursorOutOfRange = static_cast<uint32_t>(outOfRange);
		skill->CachedCursorNoCast = static_cast<uint32_t>(noCast);
	}

	MouseCursorType SkillCursorInRange(const SkillTypeData* skill)
	{
		if (!skill) return MouseCursorType::Attack;
		EnsureSkillCursorsResolved(skill);
		return static_cast<MouseCursorType>(skill->CachedCursorInRange);
	}

	MouseCursorType SkillCursorOutOfRange(const SkillTypeData* skill)
	{
		if (!skill) return MouseCursorType::AttackOutOfRange;
		EnsureSkillCursorsResolved(skill);
		return static_cast<MouseCursorType>(skill->CachedCursorOutOfRange);
	}

	MouseCursorType SkillCursorNoCast(const SkillTypeData* skill)
	{
		if (!skill) return MouseCursorType::NoMove;
		EnsureSkillCursorsResolved(skill);
		return static_cast<MouseCursorType>(skill->CachedCursorNoCast);
	}


}

static void RetargetPendingCaster(SkillStatus* status, const SkillTypeData* data,
	uint8_t kind, const CellStruct& cell, TargetClass target)
{
	if (!status || !data)
	{
		return;
	}
	if (IsProductionSkill(data))
	{
		SkillCommandEvent::Raise(status->pTechno, data->Id,
			SkillCommandEvent::Command::PlaceProduction, cell);
		return;
	}
	SkillCastEvent::Raise(status->pTechno, data->Id,
		static_cast<SkillCastEvent::TargetKind>(kind), cell, target.As_Object());
}
static uint64_t MakeClientReservationKey(DWORD unitId, uint64_t skillId)
{
	return (static_cast<uint64_t>(unitId) * 11400714819323198485ULL) ^ skillId;
}

int SkillUIManager::ClientReservedCasterCount(DWORD unitId, uint64_t skillId) const
{
	if (!unitId || !skillId || this->ClientReservations.empty())
	{
		return 0;
	}
	const uint64_t key = MakeClientReservationKey(unitId, skillId);
	auto it = this->ClientReservations.find(key);
	if (it == this->ClientReservations.end())
	{
		return 0;
	}
	const int frame = static_cast<int>(Unsorted::CurrentFrame.get());
	if (frame < it->second.Frame || frame - it->second.Frame > 12)
	{
		this->ClientReservations.erase(it);
		return 0;
	}
	return it->second.Count;
}

void SkillUIManager::ReserveClientCaster(const TechnoClass* unit, uint64_t skillId)
{
	if (!unit || !unit->UniqueID || !skillId)
	{
		return;
	}
	const int frame = static_cast<int>(Unsorted::CurrentFrame.get());
	const uint64_t key = MakeClientReservationKey(unit->UniqueID, skillId);
	auto& entry = this->ClientReservations[key];
	if (frame < entry.Frame || frame - entry.Frame > 12)
	{
		entry.Count = 0;
	}
	entry.Frame = frame;
	++entry.Count;
}

void SkillUIManager::ClearClientCasterReservation(DWORD unitId, uint64_t skillId)
{
	if (!unitId || this->ClientReservations.empty())
	{
		return;
	}
	if (skillId != 0)
	{
		this->ClientReservations.erase(MakeClientReservationKey(unitId, skillId));
	}
}

void SkillUIManager::ClearAllClientCasterReservations()
{
	this->ClientReservations.clear();
}

static bool IsEligibleCaster(SkillStatus* status, uint64_t skillId, bool placement = false)
{
	if (!status || !status->HasSkill(skillId) || !status->pTechno)
	{
		return false;
	}
	const int reserved = SkillUIManager::Instance.ClientReservedCasterCount(
		status->pTechno->UniqueID, skillId);
	if (placement)
	{
		const int ready = status->GetProductionReadyCount(skillId);
		return ready > reserved
			&& !status->IsProductionPendingPlace(skillId)
			&& status->CanExecuteReadyNext(skillId)
			&& !status->HasPendingCast();
	}
	if (reserved > 0)
	{
		const int readyNextCount = status->GetReadyNextCount(skillId);
		if (readyNextCount <= 0 || reserved >= readyNextCount)
		{
			return false;
		}
	}
	const bool canCast = status->CanCast(skillId);
	const bool readyNext = status->GetReadyNextCount(skillId) > reserved
		&& status->CanExecuteReadyNext(skillId);
	if (!canCast && !readyNext)
	{
		return false;
	}
	if (canCast && status->IsReadyNextBlocked(skillId))
	{
		return false;
	}
	return !status->HasPendingCast();
}

static TechnoClass* PickNearestCaster(const std::vector<TechnoClass*>& units,
	const CellStruct& cell)
{
	const CoordStruct target = CellClass::Cell2Coord(cell);
	TechnoClass* nearest = nullptr;
	long long nearestDistance = 0;
	for (TechnoClass* unit : units)
	{
		if (!unit)
		{
			continue;
		}
		const CoordStruct pos = unit->GetCoords();
		const long long dx = static_cast<long long>(pos.X) - target.X;
		const long long dy = static_cast<long long>(pos.Y) - target.Y;
		const long long distance = dx * dx + dy * dy;
		if (!nearest || distance < nearestDistance)
		{
			nearest = unit;
			nearestDistance = distance;
		}
	}
	return nearest;
}

static std::vector<TechnoClass*> ResolveUnitKeys(const std::vector<UnitKey>& keys)
{
	std::vector<TechnoClass*> units{};
	units.reserve(keys.size());
	for (const UnitKey& key : keys)
	{
		if (TechnoClass* unit = key.Resolve())
		{
			units.push_back(unit);
		}
	}
	return units;
}

static std::vector<UnitKey> MakeUnitKeys(const std::vector<TechnoClass*>& units)
{
	std::vector<UnitKey> keys{};
	keys.reserve(units.size());
	for (TechnoClass* unit : units)
	{
		if (unit)
		{
			keys.push_back(UnitKey(unit));
		}
	}
	return keys;
}

static bool RetargetPendingCasters(const SkillTypeData* data,
	const std::vector<TechnoClass*>& pool, uint8_t kind,
	const CellStruct& cell, TargetClass target)
{
	if (!data || pool.empty())
	{
		return false;
	}
	std::vector<SkillStatus*> pending{};
	for (TechnoClass* unit : pool)
	{
		SkillStatus* status = SkillStatus::From(unit);
		if (status && status->HasPendingCast())
		{
			pending.push_back(status);
		}
	}
	if (pending.empty())
	{
		return false;
	}
	int retargeted = 0;
	if (data->SelectCaster == SkillSelectCaster::All)
	{
		for (SkillStatus* status : pending)
		{
			RetargetPendingCaster(status, data, kind, cell, target);
			++retargeted;
		}
	}
	else
	{
		RetargetPendingCaster(pending.front(), data, kind, cell, target);
		retargeted = 1;
	}

	return retargeted > 0;
}

static bool RetargetPendingCasters(const SkillTypeData* data,
	const std::vector<UnitKey>& pool, uint8_t kind,
	const CellStruct& cell, TargetClass target)
{
	return RetargetPendingCasters(data, ResolveUnitKeys(pool), kind, cell, target);
}

static TechnoClass* ChooseCasterFromPool(const SkillTypeData* skill,
	const std::vector<TechnoClass*>& pool, const CellStruct& cell, TechnoClass* exclude,
	bool placement = false)
{
	std::vector<TechnoClass*> candidates{};
	for (TechnoClass* unit : pool)
	{
		if (!unit)
		{
			continue;
		}
		SkillStatus* status = SkillStatus::From(unit);
		if (!status)
		{
			continue;
		}
		if (IsEligibleCaster(status, skill->Id, placement))
		{
			candidates.push_back(unit);
		}
	}
	if (candidates.empty())
	{
		return nullptr;
	}
	if (exclude && candidates.size() > 1)
	{
		candidates.erase(std::remove(candidates.begin(), candidates.end(), exclude), candidates.end());
	}
	if (candidates.empty())
	{
		return nullptr;
	}
	if (skill->SelectCaster == SkillSelectCaster::Nearest)
	{
		return PickNearestCaster(candidates, cell);
	}

	// SelectCaster::All callers that need every caster iterate the pool; this
	// single-pick helper must be deterministic and must not consume a process RNG.
	return candidates.front();
}

static TechnoClass* ChooseCasterFromPool(const SkillTypeData* skill,
	const std::vector<UnitKey>& pool, const CellStruct& cell, TechnoClass* exclude,
	bool placement = false)
{
	return ChooseCasterFromPool(skill, ResolveUnitKeys(pool), cell, exclude, placement);
}

static TechnoClass* ChooseQueuedCaster(const SkillTypeData* skill,
	const std::vector<TechnoClass*>& pool, const CellStruct& cell)
{
	std::vector<TechnoClass*> candidates{};
	int bestLoad = INT_MAX;
	for (TechnoClass* unit : pool)
	{
		SkillStatus* status = SkillStatus::From(unit);
		if (!status || !status->CanEnqueueCast(skill))
		{
			continue;
		}
		const int load = status->GetQueuedCastCount(skill->Id);
		if (load < bestLoad)
		{
			bestLoad = load;
			candidates.clear();
		}
		if (load == bestLoad)
		{
			candidates.push_back(unit);
		}
	}
	return candidates.empty() ? nullptr : PickNearestCaster(candidates, cell);
}

static TechnoClass* ChooseQueuedCaster(const SkillTypeData* skill,
	const std::vector<UnitKey>& pool, const CellStruct& cell)
{
	return ChooseQueuedCaster(skill, ResolveUnitKeys(pool), cell);
}

static void FilterCasterUnits(const SkillTypeData* skill,
	std::vector<TechnoClass*>& units, const CellStruct& cell)
{
	if (!skill)
	{
		return;
	}
	const bool placementSkill = IsProductionSkill(skill)
		&& skill->ProductionMode == SkillProductionMode::Building;
	units.erase(std::remove_if(units.begin(), units.end(),
		[&](TechnoClass* unit)
		{
			SkillStatus* status = SkillStatus::From(unit);
			if (!status)
			{
				return true;
			}
			if (placementSkill)
			{
				return !IsEligibleCaster(status, skill->Id, true);
			}
			return !status->IsCellAllowed(skill->Id, cell);
		}), units.end());
	if (skill->SelectCaster != SkillSelectCaster::Nearest || units.size() < 2)
	{
		return;
	}
	TechnoClass* chosen = ChooseCasterFromPool(skill, units, cell, nullptr, placementSkill);
	units.clear();
	if (chosen)
	{
		units.push_back(chosen);
	}
}

static void FilterCasterUnits(const SkillTypeData* skill,
	std::vector<UnitKey>& units, const CellStruct& cell)
{
	std::vector<TechnoClass*> raw = ResolveUnitKeys(units);
	FilterCasterUnits(skill, raw, cell);
	units = MakeUnitKeys(raw);
}


namespace
{
	bool IsCommandButtonVisible(CommandButtonData* button, SkillStatus* ownerStatus, bool hasParentSet)
	{
		if (!button || !ownerStatus)
		{
			return false;
		}

		if (button->Action == CommandAction::CastSkill)
		{
			if (button->SkillId == 0
				|| !ownerStatus->HasSkill(button->SkillId)
				|| !ownerStatus->IsVisible(button->SkillId))
			{
				return false;
			}
			const SkillTypeData* skill = SkillTypeRegistry::Get(button->SkillId);
			if (!skill || ownerStatus->EvaluateAvailabilityRaw(skill) == SkillAvailability::Hide)
			{
				return false;
			}
		}
		else if (button->Action == CommandAction::OpenSet)
		{
			if (button->CommandSet.empty())
			{
				return false;
			}
		}
		else if (button->Action == CommandAction::Back || button->Action == CommandAction::Cancel)
		{
			if (!hasParentSet)
			{
				return false;
			}
		}
		else if (button->Action == CommandAction::Nothing)
		{
			// display-only button; no skill and no action
		}
		else
		{
			return false;
		}

		const bool requirementsOk = ownerStatus->CheckRequirements(
			button->RequireAE, button->RequireMark, button->RequireMode);
		return requirementsOk || button->OnFail != SkillOnFail::Hide;
	}

		CommandButtonData* PickSlotButton(const std::vector<std::string>& ids, SkillStatus* status, bool hasParentSet)
	{
		if (!status)
		{
			return nullptr;
		}
		CommandButtonData* fallback = nullptr;
		for (const std::string& id : ids)
		{
			CommandButtonData* button = CommandSetRegistry::GetButton(id);
			if (!button || !IsCommandButtonVisible(button, status, hasParentSet))
			{
				continue;
			}
			if (button->Action == CommandAction::CastSkill)
			{
				SkillTypeData* skill = SkillTypeRegistry::Get(button->SkillId);
				if (!skill)
				{
					continue;
				}
				const SkillAvailability availability = status->EvaluateAvailabilityRaw(skill);
				if (availability == SkillAvailability::Hide)
				{
					continue;
				}
				if (availability == SkillAvailability::Disable)
				{
					if (!fallback)
					{
						fallback = button;
					}
					continue;
				}
			}
			return button;
		}
		return fallback;
	}

}

uint64_t SkillUIManager::EnsurePanelId(SkillPanel& panel)
{
	if (!panel.Id)
	{
		panel.Id = this->NextPanelId++;
	}
	this->PanelsById[panel.Id] = &panel;
	return panel.Id;
}

uint64_t SkillUIManager::EnsureButtonId(SkillButton* button)
{
	if (!button)
	{
		return 0;
	}
	if (!button->ButtonId)
	{
		button->ButtonId = this->NextButtonId++;
	}
	this->ButtonsById[button->ButtonId] = button;
	return button->ButtonId;
}

void SkillUIManager::RefreshCostWatchers(const std::vector<TechnoClass*>& units)
{
	for (TechnoClass* unit : units)
	{
		SkillStatus* status = SkillStatus::From(unit);
		if (status)
		{
			status->UpdateCostWatchers();
		}
	}
}

void SkillUIManager::RemoveButtonSubscriptions(SkillButton* button, bool refreshWatchers)
{
	if (!button)
	{
		return;
	}
	std::vector<TechnoClass*> affectedUnits{};
	if (refreshWatchers && !button->SubscribedPairs.empty())
	{
		affectedUnits.reserve(button->SubscribedPairs.size());
	}
	for (const auto& [unitId, skillId] : button->SubscribedPairs)
	{
		if (refreshWatchers)
		{
			if (TechnoClass* unit = FindUnitById(unitId))
			{
				if (std::find(affectedUnits.begin(), affectedUnits.end(), unit) == affectedUnits.end())
				{
					affectedUnits.push_back(unit);
				}
			}
		}
		auto unitIt = this->Subscriptions.find(unitId);
		if (unitIt == this->Subscriptions.end())
		{
			continue;
		}
		auto skillIt = unitIt->second.find(skillId);
		if (skillIt == unitIt->second.end())
		{
			continue;
		}
		auto& refs = skillIt->second;
		refs.erase(std::remove_if(refs.begin(), refs.end(),
			[&](const SubscriptionRef& ref) { return ref.ButtonId == button->ButtonId; }),
			refs.end());
		if (refs.empty())
		{
			unitIt->second.erase(skillIt);
		}
		if (unitIt->second.empty())
		{
			this->Subscriptions.erase(unitIt);
		}
	}
	button->SubscribedPairs.clear();
	if (refreshWatchers)
	{
		for (TechnoClass* unit : this->ButtonUnits(button))
		{
			if (unit && std::find(affectedUnits.begin(), affectedUnits.end(), unit) == affectedUnits.end())
			{
				affectedUnits.push_back(unit);
			}
		}
		if (!affectedUnits.empty())
		{
			this->RefreshCostWatchers(affectedUnits);
		}
	}
}

void SkillUIManager::SyncButtonSubscriptions(SkillButton* button, bool refreshWatchers)
{
	if (!button)
	{
		return;
	}
	std::vector<TechnoClass*> affectedUnits{};
	if (refreshWatchers && !button->SubscribedPairs.empty())
	{
		affectedUnits.reserve(button->SubscribedPairs.size());
		for (const auto& [unitId, skillId] : button->SubscribedPairs)
		{
			(void)skillId;
			if (TechnoClass* unit = FindUnitById(unitId))
			{
				if (std::find(affectedUnits.begin(), affectedUnits.end(), unit) == affectedUnits.end())
				{
					affectedUnits.push_back(unit);
				}
			}
		}
	}

	this->RemoveButtonSubscriptions(button, false);
	SkillPanel* panel = button->GetPanel();
	if (!panel || !button->Button
		|| button->Button->Action != CommandAction::CastSkill
		|| !button->Button->SkillId)
	{
		if (refreshWatchers && !affectedUnits.empty())
		{
			this->RefreshCostWatchers(affectedUnits);
		}
		return;
	}

	this->EnsureButtonId(button);
	const uint64_t panelId = this->EnsurePanelId(*panel);
	const uint64_t skillId = button->Button->SkillId;
	const std::vector<TechnoClass*> currentUnits = this->ButtonUnits(button);
	button->SubscribedPairs.reserve(currentUnits.size());
	for (TechnoClass* unit : currentUnits)
	{
		if (!unit)
		{
			continue;
		}
		auto& refs = this->Subscriptions[unit->UniqueID][skillId];
		const bool exists = std::any_of(refs.begin(), refs.end(),
			[&](const SubscriptionRef& ref) { return ref.ButtonId == button->ButtonId; });
		if (!exists)
		{
			refs.push_back(SubscriptionRef{ panelId, button->ButtonId });
			button->SubscribedPairs.emplace_back(unit->UniqueID, skillId);
		}
		if (refreshWatchers
			&& std::find(affectedUnits.begin(), affectedUnits.end(), unit) == affectedUnits.end())
		{
			affectedUnits.push_back(unit);
		}
	}
	if (refreshWatchers && !affectedUnits.empty())
	{
		this->RefreshCostWatchers(affectedUnits);
	}
}

void SkillUIManager::RegisterPanelSubscriptions(SkillPanel& panel)
{
	if (!panel.Set)
	{
		return;
	}
	this->EnsurePanelId(panel);
	std::vector<TechnoClass*> affectedUnits{};
	auto collectAffected = [&](SkillButton* button)
	{
		if (!button)
		{
			return;
		}
		for (const auto& [unitId, skillId] : button->SubscribedPairs)
		{
			(void)skillId;
			if (TechnoClass* unit = FindUnitById(unitId))
			{
				if (std::find(affectedUnits.begin(), affectedUnits.end(), unit) == affectedUnits.end())
				{
					affectedUnits.push_back(unit);
				}
			}
		}
	};

	for (SkillButton* button : panel.Buttons)
	{
		collectAffected(button);
	}
	this->UnregisterPanelSubscriptions(panel, false);
	for (SkillButton* button : panel.Buttons)
	{
		this->SyncButtonSubscriptions(button, false);
		collectAffected(button);
	}
	if (!affectedUnits.empty())
	{
		this->RefreshCostWatchers(affectedUnits);
	}
}

void SkillUIManager::UnregisterPanelSubscriptions(SkillPanel& panel, bool refreshWatchers)
{
	if (!panel.Id)
	{
		return;
	}
	std::vector<TechnoClass*> units{};
	for (SkillButton* button : panel.Buttons)
	{
		if (!button)
		{
			continue;
		}
		if (refreshWatchers)
		{
			for (const auto& [unitId, skillId] : button->SubscribedPairs)
			{
				(void)skillId;
				if (TechnoClass* unit = FindUnitById(unitId))
				{
					if (std::find(units.begin(), units.end(), unit) == units.end())
					{
						units.push_back(unit);
					}
				}
			}
			for (TechnoClass* unit : this->ButtonUnits(button))
			{
				if (unit && std::find(units.begin(), units.end(), unit) == units.end())
				{
					units.push_back(unit);
				}
			}
		}
		this->RemoveButtonSubscriptions(button, false);
	}
	if (refreshWatchers && !units.empty())
	{
		this->RefreshCostWatchers(units);
	}
}

bool SkillUIManager::IsUnitReported(TechnoClass* unit)
{
	if (!unit)
	{
		return false;
	}
	auto unitIt = SkillUIManager::Instance.Subscriptions.find(unit->UniqueID);
	return unitIt != SkillUIManager::Instance.Subscriptions.end()
		&& !unitIt->second.empty();
}

bool SkillUIManager::ShouldReport(TechnoClass* unit, uint64_t skillId)
{
	if (!unit || !skillId)
	{
		return false;
	}
	auto unitIt = SkillUIManager::Instance.Subscriptions.find(unit->UniqueID);
	if (unitIt == SkillUIManager::Instance.Subscriptions.end())
	{
		return false;
	}
	auto skillIt = unitIt->second.find(skillId);
	return skillIt != unitIt->second.end() && !skillIt->second.empty();
}

void SkillUIManager::EnqueueReport(TechnoClass* unit, uint64_t skillId,
	int oldValue, int newValue, bool structural, const char* source,
	SkillUiChangeKind kind)
{
	if (!unit)
	{
		return;
	}
	const UnitKey key = SkillUIManager::MakeUnitKey(unit);
	for (SkillUiEvent& event : SkillUIManager::Instance.SkillUiEvents)
	{
		if (event.Type == SkillUiEventType::SkillReport
			&& event.Key == key && event.SkillId == skillId)
		{
			event.NewValue = newValue;
			event.Structural = event.Structural || structural;
			event.Source = source;
			const bool newMembership = kind == SkillUiChangeKind::SkillGrant
				|| kind == SkillUiChangeKind::SkillRevoke;
			const bool oldMembership = event.Kind == SkillUiChangeKind::SkillGrant
				|| event.Kind == SkillUiChangeKind::SkillRevoke;
			if (newMembership || !oldMembership)
			{
				event.Kind = kind;
			}
			return;
		}
	}
	SkillUiEvent event{};
	event.Type = SkillUiEventType::SkillReport;
	event.Key = key;
	event.UnitId = unit ? unit->UniqueID : 0;
	event.SkillId = skillId;
	event.OldValue = oldValue;
	event.NewValue = newValue;
	event.Structural = structural;
	event.Source = source;
	event.Kind = kind;
	SkillUIManager::Instance.SkillUiEvents.push_back(event);
}

static SkillContribution BuildContribution(TechnoClass* unit, SkillStatus* status,
	uint64_t skillId, SkillRuntime* runtime, const SkillTypeData* data)
{
	SkillContribution contribution{};
	contribution.Unit = UnitKey(unit);
	contribution.SkillId = skillId;
	status->EvaluateUiVisibilityAndCast(data, *runtime,
		contribution.Visible, contribution.CanCast);
	contribution.AutoCast = runtime->AutoCastEnabled;
	contribution.Charges = status->GetEffectiveChargeCount(data, *runtime);
	contribution.EffectiveMaxCharges = status->GetEffectiveMaxCharges(data, *runtime);
	int blockingCooldown = 0;
	int rechargeRemain = 0;
	int rechargeDuration = 0;
	status->GetEffectiveClockState(data, *runtime,
		blockingCooldown, rechargeRemain, rechargeDuration);
	(void)blockingCooldown;
	contribution.ChargeRemain = std::max(0, rechargeRemain);
	contribution.ChargeDuration = std::max(0, rechargeDuration);
	const int frame = static_cast<int>(Unsorted::CurrentFrame.get());
	if (rechargeRemain > 0)
	{
		contribution.ChargeDeadline = frame + rechargeRemain;
	}
	contribution.Production = IsProductionSkill(data);
	if (contribution.Production)
	{
		contribution.Orders = status->GetProductionOrderCount(skillId);
		contribution.Active = status->IsProductionActive(skillId) ? 1 : 0;
		contribution.Held = status->IsProductionHeld(skillId) ? 1 : 0;
		contribution.NoFunds = status->IsProductionNoFunds(skillId) ? 1 : 0;
		contribution.Ready = status->GetProductionReadyCount(skillId);
		contribution.Progress = status->GetProductionProgress(skillId);
		contribution.ProductionDuration = status->GetProductionDuration(skillId);
		if (contribution.Active > 0
			&& contribution.ProductionDuration > contribution.Progress)
		{
			contribution.ProductionDeadline = frame
				+ contribution.ProductionDuration - contribution.Progress;
		}
	}
	return contribution;
}

static bool UnitBelongsToButtonPanel(SkillButton* button, TechnoClass* unit)
{
	if (!button || !button->GetPanel() || !unit)
	{
		return false;
	}
	if (!button->GetPanel()->Global
		&& !SkillUIManager::Instance.IsUnitSelected(unit))
	{
		return false;
	}
	auto group = SkillUIManager::Instance.Groups.find(button->GetPanel()->Group);
	return group != SkillUIManager::Instance.Groups.end()
		&& group->second.Members.find(SkillUIManager::MakeUnitKey(unit))
			!= group->second.Members.end();
}

void SkillUIManager::OnSkillChanged(TechnoClass* unit, uint64_t skillId,
	bool structural, SkillUiChangeKind kind)
{
	if (!unit)
	{
		return;
	}
	SkillUIManager::Instance.ClearClientCasterReservation(unit->UniqueID, skillId);
	if (!skillId)
	{
		if (structural)
		{
			SkillUIManager::Instance.RefreshGlobalForUnit(unit);
			SkillUIManager::Instance.RefreshLocalForUnit(unit);
		}
		return;
	}
	SkillStatus* status = SkillStatus::From(unit);
	if (!status)
	{
		return;
	}
	if (!status->HasSkill(skillId))
	{
		std::vector<SkillButton*> buttons = SkillUIManager::Instance.ButtonsForSkill(skillId);
		if (!buttons.empty())
		{
			for (SkillButton* button : buttons)
			{
				if (!button || !button->Button || button->Button->SkillId != skillId)
				{
					continue;
				}
				SkillUIManager::Instance.ReindexButtonUnits(button);
				button->RemoveContribution(unit);
			}
		}
		if (SkillUIManager::Instance.Targeting
			|| SkillUIManager::Instance.PlacementMode)
		{
			const bool affectsTarget = skillId == 0
				|| skillId == SkillUIManager::Instance.TargetingSkill;
			if (affectsTarget)
			{
				auto& pool = SkillUIManager::Instance.TargetingPool;
				pool.erase(std::remove(pool.begin(), pool.end(), UnitKey(unit)), pool.end());
				if (!pool.empty())
				{
					SkillUIManager::Instance.RefreshTargetingCounters();
				}
			}
		}
		if (structural)
		{
			SkillUIManager::Instance.RefreshLocalForUnit(unit);
		}
		return;
	}
	SkillRuntime* runtime = status->GetRuntime(skillId);
	SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!runtime || !data)
	{
		return;
	}
	SkillContribution contribution = BuildContribution(unit, status, skillId, runtime, data);
	SkillUIManager::Instance.SyncRuntimeContribution(unit, skillId);

	int blockingCooldown = 0;
	int unusedRecharge = 0;
	int unusedDuration = 0;
	status->GetEffectiveClockState(data, *runtime,
		blockingCooldown, unusedRecharge, unusedDuration);
	const UnitKey unitKey = MakeUnitKey(unit);
	const int deadline = static_cast<int>(Unsorted::CurrentFrame.get())
		+ blockingCooldown;
	for (auto& [groupId, group] : SkillUIManager::Instance.Groups)
	{
		(void)groupId;
		if (group.Members.find(unitKey) == group.Members.end())
		{
			continue;
		}
		if (blockingCooldown > 0)
		{
			group.Cooldowns.Push(skillId, unitKey, deadline);
		}
		else
		{
			group.Cooldowns.Erase(skillId, unitKey);
		}
	}

	if (structural
		&& (kind == SkillUiChangeKind::SkillGrant
			|| kind == SkillUiChangeKind::SkillRevoke))
	{
		SkillUIManager::Instance.RefreshLocalForUnit(unit);
	}
	if (SkillUIManager::Instance.Targeting
		&& SkillUIManager::Instance.TargetingSkill == skillId)
	{
		auto& pool = SkillUIManager::Instance.TargetingPool;
		auto it = std::find(pool.begin(), pool.end(), UnitKey(unit));
		const bool stillHasSkill = status && status->HasSkill(skillId);
		if (!stillHasSkill && it != pool.end())
		{
			pool.erase(it);
		}
	}

	std::vector<SkillButton*> buttons{};
	if (structural)
	{
		buttons = SkillUIManager::Instance.ButtonsForSkill(skillId);
	}
	else
	{
		auto unitIt = SkillUIManager::Instance.Subscriptions.find(unit->UniqueID);
		if (unitIt != SkillUIManager::Instance.Subscriptions.end())
		{
			auto skillIt = unitIt->second.find(skillId);
			if (skillIt != unitIt->second.end())
			{
				for (const SubscriptionRef& ref : skillIt->second)
				{
					if (SkillUIManager::Instance.FindButtonById(ref.ButtonId)
						&& std::find(buttons.begin(), buttons.end(), SkillUIManager::Instance.FindButtonById(ref.ButtonId)) == buttons.end())
					{
						buttons.push_back(SkillUIManager::Instance.FindButtonById(ref.ButtonId));
					}
				}
			}
		}
	}
	buttons.erase(
		std::remove_if(buttons.begin(), buttons.end(),
			[&](SkillButton* button)
			{
				return !UnitBelongsToButtonPanel(button, unit);
			}),
		buttons.end());
	if (buttons.empty())
	{
		return;
	}
	for (SkillButton* button : buttons)
	{
		if (!button || !button->Button || button->Button->SkillId != skillId)
		{
			continue;
		}
		button->ApplyContribution(unit, &contribution);
	}

}

static SkillAggregate BuildButtonAggregate(
	const ButtonRuntime& button, uint64_t skillId)
{
	SkillAggregate aggregate{};
	for (const auto& [key, contribution] : button.Contributions)
	{
		(void)key;
		if (contribution.SkillId != skillId)
		{
			continue;
		}
		aggregate.Visible = aggregate.Visible || contribution.Visible;
		aggregate.CanCast = aggregate.CanCast || contribution.CanCast;
		TechnoClass* contributionUnit = contribution.Unit.Resolve();
		if (contribution.CanCast && contributionUnit
			&& contributionUnit->IsOwnedByCurrentPlayer)
		{
			aggregate.OwnerCanCast = true;
		}
		if (contribution.Visible && contributionUnit
			&& contributionUnit->IsAlive && !contributionUnit->InLimbo)
		{
			aggregate.TotalCharges += contribution.Charges;
			aggregate.TotalMaxCharges += contribution.EffectiveMaxCharges;
		}
		const int inFlight = (contribution.Active > 0 || contribution.Held > 0
			|| contribution.NoFunds > 0) ? 1 : 0;
		aggregate.TotalOrders += contribution.Orders + inFlight;
		aggregate.TotalActive += contribution.Active;
		aggregate.TotalHeld += contribution.Held;
		aggregate.TotalNoFunds += contribution.NoFunds;
		aggregate.TotalReady += contribution.Ready;
		if (contribution.Visible && contribution.AutoCast)
		{
			++aggregate.TotalAutoCast;
		}
	}
	if (aggregate.TotalHeld > 0)
	{
		aggregate.ProdState = SkillProductionState::OnHoldManual;
	}
	else if (aggregate.TotalActive > 0)
	{
		aggregate.ProdState = SkillProductionState::Producing;
	}
	else if (aggregate.TotalNoFunds > 0)
	{
		aggregate.ProdState = SkillProductionState::OnHoldNoFunds;
	}
	else if (aggregate.TotalReady > 0)
	{
		aggregate.ProdState = SkillProductionState::Ready;
	}
	return aggregate;
}

void SkillUIManager::SyncRuntimeContribution(TechnoClass* unit, uint64_t skillId,
	bool markDirty)
{
	if (!markDirty || !unit || !skillId)
	{
		return;
	}
	const UnitKey key = MakeUnitKey(unit);
	for (auto& [groupId, group] : this->Groups)
	{
		(void)groupId;
		if (group.Members.find(key) != group.Members.end())
		{
			group.Dirty = true;
		}
	}
}

ButtonRuntime* SkillUIManager::EnsureButtonRuntime(const std::string& groupId,
	CommandButtonData* button)
{
	if (groupId.empty() || !button)
	{
		return nullptr;
	}
	auto group = this->Groups.find(groupId);
	if (group == this->Groups.end())
	{
		return nullptr;
	}
	for (ButtonRuntime& runtime : group->second.Buttons)
	{
		if (runtime.Button == button)
		{
			return &runtime;
		}
	}
	ButtonRuntime created{};
	created.SkillId = button->SkillId;
	created.Button = button;
	this->AnyButtonDirty = true;
	group->second.Buttons.push_back(std::move(created));
	return &group->second.Buttons.back();
}

const ButtonRuntime* SkillUIManager::FindButtonRuntime(
	const std::string& groupId, CommandButtonData* button) const
{
	if (groupId.empty() || !button)
	{
		return nullptr;
	}
	auto group = this->Groups.find(groupId);
	if (group == this->Groups.end())
	{
		return nullptr;
	}
	for (const ButtonRuntime& runtime : group->second.Buttons)
	{
		if (runtime.Button == button)
		{
			return &runtime;
		}
	}
	return nullptr;
}

SkillButton::~SkillButton()
{
	SkillUIManager::Instance.UnregisterButton(this);
	SkillUIManager::OnGadgetDestroyed(this);
}

SkillButton::SkillButton(int slot, int x, int y, int width, int height)
	: GadgetClass(x, y, width, height, static_cast<GadgetFlag>(static_cast<int>(GadgetFlag::LeftPress) | static_cast<int>(GadgetFlag::RightPress)), false)
	, Slot(slot)
{
	InstallSkillGadgetVtable(this, false);
}

void SkillButton::EnsureIcon()
{
	if (!this->Button)
	{
		return;
	}
	if (!this->Button->Icon.empty())
	{
		if (!this->Button->IconSHPLoaded)
		{
			this->Button->IconSHPLoaded = true;
			this->Button->IconSHP = FileSystem::LoadSHPFile(this->Button->Icon.c_str());
		}
	}
	else if (!this->Button->IconPCX.empty() && !this->Button->IconLoaded)
	{
		this->Button->IconLoaded = true;
		PCX::Instance->LoadFile(this->Button->IconPCX.c_str());
		this->Button->IconSurface = PCX::Instance->GetSurface(this->Button->IconPCX.c_str());
	}
}

bool SkillButton::HasOtherButtonContribution(TechnoClass* unit) const
{
	if (!unit || !this->Button || !this->GetPanel())
	{
		return false;
	}
	for (SkillButton* button : this->GetPanel()->Buttons)
	{
		if (!button || button == this || !button->Button)
		{
			continue;
		}
		if (button->Button->SkillId != this->Button->SkillId)
		{
			continue;
		}
		const ButtonRuntime* runtime = SkillUIManager::Instance.FindButtonRuntime(
			this->GetPanel()->Group, button->Button);
		if (runtime
			&& runtime->Contributions.find(SkillUIManager::MakeUnitKey(unit))
				!= runtime->Contributions.end())
		{
			return true;
		}
	}
	return false;
}

ButtonRuntime* SkillButton::Runtime()
{
	if (this->IsPassengerButton || !this->GetPanel() || !this->Button)
	{
		return nullptr;
	}
	return SkillUIManager::Instance.EnsureButtonRuntime(
		this->GetPanel()->Group, this->Button);
}

void SkillButton::RefreshAvailability(const std::vector<TechnoClass*>& units)
{
	this->EnsureIcon();
	ButtonRuntime* runtime = this->Runtime();
	if (!runtime)
	{
		this->CastDisabled = false;
		return;
	}

	runtime->Contributions.clear();

	if (this->Button->Action == CommandAction::CastSkill
		&& this->Button->SkillId && !units.empty())
	{
		const SkillTypeData* data = SkillTypeRegistry::Get(this->Button->SkillId);
		for (TechnoClass* unit : units)
		{
			if (!unit || !data)
			{
				continue;
			}
			SkillStatus* status = SkillStatus::From(unit);
			SkillRuntime* skillRuntime = status ? status->GetRuntime(this->Button->SkillId) : nullptr;
			if (skillRuntime)
			{
				runtime->Contributions[SkillUIManager::MakeUnitKey(unit)] = BuildContribution(
					unit, status, this->Button->SkillId, skillRuntime, data);
			}
		}
	}

	runtime->Aggregate = BuildButtonAggregate(*runtime, this->Button->SkillId);
	this->CastDisabled = !runtime->Aggregate.CanCast
		|| !runtime->Aggregate.OwnerCanCast;
	runtime->Dirty = false;
}

SkillClockState SkillButton::ComputeClock(
	const SkillAggregate* aggregate, const SkillTypeData* skill,
	const ButtonRuntime* runtimeOverride) const
{
	SkillClockState clock{};
	if (!skill || !this->Button)
	{
		return clock;
	}

	static const std::map<UnitKey, UnitContribution> emptyContributions{};
	SkillPanel* const panel = this->GetPanel();
	const ButtonRuntime* runtimeButton = runtimeOverride
		? runtimeOverride
		: (panel ? SkillUIManager::Instance.FindButtonRuntime(panel->Group, this->Button) : nullptr);
	const auto& contributions = runtimeButton
		? runtimeButton->Contributions : emptyContributions;
	if (contributions.empty())
	{
		return clock;
	}

	const int frame = static_cast<int>(Unsorted::CurrentFrame.get());
	const bool isProduction = IsProductionSkill(skill);
	const SkillProductionState prodState = aggregate
		? aggregate->ProdState : SkillProductionState::Idle;
	const bool productionBuilding = isProduction
		&& (prodState == SkillProductionState::Producing
			|| prodState == SkillProductionState::OnHoldManual
			|| prodState == SkillProductionState::OnHoldNoFunds);
	if (productionBuilding)
	{
		int liveRemain = -1;
		int liveDuration = 0;
		for (const auto& [unit, contribution] : contributions)
		{
			(void)unit;
			if (!contribution.Production
				|| (contribution.Active <= 0 && contribution.Held <= 0
					&& contribution.NoFunds <= 0 && contribution.Orders <= 0))
			{
				continue;
			}
			const int unitDuration = std::max(1, contribution.ProductionDuration);
			const int progress = std::clamp(
				contribution.Progress, 0, unitDuration);
			const int unitRemain = contribution.ProductionDeadline > 0
				? std::max(0, contribution.ProductionDeadline - frame)
				: std::clamp(unitDuration - progress, 0, unitDuration);
			if (liveRemain < 0 || unitRemain < liveRemain)
			{
				liveRemain = unitRemain;
				liveDuration = unitDuration;
			}
		}
		if (liveRemain >= 0)
		{
			clock.Remain = liveRemain;
			clock.Duration = liveDuration;
			clock.Production = true;
		}
		return clock;
	}

	int nextChargeRemain = -1;
	int nextChargeDuration = 0;
	int maxCooldown = -1;
	const CooldownView* cooldowns = nullptr;
	if (skill->Cooldown > 0 && panel && !panel->Group.empty())
	{
		auto group = SkillUIManager::Instance.Groups.find(panel->Group);
		if (group != SkillUIManager::Instance.Groups.end()
			&& !group->second.Cooldowns.Empty()
			&& group->second.Cooldowns.MaxDeadlineForSkill(this->Button->SkillId) > frame)
		{
			cooldowns = &group->second.Cooldowns;
		}
	}
	const bool checkCharges = (skill->MaxCharges > 0 && skill->ChargeTime > 0)
		|| (aggregate && aggregate->TotalMaxCharges > 0);
	if (!cooldowns && !checkCharges)
	{
		return clock;
	}
	for (const auto& [unit, contribution] : contributions)
	{
		if (cooldowns && contribution.Visible)
		{
			int deadline = 0;
			if (cooldowns->TryGetDeadline(this->Button->SkillId, unit, deadline))
			{
				maxCooldown = std::max(maxCooldown, std::max(0, deadline - frame));
			}
		}
		const int unitMaxCharges = contribution.EffectiveMaxCharges > 0
			? contribution.EffectiveMaxCharges : skill->MaxCharges;
		if (checkCharges && unitMaxCharges > 0 && contribution.Charges < unitMaxCharges)
		{
			const int remain = contribution.ChargeDeadline > 0
				? std::max(0, contribution.ChargeDeadline - frame)
				: std::max(0, contribution.ChargeRemain);
			if (remain > 0 && (nextChargeRemain < 0 || remain < nextChargeRemain))
			{
				nextChargeRemain = remain;
				nextChargeDuration = contribution.ChargeDuration > 0
					? contribution.ChargeDuration
					: (skill->ChargeTime > 0 ? skill->ChargeTime : skill->Cooldown);
			}
		}
	}
	if (nextChargeRemain > 0 && maxCooldown > 0)
	{
		if (nextChargeRemain <= maxCooldown)
		{
			clock.Remain = nextChargeRemain;
			clock.Duration = nextChargeDuration;
		}
		else
		{
			clock.Remain = maxCooldown;
			clock.Duration = skill->Cooldown;
		}
	}
	else if (nextChargeRemain > 0)
	{
		clock.Remain = nextChargeRemain;
		clock.Duration = nextChargeDuration;
	}
	else if (maxCooldown > 0)
	{
		clock.Remain = maxCooldown;
		clock.Duration = skill->Cooldown;
	}
	return clock;
}

void SkillButton::ApplyContribution(TechnoClass* unit,
	const SkillContribution* newValue)
{
	if (!unit || !this->Button || this->Button->Action != CommandAction::CastSkill
		|| !this->Button->SkillId)
	{
		return;
	}
	ButtonRuntime* runtime = this->Runtime();
	if (!runtime)
	{
		return;
	}
	const UnitKey key = SkillUIManager::MakeUnitKey(unit);
	if (newValue)
	{
		runtime->Contributions[key] = *newValue;
	}
	else
	{
		runtime->Contributions.erase(key);
	}
	runtime->Dirty = true;
	SkillUIManager::Instance.AnyButtonDirty = true;

	if (newValue || !this->HasOtherButtonContribution(unit))
	{
		SkillUIManager::Instance.SyncRuntimeContribution(unit,
			this->Button->SkillId);
	}
}

void SkillButton::RemoveContribution(TechnoClass* unit)
{
	if (!unit)
	{
		return;
	}
	ButtonRuntime* runtime = this->Runtime();
	if (!runtime)
	{
		return;
	}
	runtime->Contributions.erase(SkillUIManager::MakeUnitKey(unit));
	runtime->Dirty = true;
	SkillUIManager::Instance.AnyButtonDirty = true;
	if (this->Button && !this->HasOtherButtonContribution(unit))
	{
		SkillUIManager::Instance.SyncRuntimeContribution(unit,
			this->Button->SkillId);
	}
}

static SHPStruct* PanelCloakFallback()
{
	static SHPStruct* fallback = nullptr;
	static bool loaded = false;
	if (!loaded)
	{
		loaded = true;
		fallback = FileSystem::LoadSHPFile("gclock2.shp");
	}
	return fallback;
}

static SHPStruct* PanelDarkenFallback()
{
	static SHPStruct* fallback = nullptr;
	static bool loaded = false;
	if (!loaded)
	{
		loaded = true;
		fallback = FileSystem::LoadSHPFile("darken.shp");
	}
	return fallback;
}

static SHPStruct* EnsurePanelCloak(CommandSetData* set)
{
	if (!set)
	{
		return PanelCloakFallback();
	}
	if (!set->CloakLoaded)
	{
		set->CloakLoaded = true;
		set->CloakSHP = FileSystem::LoadSHPFile(set->Cloak.c_str());
	}
	return set->CloakSHP;
}

static SHPStruct* EnsurePanelDarken(CommandSetData* set)
{
	if (!set)
	{
		return PanelDarkenFallback();
	}
	if (!set->DarkenLoaded)
	{
		set->DarkenLoaded = true;
		set->DarkenSHP = FileSystem::LoadSHPFile(set->Darken.c_str());
	}
	return set->DarkenSHP;
}

static SHPStruct* LoadedPanelCloak(CommandSetData* set)
{
	return set ? set->CloakSHP : PanelCloakFallback();
}

static SHPStruct* LoadedPanelDarken(CommandSetData* set)
{
	return set ? set->DarkenSHP : PanelDarkenFallback();
}

static void DrawButtonClock(DSurface* surface, CommandSetData* set,
	int drawX, int drawY, int width, int height, int remainValue, int durationValue)
{
	SHPStruct* clockSHP = LoadedPanelCloak(set);
	if (!surface || !clockSHP || clockSHP->Frames <= 1)
	{
		return;
	}
	const int duration = std::max(1, durationValue);
	const int remain = std::clamp(remainValue < 0 ? 0 : remainValue, 0, duration);
	const float progress = 1.0f - static_cast<float>(remain) / static_cast<float>(duration);
	const int lastFrame = std::max(1, static_cast<int>(clockSHP->Frames) - 1);
	const int frame = std::clamp(
		1 + static_cast<int>(progress * static_cast<float>(lastFrame - 1)),
		1, lastFrame);
	Point2D location{ drawX, drawY };
	RectangleStruct bounds{ 0, 0, drawX + width, drawY + height };
	surface->DrawSHP(FileSystem::SIDEBAR_PAL, clockSHP, frame,
		&location, &bounds, BlitterFlags::bf_400 | BlitterFlags::TransLucent50,
		0, 0, ZGradient::Ground, 1000, 0, nullptr, 0, 0, 0);
}

bool SkillButton::Draw(bool forced)
{
	const int drawX = this->SidebarSurface
		? this->X - DSurface::SidebarBounds().X
		: this->X - this->SurfaceOffsetX;
	const int drawY = this->SidebarSurface
		? this->Y
		: this->Y - this->SurfaceOffsetY;
	if (this->UiHidden || !this->LayoutVisible)
	{
		return false;
	}
	SkillPanel* const panel = this->GetPanel();
	if (panel && !panel->Global && !panel->IndependentLocal
		&& !SkillUIManager::Instance.DisplayedGroup.empty()
		&& panel->Group != SkillUIManager::Instance.DisplayedGroup)
	{
		return false;
	}
	if (!forced)
	{
		return false;
	}

	if ((!SkillUIManager::Instance.Visible && !this->GlobalPanel)
		|| !this->Button)
	{
		return false;
	}

	const bool cast = this->Button->Action == CommandAction::CastSkill;
	const uint64_t skillId = this->Button->SkillId;
	SkillTypeData* skill = nullptr;
	const ButtonRuntime* runtimeButton = nullptr;
	if (cast && panel)
	{
		runtimeButton = SkillUIManager::Instance.FindButtonRuntime(
			panel->Group, this->Button);
	}

	if (cast)
	{
		skill = SkillTypeRegistry::Get(skillId);
		if (!skill || !runtimeButton || runtimeButton->Contributions.empty()
			|| !runtimeButton->Aggregate.Visible)
		{
			return false;
		}
	}

	const SkillAggregate* aggregate = runtimeButton
		? &runtimeButton->Aggregate : nullptr;
	int totalCharges = aggregate ? aggregate->TotalCharges : 0;
	const bool hasChargeDisplay = cast && skill
		&& (skill->MaxCharges > 0 || (aggregate && aggregate->TotalMaxCharges > 0));
	const bool noCharges = hasChargeDisplay && totalCharges <= 0;
	const bool isProduction = cast && skill && IsProductionSkill(skill);
	SkillProductionState prodState = aggregate
		? aggregate->ProdState : SkillProductionState::Idle;
	const bool productionBuilding = isProduction
		&& (prodState == SkillProductionState::Producing
			|| prodState == SkillProductionState::OnHoldManual
			|| prodState == SkillProductionState::OnHoldNoFunds);
	int totalOrders = aggregate ? aggregate->TotalOrders : 0;
	int totalReady = aggregate ? aggregate->TotalReady : 0;
	DSurface* surface = this->SidebarSurface ? DSurface::Sidebar : DSurface::Composite;
	if (!surface)
	{
		return false;
	}
	RectangleStruct rect{ drawX, drawY, this->Width, this->Height };
	if (!this->Button->Background.empty() && !this->Button->BackgroundSHPLoaded)
	{
		this->Button->BackgroundSHPLoaded = true;
		this->Button->BackgroundSHP = FileSystem::LoadSHPFile(this->Button->Background.c_str());
	}
	if (this->Button->DrawBackground)
	{
		surface->FillRect(&rect, Drawing::RGB_To_Int(32, 32, 32));
	}
	if (this->Button->BackgroundSHP)
	{
		Point2D location{ drawX, drawY };
		RectangleStruct bounds = surface->GetRect();
		ConvertClass* bgPalette = this->Button->BackgroundPalette.empty()
			? FileSystem::CAMEO_PAL : LookupPanelPalette(this->Button->BackgroundPalette);
		surface->DrawSHP(bgPalette, this->Button->BackgroundSHP,
			this->Button->BackgroundFrame, &location, &bounds,
			BlitterFlags::bf_400, 0, 0, ZGradient::Ground, 1000,
			0, nullptr, 0, 0, 0);
	}
	if (this->Button->IconSHP)
	{
		Point2D location{ drawX, drawY };
		RectangleStruct bounds = surface->GetRect();
		surface->DrawSHP(FileSystem::CAMEO_PAL, this->Button->IconSHP,
			this->Button->IconFrame, &location, &bounds,
			BlitterFlags::bf_400, 0, 0, ZGradient::Ground, 1000,
			0, nullptr, 0, 0, 0);
	}
	else if (!this->Button->IconPCX.empty() && this->Button->IconSurface)
	{
		RectangleStruct iconRect{ drawX, drawY, this->Width, this->Height };
		PCX::Instance->BlitToSurface(&iconRect, surface, this->Button->IconSurface);
	}
	const bool castBlocked = cast && this->CastDisabled;
	if (noCharges || castBlocked)
	{
		CommandSetData* panelSet = panel ? panel->Set : nullptr;
		SHPStruct* darken = LoadedPanelDarken(panelSet);
		if (darken)
		{
			Point2D location{ drawX, drawY };
			RectangleStruct bounds{ 0, 0,
				drawX + this->Width, drawY + this->Height };
			surface->DrawSHP(FileSystem::SIDEBAR_PAL, darken, 0, &location, &bounds,
				BlitterFlags::bf_400 | BlitterFlags::Darken, 0, 0,
				ZGradient::Ground, 1000, 0, nullptr, 0, 0, 0);
		}
	}
	const SkillClockState clock = this->ComputeClock(aggregate, skill, runtimeButton);

	InfoEffect::Snapshot infoValues{};
	const InfoData* infoData = nullptr;
	ColorStruct infoHouseColor = Colors::Empty;
	if (this->Button->Info.Enable && panel)
	{
		TechnoClass* infoUnit = SkillUIManager::Instance.PanelRepresentative(panel->Group);
		if (!infoUnit || !infoUnit->IsAlive || infoUnit->InLimbo)
		{
			infoUnit = nullptr;
			auto groupIt = SkillUIManager::Instance.Groups.find(panel->Group);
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
		if (infoUnit)
		{
			AttachEffect* aem = GetAEManager<TechnoExt>(infoUnit);
			infoData = &this->Button->Info;
			infoHouseColor = infoUnit->Owner ? infoUnit->Owner->LaserColor : Colors::Empty;
			infoValues = InfoEffect::Resolve(aem, *infoData);
		}
	}

	if (clock.Remain > 0 || (clock.Production && clock.Remain >= 0))
	{
		DrawButtonClock(surface,
			panel ? panel->Set : nullptr,
			drawX, drawY, this->Width, this->Height,
			clock.Remain, clock.Duration);
	}

	if (isProduction)
	{
		const wchar_t* label = nullptr;
		COLORREF color = Drawing::RGB_To_Int(220, 220, 220);
		switch (prodState)
		{
		case SkillProductionState::OnHoldManual:
			label = L"HOLD";
			color = Drawing::RGB_To_Int(255, 220, 80);
			break;
		case SkillProductionState::OnHoldNoFunds:
			label = L"NO FUNDS";
			color = Drawing::RGB_To_Int(255, 80, 80);
			break;
		default:
			break;
		}
		if (label)
		{
			RectangleStruct fullBounds = surface->GetRect();
			Point2D labelPos{ drawX + 2, drawY + this->Height - 14 };
			surface->DrawText(label, &fullBounds, &labelPos, color, 0,
				TextPrintType::Point8 | TextPrintType::FullShadow);
		}
	}
	const bool frameBlocked = noCharges || castBlocked;
	const bool frameHighlighted = SkillUIManager::Instance.GetCurrentButton() == this;
	const bool drawFrame = !this->SidebarSurface
		|| (frameHighlighted && !frameBlocked);
	if (drawFrame)
	{
		surface->DrawRect(&rect, frameBlocked
			? Drawing::RGB_To_Int(90, 90, 90)
			: (frameHighlighted
				? Drawing::RGB_To_Int(240, 220, 120)
				: Drawing::RGB_To_Int(180, 180, 180)));
	}

	RectangleStruct bounds = surface->GetRect();
	wchar_t numberBuf[32]{};

	if (cast && clock.Remain > 0)
	{
		swprintf_s(numberBuf, L"%d", clock.Remain);
		Point2D cooldownPos{ drawX + 2, drawY + this->Height - 14 };
		surface->DrawText(numberBuf, &bounds, &cooldownPos,
			Drawing::RGB_To_Int(255, 220, 120), 0,
			TextPrintType::Point8 | TextPrintType::FullShadow);
	}

	if (hasChargeDisplay)
	{
		const int len = swprintf_s(numberBuf, L"x%d", totalCharges);
		const int boxWidth = 6 * std::max(1, len) + 4;
		RectangleStruct bg{ drawX + this->Width - boxWidth - 2, drawY + this->Height - 14, boxWidth, 12 };
		surface->FillRect(&bg, Drawing::RGB_To_Int(0, 0, 0));
		Point2D chargesPos{ bg.X + 2, bg.Y + 1 };
		const COLORREF chargeColor = noCharges
			? Drawing::RGB_To_Int(45, 45, 45)
			: Drawing::RGB_To_Int(80, 255, 80);
		surface->DrawText(numberBuf, &bounds, &chargesPos, chargeColor, 0,
			TextPrintType::Point8 | TextPrintType::FullShadow);
	}

	if (isProduction)
	{
		const int total = totalOrders;
		if (total > 1 || (total == 1 && !productionBuilding))
		{
			const int len = swprintf_s(numberBuf, L"%d", total);
			Point2D countPos{ drawX + this->Width - 14, drawY + 2 };
			const int countBoxWidth = 6 * std::max(1, len) + 4;
			RectangleStruct countBg{ countPos.X - 2, countPos.Y - 1,
				countBoxWidth, 12 };
			surface->FillRect(&countBg, Drawing::RGB_To_Int(0, 0, 0));
			surface->DrawText(numberBuf, &bounds, &countPos,
				Drawing::RGB_To_Int(255, 255, 0), 0,
				TextPrintType::Point8 | TextPrintType::FullShadow);
		}
		if (totalReady > 0)
		{
			const int len = swprintf_s(numberBuf, L"%d", totalReady);
			const int boxWidth = 6 * std::max(1, len) + 4;
			RectangleStruct bg{ drawX + 2, drawY + 5, boxWidth, 12 };
			surface->FillRect(&bg, Drawing::RGB_To_Int(0, 0, 0));
			Point2D readyPos{ bg.X + 2, drawY + 2 };
			surface->DrawText(numberBuf, &bounds, &readyPos,
				Drawing::RGB_To_Int(80, 255, 80), 0,
				TextPrintType::Point8 | TextPrintType::FullShadow);
		}
	}
	if (infoData)
	{
		RectangleStruct infoBounds = surface->GetRect();
		const Point2D infoPos{ drawX + this->Width / 2, drawY + this->Height };
		if (infoValues.HasCounter)
		{
			InfoEffect::PrintInfoNumber(static_cast<int>(infoValues.Counter),
				infoHouseColor, infoPos, infoData->Counter, surface, &infoBounds);
		}
		if (infoValues.HasStack)
		{
			InfoEffect::PrintInfoNumber(infoValues.Stack,
				infoHouseColor, infoPos, infoData->Stack, surface, &infoBounds);
		}
		if (infoValues.HasInitDelay)
		{
			InfoEffect::PrintInfoNumber(infoValues.InitDelay,
				infoHouseColor, infoPos, infoData->InitDelay, surface, &infoBounds);
		}
		if (infoValues.HasClock)
		{
			DrawButtonClock(surface,
				this->GetPanel() ? this->GetPanel()->Set : nullptr,
				drawX, drawY, this->Width, this->Height,
				infoValues.ClockRemain, infoValues.ClockDuration);
		}
	}

	bool autoCastOn = cast && skill && skill->AutoCast
		&& aggregate && aggregate->TotalAutoCast > 0;
	if (autoCastOn)
	{
		RectangleStruct dot{ drawX + 4, drawY + this->Height - 8, 4, 4 };
		surface->FillRect(&dot, Drawing::RGB_To_Int(80, 255, 80));
	}

	if (this->IsPassengerButton)
	{
		if (TechnoClass* member = this->MemberKey.Resolve())
		{
			TechnoTypeClass* memberType = member->GetTechnoType();
			const int maxHp = memberType ? std::max(1, memberType->Strength) : 1;
			const int curHp = std::clamp(member->Health, 0, maxHp);
			const int barMaxW = std::max(4, this->Width - 6);
			const int barFillW = std::clamp(
				static_cast<int>((static_cast<long long>(barMaxW) * curHp + maxHp - 1) / maxHp),
				1, barMaxW);
			RectangleStruct barBg{ drawX + 3, drawY + this->Height - 6, barMaxW, 3 };
			surface->FillRect(&barBg, Drawing::RGB_To_Int(12, 12, 12));
			const double ratio = static_cast<double>(curHp) / static_cast<double>(maxHp);
			const COLORREF hpColor = ratio > 0.5
				? Drawing::RGB_To_Int(60, 235, 60)
				: (ratio > 0.25
					? Drawing::RGB_To_Int(245, 215, 50)
					: Drawing::RGB_To_Int(235, 55, 55));
			RectangleStruct barFill{ drawX + 3, drawY + this->Height - 6, barFillW, 3 };
			surface->FillRect(&barFill, hpColor);

			if (member->Veterancy.IsElite() || member->Veterancy.IsVeteran())
			{
				const bool elite = member->Veterancy.IsElite();
				const wchar_t* badge = elite ? L"**" : L"*";
				Point2D badgePos{ drawX + this->Width - (elite ? 15 : 9), drawY + 1 };
				surface->DrawText(badge, &bounds, &badgePos,
					elite ? Drawing::RGB_To_Int(255, 215, 60) : Drawing::RGB_To_Int(210, 225, 255),
					0, TextPrintType::Point8 | TextPrintType::FullShadow);
			}
		}
	}

	return true;
}
const wchar_t* SkillButton::GetTooltipText()
{
	if (this->IsPassengerButton)
	{
		this->DynamicTooltipText.clear();
		TechnoClass* member = this->MemberKey.Resolve();
		TechnoTypeClass* memberType = member ? member->GetTechnoType() : nullptr;
		if (!member || !memberType)
		{
			return L"";
		}
		if (memberType->UIName && *memberType->UIName)
		{
			this->DynamicTooltipText = memberType->UIName;
		}
		else if (memberType->Name[0] != '\0')
		{
			this->DynamicTooltipText = String2WString(memberType->Name);
		}
		else
		{
			this->DynamicTooltipText = String2WString(memberType->ID);
		}
		const int maxHp = std::max(1, memberType->Strength);
		const int curHp = std::clamp(member->Health, 0, maxHp);
		this->DynamicTooltipText += L" [" + std::to_wstring(curHp)
			+ L"/" + std::to_wstring(maxHp) + L"]";
		return this->DynamicTooltipText.c_str();
	}

	if (!this->Button)
	{
		return L"";
	}

	std::wstring text{};
	if (!this->Button->UIName.empty())
	{
		if (!this->Button->UITextLoaded)
		{
			this->Button->UITextLoaded = true;
			const wchar_t* csf = StringTable::LoadString(this->Button->UIName.c_str());
			if (csf && *csf && std::wcsncmp(csf, L"MISSING:", 8) != 0)
			{
				this->Button->UIText = csf;
			}
		}
		if (this->Button->UIText)
		{
			text = this->Button->UIText;
		}
	}

	if (text.empty())
	{
		std::string label = this->Button->Text;
		if (label.empty())
		{
			if (this->Button->Action == CommandAction::CastSkill && this->Button->SkillId != 0)
			{
				SkillTypeData* skill = SkillTypeRegistry::Get(this->Button->SkillId);
				if (skill)
				{
					label = skill->Name.empty() ? skill->ID : skill->Name;
				}
			}
			if (label.empty())
			{
				label = this->Button->ID;
			}
		}
		text = String2WString(label);
	}

	if (this->Button->Action == CommandAction::CastSkill && this->Button->SkillId != 0)
	{
		const SkillTypeData* skill = SkillTypeRegistry::Get(this->Button->SkillId);
		HouseClass* owner = nullptr;
		if (ButtonRuntime* runtime = this->Runtime())
		{
			for (const auto& [key, contribution] : runtime->Contributions)
			{
				(void)contribution;
				if (TechnoClass* unit = key.Resolve())
				{
					owner = unit->Owner;
					break;
				}
			}
		}
		const int moneyCost = ResolveSkillMoneyCost(skill, owner);
		if (moneyCost > 0)
		{
			if (!text.empty())
			{
				text += L"\n";
			}
			text += L"$" + std::to_wstring(moneyCost);
		}
	}

	this->Button->TooltipText = text;
	return this->Button->TooltipText.c_str();
}

void SkillButton::OnMouseEnter()
{
	SkillUIManager::Instance.SetCurrentButton(this);
	if (this->SidebarSurface)
	{
		OriginalSidebar::MarkDirty();
	}
	if (CCToolTip* toolTip = CCToolTip::Instance)
	{
		toolTip->SaveTimerDelay();
		toolTip->SetTimerDelay(0);
	}
	if (MouseClass* mouse = MouseClass::Instance)
	{
		mouse->UpdateCursor(MouseCursorType::Default, false);
	}
}

void SkillButton::OnMouseLeave()
{
	SkillUIManager::Instance.ClearCurrentButton(this);
	if (this->SidebarSurface)
	{
		OriginalSidebar::MarkDirty();
	}
	if (CCToolTip* toolTip = CCToolTip::Instance)
	{
		toolTip->RestoreTimeDelay();
	}
	if (MouseClass* mouse = MouseClass::Instance)
	{
		mouse->UpdateCursor(MouseCursorType::Default, false);
	}
}

bool SkillButton::Action(GadgetFlag flags, DWORD* pKey, KeyModifier modifier)
{
	if (!this->LayoutVisible)
	{
		return false;
	}
	if (this->SidebarSurface)
	{
		OriginalSidebar::MarkDirty();
	}
	if (!SkillUIManager::Instance.Visible
		&& !(this->GetPanel() && this->GetPanel()->Global))
	{
		return false;
	}
	if (this->GetPanel() && !this->GetPanel()->Global
		&& !this->GetPanel()->IndependentLocal
		&& !SkillUIManager::Instance.DisplayedGroup.empty()
		&& this->GetPanel()->Group != SkillUIManager::Instance.DisplayedGroup)
	{
		return false;
	}

	if (static_cast<int>(flags) & static_cast<int>(GadgetFlag::LeftPress))
	{
		const bool castButton = this->Button
			&& this->Button->Action == CommandAction::CastSkill;
		if (!castButton || !this->CastDisabled)
		{
			SkillUIManager::Instance.OnButtonClick(this);
		}
	}
	else if (static_cast<int>(flags) & static_cast<int>(GadgetFlag::RightPress))
	{
		SkillUIManager::Instance.OnButtonRightClick(this);
	}
	return CallEngineGadgetAction(this, flags, pKey, modifier);
}

SkillBar::~SkillBar()
{
	SkillUIManager::OnGadgetDestroyed(this);
}

SkillBar::SkillBar(int x, int y, int width, int height)
	: GadgetClass(x, y, width, height, static_cast<GadgetFlag>(0), false)
{
	InstallSkillGadgetVtable(this, true);
}

namespace
{
	std::map<std::string, ConvertClass*>& PanelPaletteCache()
	{
		static std::map<std::string, ConvertClass*> cache{};
		return cache;
	}

	void ClearPanelPaletteCache()
	{
		auto& cache = PanelPaletteCache();
		for (auto& [name, convert] : cache)
		{
			(void)name;
			if (convert && convert != FileSystem::PALETTE_PAL)
			{
				GameDelete(convert);
			}
		}
		cache.clear();
	}

	ConvertClass* LookupPanelPalette(const std::string& name)
	{
		if (name.empty())
		{
			return FileSystem::PALETTE_PAL;
		}
		auto it = PanelPaletteCache().find(name);
		return it == PanelPaletteCache().end()
			? FileSystem::PALETTE_PAL : it->second;
	}

	ConvertClass* GetPanelPalette(const std::string& name)
	{
		if (name.empty())
		{
			return FileSystem::PALETTE_PAL;
		}
		auto& cache = PanelPaletteCache();
		auto it = cache.find(name);
		if (it != cache.end())
		{
			return it->second;
		}
		BytePalette* raw = FileSystem::AllocatePalette(name.c_str());
		ConvertClass* convert = nullptr;
		if (raw)
		{
			convert = GameCreate<ConvertClass>(*raw, *raw, DSurface::Primary, 1, false);
			GameDelete(raw);
		}
		if (!convert)
		{
			convert = FileSystem::PALETTE_PAL;
		}
		cache[name] = convert;
		return convert;
	}

	void EnsurePanelAssets(CommandSetData* set)
	{
		if (set && !set->Background.empty() && !set->BackgroundLoaded)
		{
			set->BackgroundLoaded = true;
			set->BackgroundSHP = FileSystem::LoadSHPFile(set->Background.c_str());
		}
		EnsurePanelCloak(set);
		EnsurePanelDarken(set);
		if (set)
		{
			GetPanelPalette(set->Palette);
		}
		EnsurePanelCloak(nullptr);
		EnsurePanelDarken(nullptr);
	}

	void EnsurePanelAssets(const std::vector<CommandSetData*>& sets)
	{
		for (CommandSetData* set : sets)
		{
			EnsurePanelAssets(set);
		}
		EnsurePanelAssets(nullptr);
	}
}

bool SkillBar::Draw(bool forced)
{
	(void)forced;
	// GScreenClass::Input sets LogicalSurface (DSurface::Temp) to HiddenSurface
	// and calls Draw_Me(false) before TacticalMap overwrites CompositeSurface.
	// Only draw during the actual GScreenClass::Render pass.
	if (this->SidebarSurface || DSurface::Temp.get() != DSurface::Composite.get())
	{
		return false;
	}
	if (!this->DrawBackground())
	{
		return false;
	}
	this->DrawButtons();
	return true;
}

bool SkillBar::DrawBackground()
{
	SkillPanel* panel = this->GetPanel();
	if (!panel || panel->Presentation != SkillPanelPresentation::Screen
		|| !panel->Set || panel->Buttons.empty())
	{
		return false;
	}
	const int drawX = this->SidebarSurface
		? this->X - DSurface::SidebarBounds().X
		: this->X - this->SurfaceOffsetX;
	const int drawY = this->SidebarSurface
		? this->Y
		: this->Y - this->SurfaceOffsetY;
	if (!panel->Global
		&& !panel->IndependentLocal
		&& !SkillUIManager::Instance.DisplayedGroup.empty()
		&& panel->Group != SkillUIManager::Instance.DisplayedGroup)
	{
		return false;
	}
	if (this->UiHidden || (!SkillUIManager::Instance.Visible && !this->GlobalPanel))
	{
		return false;
	}

#ifdef _DEBUG
	const auto drawStart = std::chrono::steady_clock::now();
#endif
	DSurface* surface = this->SidebarSurface ? DSurface::Sidebar : DSurface::Composite;
	RectangleStruct rect{ drawX, drawY, this->Width, this->Height };
	CommandSetData* set = panel->Set;
	bool drewBackground = false;
	if (set && set->BackgroundSHP)
	{
		Point2D location{ drawX, drawY };
		RectangleStruct bounds = surface->GetRect();
		surface->DrawSHP(LookupPanelPalette(set->Palette), set->BackgroundSHP, 0,
			&location, &bounds, BlitterFlags::bf_400, 0, 0,
			ZGradient::Ground, 1000, 0, nullptr, 0, 0, 0);
		drewBackground = true;
	}
	const bool drawSystemBg = set && set->DrawBackgroundSpecified
		? set->DrawBackground
		: SkillUIManager::Instance.DrawDefaultBackground;
	if (!drewBackground && !this->SidebarSurface && drawSystemBg)
	{
		surface->FillRect(&rect, Drawing::RGB_To_Int(18, 18, 18));
		surface->DrawRect(&rect, Drawing::RGB_To_Int(80, 80, 80));
	}

#ifdef _DEBUG
	SkillPerf::DrawUs += static_cast<uint64_t>(
		std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - drawStart).count());
#endif
	return true;
}

void SkillBar::DrawButtons()
{
	const std::vector<SkillButton*>* buttonList = this->GetPanel()
		? &this->GetPanel()->Buttons : nullptr;
	if (!buttonList)
	{
		return;
	}
	for (SkillButton* button : *buttonList)
	{
		if (button)
		{
			button->Draw(true);
		}
	}
}

bool SkillBar::Clicked(DWORD* pKey, GadgetFlag flags, int x, int y, KeyModifier modifier)
{
	return false;
}

void SkillUIManager::ResetTargetingState()
{
	this->Targeting = false;
	this->TargetingRepeat = false;
	this->PlacementMode = false;
	this->PlacementSkill = 0;
	this->TargetingSkill = 0;
	this->TargetingKind = 0;
	this->RepeatRemaining = 0;
	this->TargetingPool.clear();
	this->TargetingSingle = false;
	this->TargetingWaitRelease = true;
	this->SuppressNextClick = false;
	this->SuppressNextRightRelease = false;
	this->TargetClickCell = {};
	this->TargetClickObject = TargetClass();
	this->TargetClickCellValid = false;
}

void SkillUIManager::RefreshTargetingCounters()
{
	if (this->TargetingPool.empty())
	{
		this->TargetingSingle = false;
		this->RepeatRemaining = 0;
		return;
	}
	this->TargetingSingle = this->TargetingSingle || this->TargetingPool.size() == 1;
	this->RepeatRemaining = 0;
	const SkillTypeData* data = SkillTypeRegistry::Get(this->TargetingSkill);
	if (!data || data->SpawnType.empty())
	{
		return;
	}
	for (TechnoClass* unit : ResolveUnitKeys(this->TargetingPool))
	{
		SkillStatus* status = SkillStatus::From(unit);
		if (status)
		{
			this->RepeatRemaining += status->GetReadyNextCount(this->TargetingSkill);
		}
	}
}

void SkillUIManager::DetachReferences()
{
	// Registries are about to be cleared. Tear down every panel/button/reference
	// first so no UI object can read a dead CommandSetData/SkillTypeData.
	this->InitClear();
}

void SkillUIManager::InitClear()
{
	ClearSkillPreviewResourceCache();
	ClearPanelPaletteCache();
	ResetCustomCursorsCache();
	ClearLiveUnitIndex();
	g_RangeCircleGeometry = {};
	g_RangeCircleGeometryNext = 0;
	this->RetiredUnits.clear();
	this->ClearAllClientCasterReservations();
	this->ResetTargetingState();
	SkillStatus::ClearReportCaches();
	this->ClearCurrentButton();
	OriginalSidebar::Reset();
	for (SkillPanel& panel : this->Panels)
	{
		this->ReleasePanelButtons(panel);
		if (panel.Bar)
		{
			SetGadgetInGScreen(panel.Bar, panel.Bar->InGScreen, false);
			GameDelete(panel.Bar);
			panel.Bar = nullptr;
		}
	}
	this->Panels.clear();
	this->PanelsById.clear();
	this->ButtonsById.clear();
	this->ActivePanels.clear();
	this->Subscriptions.clear();

	this->SkillUiEvents.clear();
	this->GroupPresets.clear();
	this->Groups.clear();
	this->GroupCreationOrder.clear();
	this->UnitCreationOrder.clear();
	this->NextUnitCreationOrder = 0;
	this->GlobalCarrierIndex.clear();
	this->DirtyGlobalGroups.clear();
	this->DirtyGlobalGroups.insert(this->GlobalAllGroupsKey);
	this->InvalidateMask = 0;
	this->GlobalSetsReady = false;
	this->AnyButtonDirty = false;
	this->HasUnitAnchoredPanels = false;
	this->DisplayedGroup.clear();
	this->DisplayPinned = false;
	this->Visible = false;
	this->SelectedUnits.clear();
	this->SelectedUnitIds.clear();
	this->LastSelectedCount = -1;
	this->ActiveOverrides.clear();
	this->DefaultPassengerSets.clear();
	this->DrawDefaultBackground = true;
}

void SkillUIManager::EnsureDynamicPanel(SkillPanel& panel)
{
	if (panel.Bar)
	{
		return;
	}
	const bool global = panel.Global;
	panel.Bar = GameCreate<SkillBar>(0, 0, 10, 10);
	if (panel.Bar)
	{
		panel.Bar->PanelId = this->EnsurePanelId(panel);
		panel.Bar->GlobalPanel = global;
		panel.Bar->SetUiHidden(true);
		SetGadgetInGScreen(panel.Bar, panel.Bar->InGScreen,
			panel.Presentation == SkillPanelPresentation::Screen);
	}
}

void SkillUIManager::InitIO()
{
	this->InitClear();

	INIBufferReader* reader = INI::GetSection(INI::Rules, "SkillUI");
	auto appendUniqueSets = [&](const std::vector<std::string>& list)
	{
		for (const std::string& item : list)
		{
			if (item.empty())
			{
				continue;
			}
			const bool exists = std::any_of(
				this->DefaultPassengerSets.begin(), this->DefaultPassengerSets.end(),
				[&](const std::string& existing)
				{
					return _stricmp(existing.c_str(), item.c_str()) == 0;
				});
			if (!exists)
			{
				this->DefaultPassengerSets.push_back(item);
			}
		}
	};
	if (General::Data())
	{
		appendUniqueSets(General::Data()->DefaultPassengerSets);
	}
	if (reader)
	{
		this->ButtonWidth = reader->Get("UI.ButtonWidth", this->ButtonWidth);
		this->ButtonHeight = reader->Get("UI.ButtonHeight", this->ButtonHeight);
		this->Spacing = reader->Get("UI.Spacing", this->Spacing);
		this->FocusKey = reader->Get("UI.FocusKey", this->FocusKey);
		bool drawDefaultBg = this->DrawDefaultBackground;
		if (reader->TryGet("UI.DrawBackground", drawDefaultBg)
			|| reader->TryGet("UI.SystemBackground", drawDefaultBg)
			|| reader->TryGet("UI.DefaultBackground", drawDefaultBg))
		{
			this->DrawDefaultBackground = drawDefaultBg;
		}
		appendUniqueSets(reader->GetList<std::string>("DefaultPassengerSet", std::vector<std::string>{}));
		appendUniqueSets(reader->GetList<std::string>("DefaultPassengerSets", std::vector<std::string>{}));
		appendUniqueSets(reader->GetList<std::string>("UI.PassengerSet", std::vector<std::string>{}));
		appendUniqueSets(reader->GetList<std::string>("UI.PassengerSets", std::vector<std::string>{}));
	}

	this->ButtonWidth = ClampInt(this->ButtonWidth, 16, 128);
	this->ButtonHeight = ClampInt(this->ButtonHeight, 16, 128);
	this->Spacing = ClampInt(this->Spacing, 0, 32);
	this->FocusKey = ClampInt(this->FocusKey, 1, 255);

	SkillValidate::ValidateLoadedRules(this->DefaultPassengerSets);
}

void SkillUIManager::RemoveUnit(TechnoClass* unit)
{
	if (!unit)
	{
		return;
	}
	UnindexLiveUnit(unit);
	const UnitKey removalKey = MakeUnitKey(unit);
	if (this->RetiredUnits.find(removalKey) != this->RetiredUnits.end())
	{
		return;
	}
	this->RetiredUnits.insert(removalKey);
	SkillStatus::OnObjectRemoved(unit);
	this->SkillUiEvents.erase(
		std::remove_if(this->SkillUiEvents.begin(), this->SkillUiEvents.end(),
			[&](const SkillUiEvent& event)
			{
				return event.Key == removalKey;
			}),
		this->SkillUiEvents.end());
	const bool tracked =
		this->Subscriptions.find(unit->UniqueID) != this->Subscriptions.end()
		|| this->IsUnitSelected(removalKey)
		|| std::find(this->TargetingPool.begin(), this->TargetingPool.end(), removalKey)
			!= this->TargetingPool.end()
		|| this->GlobalCarrierIndex.find(removalKey) != this->GlobalCarrierIndex.end()
		|| !this->ButtonsForUnit(unit).empty()
		|| std::any_of(this->Groups.begin(), this->Groups.end(),
			[&](const auto& entry)
			{
				return entry.second.Members.find(removalKey) != entry.second.Members.end();
			});
	if (!tracked)
	{
		this->UnitCreationOrder.erase(removalKey);
		return;
	}

	this->RemoveLocalUnit(unit);
	auto removeUnitKey = [&](std::vector<UnitKey>& units)
	{
		units.erase(std::remove(units.begin(), units.end(), removalKey), units.end());
	};
	const std::vector<SkillButton*> buttons = this->ButtonsForUnit(unit);
	if (!buttons.empty())
	{
		for (SkillButton* button : buttons)
		{
			if (!button)
			{
				continue;
			}
			button->RemoveContribution(unit);
			this->ReindexButtonUnits(button);
		}
	}

	this->Subscriptions.erase(unit->UniqueID);
	SkillUIManager::UnregisterGlobalUnit(unit);
	this->Invalidate(SkillInvalidateReason::LocalGroups);
	removeUnitKey(this->SelectedUnits);
	this->SelectedUnitIds.erase(removalKey.UniqueID);
	const bool hadTargetState = this->Targeting || this->PlacementMode;
	removeUnitKey(this->TargetingPool);
	if (hadTargetState && !this->TargetingPool.empty())
	{
		this->RefreshTargetingCounters();
	}
}

void SkillUIManager::Hide()
{
	this->CancelPendingForUnits();
	this->ResetTargetingState();
	this->Subscriptions.clear();
	this->SkillUiEvents.erase(
		std::remove_if(this->SkillUiEvents.begin(), this->SkillUiEvents.end(),
			[](const SkillUiEvent& event)
			{
				return event.Type == SkillUiEventType::SkillReport;
			}),
		this->SkillUiEvents.end());
	this->ActiveOverrides.clear();
	this->CommitPresentationState(true);
	OriginalSidebar::Invalidate();
}

namespace
{
	bool IsGameWindowForeground()
	{
		HWND mainWnd = Game::hWnd;
		if (!mainWnd)
		{
			return Game::IsFocused;
		}
		HWND fg = GetForegroundWindow();
		return fg != nullptr && (fg == mainWnd || IsChild(mainWnd, fg) != FALSE);
	}

	int ResolveExplicitOrOverrideTab(const SkillPanel& panel, const CommandButtonData* button)
	{
		if (button && button->OverrideGoTo >= 0 && button->OverrideGoTo < 4)
		{
			return button->OverrideGoTo;
		}
		if (panel.Set && panel.Set->OriginalTab >= 0 && panel.Set->OriginalTab < 4)
		{
			return panel.Set->OriginalTab;
		}
		const SkillGroupData* group = SkillGroupRegistry::Find(panel.Group);
		if (group && group->OriginalTab >= 0 && group->OriginalTab < 4)
		{
			return group->OriginalTab;
		}
		if (SkillUIManager::PanelOverrideActive(panel))
		{
			return 0;
		}
		return -1;
	}
}

bool SkillUIManager::IsGameplayMouseAllowed()
{
	return Game::IsActive
		&& IsGameWindowForeground()
		&& Make_Global<int>(0xA8ED8C) == 0
		&& !Make_Global<bool>(0xA8ED9C);
}

bool SkillUIManager::IsGameplayKeyboardAllowed()
{
	return IsGameplayMouseAllowed()
		&& !MessageListClass::Instance->IsEdit;
}

void SkillUIManager::ProcessHotkeys()
{
	static std::map<int, bool> wasDown{};
	static std::map<int, bool> tabWasDown{};
	static int lastActiveTab = -1;
	const int tabKeys[4] = { 'Q', 'W', 'E', 'R' };

	if (!IsGameplayKeyboardAllowed())
	{
		for (int tab = 0; tab < 4; ++tab)
		{
			tabWasDown[tabKeys[tab]] = (GetAsyncKeyState(tabKeys[tab]) & 0x8000) != 0;
		}
		for (auto& [vk, prev] : wasDown)
		{
			prev = (GetAsyncKeyState(vk) & 0x8000) != 0;
		}
		return;
	}

	if (SidebarClass* sidebar = SidebarClass::Instance)
	{
		int activeTab = sidebar->ActiveTabIndex;
		for (int tab = 0; tab < 4; ++tab)
		{
			const bool down = (GetAsyncKeyState(tabKeys[tab]) & 0x8000) != 0;
			const bool previous = tabWasDown[tabKeys[tab]];
			tabWasDown[tabKeys[tab]] = down;
			if (!down || previous)
			{
				continue;
			}

			if (OriginalSidebar::TabOverrideActive(tab) && sidebar->ActiveTabIndex != tab)
			{
				reinterpret_cast<void(__thiscall*)(SidebarClass*, int)>(0x6A7590)(sidebar, tab);
				OriginalSidebar::RefreshLayout();
				activeTab = sidebar->ActiveTabIndex;
			}

			if (this->Targeting || this->PlacementMode)
			{
				continue;
			}

			// 1. Check buttons overriding this original Sidebar tab directly.
			if (OriginalSidebar::TabOverrideActive(tab))
			{
				for (const OriginalSidebar::Slot& slot : OriginalSidebar::GetTabs()[tab].Slots)
				{
					SkillButton* button = slot.Button;
					if (!button || !button->Button || button->UiHidden)
					{
						continue;
					}
					SkillPanel* panel = this->FindPanelById(slot.PanelId);
					if (!panel)
					{
						continue;
					}
					const ButtonRuntime* runtime = this->FindButtonRuntime(
						panel->Group, button->Button);
					if (runtime && runtime->Aggregate.TotalReady > 0)
					{
						lastActiveTab = activeTab;
						this->OnButtonClick(button);
						return;
					}
				}
			}

			// 2. Check on-screen panels explicitly mapped to this original tab.
			for (uint64_t panelId : this->ActivePanels)
			{
				SkillPanel* panel = this->FindPanelById(panelId);
				if (!panel || panel->Presentation == SkillPanelPresentation::Sidebar)
				{
					continue;
				}
				for (SkillButton* button : panel->Buttons)
				{
					if (!button || !button->Button || button->UiHidden)
					{
						continue;
					}
					if (ResolveExplicitOrOverrideTab(*panel, button->Button) != tab)
					{
						continue;
					}
					const ButtonRuntime* runtime = this->FindButtonRuntime(
						panel->Group, button->Button);
					if (runtime && runtime->Aggregate.TotalReady > 0)
					{
						lastActiveTab = activeTab;
						this->OnButtonClick(button);
						return;
					}
				}
			}

			// 3. Fallback for unmapped global on-screen panels when pressing the active tab key again.
			if (activeTab == tab && lastActiveTab == tab)
			{
				for (uint64_t panelId : this->ActivePanels)
				{
					SkillPanel* panel = this->FindPanelById(panelId);
					if (!panel || !panel->Global || !panel->Bar
						|| panel->Presentation == SkillPanelPresentation::Sidebar)
					{
						continue;
					}
					for (SkillButton* button : panel->Buttons)
					{
						if (!button || !button->Button || !button->LayoutVisible
							|| button->UiHidden
							|| ResolveExplicitOrOverrideTab(*panel, button->Button) >= 0)
						{
							continue;
						}
						const ButtonRuntime* runtime = this->FindButtonRuntime(
							panel->Group, button->Button);
						if (runtime && runtime->Aggregate.TotalReady > 0)
						{
							lastActiveTab = activeTab;
							this->OnButtonClick(button);
							return;
						}
					}
				}
			}
		}
		lastActiveTab = activeTab;
	}

	// 0 = unsampled, 1 = up, 2 = held (no edge), 3 = rising edge
	uint8_t sampled[256]{};
	for (auto& [vk, prev] : wasDown)
	{
		if (prev && vk > 0 && vk < 256)
		{
			const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
			prev = down;
			sampled[vk] = down ? 2 : 1;
		}
	}

	for (uint64_t panelId : this->ActivePanels)
	{
		SkillPanel* panel = this->FindPanelById(panelId);
		if (!panel || (!panel->Global && !this->Visible))
		{
			continue;
		}
		for (SkillButton* button : panel->Buttons)
		{
			if (!button || !button->Button || button->UiHidden)
			{
				continue;
			}
			const int vk = button->Button->HotkeyVK;
			if (vk <= 0 || vk >= 256)
			{
				continue;
			}
			if (sampled[vk] == 0)
			{
				const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
				const bool previous = wasDown[vk];
				wasDown[vk] = down;
				sampled[vk] = (down && !previous) ? 3 : (down ? 2 : 1);
			}
			if (sampled[vk] == 3)
			{
				sampled[vk] = 2;
				this->OnButtonClick(button);
				return;
			}
		}
	}
}

void SkillUIManager::RefreshHoverButton()
{
	if (OriginalSidebar::UpdateHover())
	{
		return;
	}
	WWMouseClass* mouse = WWMouseClass::Instance;
	if (!mouse)
	{
		this->ClearCurrentButton();
		return;
	}
	Point2D point{};
	if (!mouse->GetCoords(&point))
	{
		this->ClearCurrentButton();
		return;
	}

	auto over = [&](SkillButton* button) -> bool
	{
		return button && button->Button && button->LayoutVisible && !button->UiHidden
			&& point.X >= button->X && point.X < button->X + button->Width
			&& point.Y >= button->Y && point.Y < button->Y + button->Height;
	};
	if (over(this->GetCurrentButton()))
	{
		return;
	}
	this->ClearCurrentButton();

	auto scan = [&](const std::vector<SkillButton*>& buttons)
	{
		if (this->GetCurrentButton())
		{
			return;
		}
		for (SkillButton* button : buttons)
		{
			if (over(button))
			{
				this->SetCurrentButton(button);
				return;
			}
		}
	};
	for (uint64_t panelId : this->ActivePanels)
	{
		SkillPanel* panel = this->FindPanelById(panelId);
		if (panel)
		{
			scan(panel->Buttons);
		}
	}

}

void SkillUIManager::OnGadgetDestroyed(GadgetClass* gadget)
{
	if (!gadget)
	{
		return;
	}
	ClearGadgetReferences(gadget);
	for (SkillPanel& panel : SkillUIManager::Instance.Panels)
	{
		if (panel.Bar == gadget)
		{

			panel.Bar = nullptr;
		}
		for (SkillButton*& button : panel.Buttons)
		{
			if (button == gadget)
			{

				button = nullptr;
			}
		}
	}
}


std::vector<SkillButton*> SkillUIManager::ButtonsForSkill(uint64_t skillId) const
{
	std::vector<SkillButton*> buttons{};
	for (const auto& [unit, skills] : this->Subscriptions)
	{
		auto it = skills.find(skillId);
		if (it == skills.end())
		{
			continue;
		}
		for (const SubscriptionRef& ref : it->second)
		{
			if (SkillUIManager::Instance.FindButtonById(ref.ButtonId)
				&& std::find(buttons.begin(), buttons.end(), SkillUIManager::Instance.FindButtonById(ref.ButtonId)) == buttons.end())
			{
				buttons.push_back(SkillUIManager::Instance.FindButtonById(ref.ButtonId));
			}
		}
	}
	return buttons;
}

std::vector<SkillButton*> SkillUIManager::ButtonsForUnit(TechnoClass* unit) const
{
	std::vector<SkillButton*> buttons{};
	if (!unit)
	{
		return buttons;
	}
	auto it = this->Subscriptions.find(unit->UniqueID);
	if (it == this->Subscriptions.end())
	{
		return buttons;
	}
	for (const auto& [skillId, refs] : it->second)
	{
		for (const SubscriptionRef& ref : refs)
		{
			SkillButton* found = this->FindButtonById(ref.ButtonId);
			if (found && std::find(buttons.begin(), buttons.end(), found) == buttons.end())
			{
				buttons.push_back(found);
			}
		}
	}
	return buttons;
}

std::vector<TechnoClass*> SkillUIManager::ButtonScope(SkillButton* button) const
{
	std::vector<TechnoClass*> units{};
	SkillPanel* panel = button ? button->GetPanel() : nullptr;
	if (!panel)
	{
		return units;
	}
	auto group = this->Groups.find(panel->Group);
	if (group != this->Groups.end())
	{
		units.reserve(group->second.Members.size());
		for (const UnitKey& key : group->second.MemberOrder)
		{
			auto member = group->second.Members.find(key);
			if (member != group->second.Members.end())
			{
				TechnoClass* resolved = member->second.Unit.Resolve();
				if (resolved && std::find(units.begin(), units.end(), resolved) == units.end())
				{
					units.push_back(resolved);
				}
			}
		}
		for (const auto& [key, entry] : group->second.Members)
		{
			(void)key;
			TechnoClass* resolved = entry.Unit.Resolve();
			if (resolved && std::find(units.begin(), units.end(), resolved) == units.end())
			{
				units.push_back(resolved);
			}
		}
	}
	if (units.empty() && !panel->Global)
	{
		return this->PanelUnitsForRebuild();
	}
	return units;
}

std::vector<TechnoClass*> SkillUIManager::ButtonUnits(SkillButton* button) const
{
	std::vector<TechnoClass*> units{};
	SkillPanel* panel = button ? button->GetPanel() : nullptr;
	if (!button || !button->Button || !panel)
	{
		return units;
	}
	if (button->Button->Action != CommandAction::CastSkill)
	{
		return units;
	}
	const ButtonRuntime* runtime = this->FindButtonRuntime(
		panel->Group, button->Button);
	if (runtime)
	{
		units.reserve(runtime->Contributions.size());
		for (const auto& [key, contribution] : runtime->Contributions)
		{
			(void)contribution;
			if (TechnoClass* resolved = key.Resolve())
			{
				units.push_back(resolved);
			}
		}
	}
	return units;
}

SkillPanel* SkillButton::GetPanel() const
{
	return SkillUIManager::Instance.FindPanelById(this->PanelId);
}

SkillPanel* SkillBar::GetPanel() const
{
	return SkillUIManager::Instance.FindPanelById(this->PanelId);
}

void SkillUIManager::RegisterButton(SkillButton* button)
{
	if (!button || !button->GetPanel())
	{
		return;
	}
	this->EnsureButtonId(button);
	this->SyncButtonSubscriptions(button);
}

SkillButton* SkillUIManager::GetCurrentButton() const
{
	SkillButton* button = this->FindButtonById(this->CurrentButtonId);
	if (!button || !button->Button || button->UiHidden || !button->LayoutVisible)
	{
		return nullptr;
	}
	return button;
}

void SkillUIManager::SetCurrentButton(SkillButton* button)
{
	if (button && (!button->Button || button->UiHidden || !button->LayoutVisible))
	{
		button = nullptr;
	}
	this->CurrentButtonId = button ? button->ButtonId : 0;
}

void SkillUIManager::ClearCurrentButton(SkillButton* button)
{
	if (!button)
	{
		this->CurrentButtonId = 0;
		return;
	}
	if (this->FindButtonById(this->CurrentButtonId) == button)
	{
		this->CurrentButtonId = 0;
	}
}

void SkillUIManager::ClearCurrentGadget(const GadgetClass* gadget)
{
	if (!gadget || !this->CurrentButtonId)
	{
		return;
	}
	if (static_cast<const GadgetClass*>(this->FindButtonById(this->CurrentButtonId)) == gadget)
	{
		this->CurrentButtonId = 0;
	}
}

SkillPanel* SkillUIManager::FindPanelById(uint64_t panelId) const
{
	if (!panelId)
	{
		return nullptr;
	}
	auto it = this->PanelsById.find(panelId);
	return it != this->PanelsById.end() ? it->second : nullptr;
}

SkillButton* SkillUIManager::FindButtonById(uint64_t buttonId) const
{
	if (!buttonId)
	{
		return nullptr;
	}
	auto it = this->ButtonsById.find(buttonId);
	return it != this->ButtonsById.end() ? it->second : nullptr;
}

void SkillUIManager::UnregisterButton(SkillButton* button)
{
	if (!button)
	{
		return;
	}
	this->RemoveButtonSubscriptions(button);
	if (button->ButtonId)
	{
		this->ButtonsById.erase(button->ButtonId);
	}
}

void SkillUIManager::ReindexButtonUnits(SkillButton* button)
{
	if (!button)
	{
		return;
	}
	this->SyncButtonSubscriptions(button);
}

void SkillUIManager::ReleasePanelButtons(SkillPanel& panel)
{
	std::vector<SkillButton*> buttons = std::move(panel.Buttons);
	panel.Buttons.clear();
	for (SkillButton* button : buttons)
	{
		if (!button)
		{
			continue;
		}
		if (auto group = this->Groups.find(panel.Group);
			group != this->Groups.end() && !button->IsPassengerButton && button->Button)
		{
			auto& runtimes = group->second.Buttons;
			runtimes.erase(
				std::remove_if(runtimes.begin(), runtimes.end(),
					[&](const ButtonRuntime& runtime)
					{
						return runtime.Button == button->Button;
					}),
				runtimes.end());
		}
		this->UnregisterButton(button);
		SetGadgetInGScreen(button, button->InGScreen, false);
		GameDelete(button);
	}
}

void SkillUIManager::ValidatePanelOwnership(const SkillPanel& panel) const
{
#ifdef _DEBUG
	if (!panel.Id)
	{
		return;
	}
	if (panel.Bar)
	{
		assert(panel.Bar->PanelId == panel.Id);
	}
	for (const SkillButton* button : panel.Buttons)
	{
		if (button)
		{
			assert(button->PanelId == panel.Id);
		}
	}
#endif
}

void SkillUIManager::ClearPanel(SkillPanel& panel)
{

	this->UnregisterPanelSubscriptions(panel);
	OriginalSidebar::Invalidate();
	this->ReleasePanelButtons(panel);
	this->ApplyPanelPresentation(panel, SkillPanelPresentation::Hidden);
	panel.IndependentLocal = false;
	panel.Set = nullptr;
	panel.Sets.clear();
	this->ValidatePanelOwnership(panel);
}

static int CountContainerMembers(const TechnoClass* unit)
{
	if (!unit)
	{
		return 0;
	}
	int count = std::max(0, unit->Passengers.NumPassengers);
	if (const BuildingClass* bld = abstract_cast<const BuildingClass*>(unit))
	{
		count += std::max(0, bld->Occupants.Count);
	}
	return count;
}

static bool IsPotentialContainerTechno(const TechnoClass* unit)
{
	if (!unit)
	{
		return false;
	}
	if (CountContainerMembers(unit) > 0)
	{
		return true;
	}
	if (const TechnoTypeClass* type = unit->GetTechnoType())
	{
		if (type->Passengers > 0)
		{
			return true;
		}
	}
	if (const BuildingClass* bld = abstract_cast<const BuildingClass*>(unit))
	{
		if (const BuildingTypeClass* bType = bld->Type)
		{
			if (bType->CanBeOccupied || bType->MaxNumberOccupants > 0
				|| bType->InfantryAbsorb || bType->UnitAbsorb)
			{
				return true;
			}
		}
	}
	return false;
}

static const std::vector<std::string>& EffectiveDefaultPassengerSets()
{
	if (!SkillUIManager::Instance.DefaultPassengerSets.empty())
	{
		return SkillUIManager::Instance.DefaultPassengerSets;
	}
	static const std::vector<std::string> empty{};
	return General::Data() ? General::Data()->DefaultPassengerSets : empty;
}

static bool UnitOwnsCommandSet(TechnoClass* unit, const CommandSetData* set)
{
	if (!unit || !set)
	{
		return false;
	}
	auto matches = [&](const std::string& id)
	{
		CommandSetData* candidate = CommandSetRegistry::GetOrRegister(id);
		return candidate && (candidate == set
			|| (!candidate->ID.empty() && candidate->ID == set->ID));
	};
	TechnoTypeExt::TypeData* typeData =
		GetTypeData<TechnoTypeExt, TechnoTypeExt::TypeData>(unit->GetTechnoType());
	if (typeData)
	{
		for (const std::string& id : typeData->CommandSets)
		{
			if (matches(id))
			{
				return true;
			}
		}
	}
	SkillStatus* status = SkillStatus::From(unit);
	if (status)
	{
		for (const std::string& id : status->GetGrantedCommandSets())
		{
			if (matches(id))
			{
				return true;
			}
		}
	}
	if (set->ShowPassengers && IsPotentialContainerTechno(unit))
	{
		for (const std::string& id : EffectiveDefaultPassengerSets())
		{
			if (matches(id))
			{
				return true;
			}
		}
	}
	return false;
}

static bool UnitHasRevealSet(TechnoClass* unit)
{
	if (!unit)
	{
		return false;
	}
	auto reveals = [&](const std::string& id, bool requirePassengerSet)
	{
		CommandSetData* set = CommandSetRegistry::GetOrRegister(id);
		return set && set->RevealToAll && (!requirePassengerSet || set->ShowPassengers);
	};
	TechnoTypeExt::TypeData* typeData =
		GetTypeData<TechnoTypeExt, TechnoTypeExt::TypeData>(unit->GetTechnoType());
	if (typeData)
	{
		for (const std::string& id : typeData->CommandSets)
		{
			if (reveals(id, false))
			{
				return true;
			}
		}
	}
	SkillStatus* status = SkillStatus::From(unit);
	if (status)
	{
		for (const std::string& id : status->GetGrantedCommandSets())
		{
			if (reveals(id, false))
			{
				return true;
			}
		}
	}
	if (IsPotentialContainerTechno(unit))
	{
		for (const std::string& id : EffectiveDefaultPassengerSets())
		{
			if (reveals(id, true))
			{
				return true;
			}
		}
	}
	return false;
}

static bool IsPanelUnit(TechnoClass* unit)
{
	return unit && unit->IsAlive && !unit->InLimbo
		&& unit->IsOwnedByCurrentPlayer;
}

static bool IsLocalPanelUnit(TechnoClass* unit)
{
	return unit && unit->IsAlive && !unit->InLimbo
		&& (unit->IsOwnedByCurrentPlayer || UnitHasRevealSet(unit));
}

static bool UnitMatchesSet(TechnoClass* unit, const CommandSetData* set)
{
	return unit && set && unit->IsAlive && !unit->InLimbo
		&& (unit->IsOwnedByCurrentPlayer
			|| (set->RevealToAll && UnitOwnsCommandSet(unit, set)));
}

static bool UnitMatchesPanelSets(TechnoClass* unit,
	const std::vector<CommandSetData*>& sets)
{
	if (!unit || !unit->IsAlive || unit->InLimbo)
	{
		return false;
	}
	if (unit->IsOwnedByCurrentPlayer)
	{
		return true;
	}
	for (CommandSetData* set : sets)
	{
		if (set && set->RevealToAll && UnitOwnsCommandSet(unit, set))
		{
			return true;
		}
	}
	return false;
}

static bool SetHasVisibleContribution(TechnoClass* unit, CommandSetData* set)
{
	if (!unit || !set)
	{
		return false;
	}
	SkillStatus* status = SkillStatus::From(unit);
	if (!status)
	{
		return false;
	}
	if (set->Collector)
	{
		for (CommandButtonData* button : CommandSetRegistry::GetCollectorButtons(*set))
		{
			if (status->HasSkill(button->SkillId)
				&& IsCommandButtonVisible(button, status, true))
			{
				return true;
			}
		}
		return false;
	}
	auto visible = [&](const std::string& buttonId)
	{
		CommandButtonData* button = CommandSetRegistry::GetButton(buttonId);
		if (!button || !button->SkillId)
		{
			return false;
		}
		return status->GetRuntime(button->SkillId)
			&& status->IsVisible(button->SkillId);
	};
	for (const std::string& id : set->Buttons)
	{
		if (visible(id))
		{
			return true;
		}
	}
	for (const auto& [slot, ids] : set->SlotButtons)
	{
		(void)slot;
		for (const std::string& id : ids)
		{
			if (visible(id))
			{
				return true;
			}
		}
	}
	return false;
}

static std::string NormalizeGroupId(const std::string& value)
{
	size_t begin = 0;
	while (begin < value.size() && (value[begin] == ' ' || value[begin] == '\t'))
	{
		++begin;
	}
	size_t end = value.size();
	while (end > begin && (value[end - 1] == ' ' || value[end - 1] == '\t'))
	{
		--end;
	}
	return begin == end ? std::string("default") : value.substr(begin, end - begin);
}

namespace
{
	std::unordered_map<DWORD, TechnoClass*> g_LiveUnitsById{};
	int g_LastSyncedScenarioUniqueId = -1;
	bool g_LiveUnitIndexPopulated = false;
}

void SkillUIManager::IndexLiveUnit(TechnoClass* unit)
{
	if (!unit)
	{
		return;
	}
	const DWORD id = unit->UniqueID;
	if (id != 0 && id != static_cast<DWORD>(-1))
	{
		g_LiveUnitsById[id] = unit;
	}
}

void SkillUIManager::UnindexLiveUnit(TechnoClass* unit)
{
	if (!unit)
	{
		return;
	}
	const DWORD id = unit->UniqueID;
	if (id == 0 || id == static_cast<DWORD>(-1))
	{
		return;
	}
	auto it = g_LiveUnitsById.find(id);
	if (it != g_LiveUnitsById.end() && it->second == unit)
	{
		g_LiveUnitsById.erase(it);
	}
}

void SkillUIManager::ClearLiveUnitIndex()
{
	g_LiveUnitsById.clear();
	g_LastSyncedScenarioUniqueId = -1;
	g_LiveUnitIndexPopulated = false;
}

UnitKey SkillUIManager::MakeUnitKey(TechnoClass* unit)
{
	return UnitKey(unit ? unit->UniqueID : 0);
}

TechnoClass* SkillUIManager::FindUnitById(DWORD uniqueId)
{
	if (!uniqueId || uniqueId == static_cast<DWORD>(-1) || !TechnoClass::Array)
	{
		return nullptr;
	}

	auto it = g_LiveUnitsById.find(uniqueId);
	if (it != g_LiveUnitsById.end())
	{
		TechnoClass* unit = it->second;
		if (unit && unit->UniqueID == uniqueId)
		{
			return unit;
		}
		g_LiveUnitsById.erase(it);
	}

	const int currentScenUid = ScenarioClass::Instance
		? ScenarioClass::Instance->UniqueID : -1;
	if (g_LiveUnitIndexPopulated && currentScenUid >= 0
		&& (currentScenUid == g_LastSyncedScenarioUniqueId
			|| static_cast<int>(uniqueId) <= g_LastSyncedScenarioUniqueId))
	{
		return nullptr;
	}

	g_LiveUnitsById.reserve(static_cast<size_t>(std::max(0, TechnoClass::Array->Count)));
	TechnoClass* found = nullptr;
	for (int i = 0; i < TechnoClass::Array->Count; ++i)
	{
		TechnoClass* unit = TechnoClass::Array->Items[i];
		if (!unit)
		{
			continue;
		}
		const DWORD id = unit->UniqueID;
		if (id != 0 && id != static_cast<DWORD>(-1))
		{
			g_LiveUnitsById[id] = unit;
			if (id == uniqueId)
			{
				found = unit;
			}
		}
	}
	g_LiveUnitIndexPopulated = true;
	g_LastSyncedScenarioUniqueId = currentScenUid;
	return found;
}

TechnoClass* UnitKey::Resolve() const
{
	return SkillUIManager::FindUnitById(this->UniqueID);
}

HouseClass* SkillUIManager::FindHouseById(DWORD uniqueId)
{
	if (!uniqueId || !HouseClass::Array)
	{
		return nullptr;
	}
	for (int i = 0; i < HouseClass::Array->Count; ++i)
	{
		HouseClass* house = HouseClass::Array->Items[i];
		if (house && house->UniqueID == uniqueId)
		{
			return house;
		}
	}
	return nullptr;
}

static void AddGroupPresetFromSet(GroupPreset& group, const CommandSetData* set);

GroupRuntime* SkillUIManager::FindOrCreateGroup(const std::string& groupId,
	bool global, CommandSetData* seedSet)
{
	const std::string normalized = NormalizeGroupId(groupId);
	auto runtime = this->Groups.find(normalized);
	if (runtime != this->Groups.end())
	{
		if (runtime->second.Global != global)
		{
			++this->GroupInvariantFailures;
			static std::set<std::string> reported{};
			const std::string reportKey = normalized
				+ (global ? "|global" : "|local");
			if (reported.insert(reportKey).second)
			{
				Debug::Log("[SkillUI] group scope conflict group=%s set=%s requested=%s\n",
					normalized.c_str(), seedSet ? seedSet->ID.c_str() : "",
					global ? "global" : "local");
			}
			return nullptr;
		}
		if (seedSet)
		{
			auto preset = this->GroupPresets.find(normalized);
			if (preset != this->GroupPresets.end())
			{
				AddGroupPresetFromSet(preset->second, seedSet);
			}
		}
		return &runtime->second;
	}

	auto preset = this->GroupPresets.find(normalized);
	if (preset == this->GroupPresets.end())
	{
		GroupPreset created{};
		created.GroupId = normalized;
		preset = this->GroupPresets.emplace(normalized, std::move(created)).first;
	}
	if (seedSet)
	{
		AddGroupPresetFromSet(preset->second, seedSet);
	}
	if (std::find(this->GroupCreationOrder.begin(), this->GroupCreationOrder.end(), normalized)
		== this->GroupCreationOrder.end())
	{
		this->GroupCreationOrder.push_back(normalized);
	}

	GroupRuntime created{};
	created.Global = global;
	created.PresetId = normalized;
	for (const ButtonPreset& button : preset->second.Buttons)
	{
		ButtonRuntime runtimeButton{};
		runtimeButton.SkillId = button.SkillId;
		runtimeButton.Button = button.Button;
		created.Buttons.push_back(std::move(runtimeButton));
	}
	if (!preset->second.Buttons.empty())
	{
		this->AnyButtonDirty = true;
	}
	auto inserted = this->Groups.emplace(normalized, std::move(created)).first;
	return &inserted->second;
}

std::vector<TechnoClass*> SkillUIManager::ActivePanelUnits() const
{
	std::vector<TechnoClass*> units{};
	if (this->DisplayedGroup.empty())
	{
		return units;
	}
	auto group = this->Groups.find(this->DisplayedGroup);
	if (group == this->Groups.end())
	{
		return units;
	}
	for (const UnitKey& key : group->second.MemberOrder)
	{
		auto member = group->second.Members.find(key);
		if (member != group->second.Members.end() && IsPanelUnit(key.Resolve()))
		{
			units.push_back(key.Resolve());
		}
	}
	return units;
}

TechnoClass* SkillUIManager::GroupFocus(const std::string& groupId) const
{
	if (groupId.empty())
	{
		return nullptr;
	}
	auto group = this->Groups.find(groupId);
	if (group == this->Groups.end())
	{
		return nullptr;
	}
	if (group->second.Focus.IsValid()
		&& group->second.Members.find(group->second.Focus)
			!= group->second.Members.end()
		&& IsPanelUnit(group->second.Focus.Resolve()))
	{
		return group->second.Focus.Resolve();
	}
	for (const UnitKey& key : group->second.MemberOrder)
	{
		if (group->second.Members.find(key) != group->second.Members.end()
			&& IsPanelUnit(key.Resolve()))
		{
			return key.Resolve();
		}
	}
	return nullptr;
}

TechnoClass* SkillUIManager::FirstSelectedGroupMember(
	const std::string& groupId) const
{
	if (groupId.empty())
	{
		return nullptr;
	}
	auto group = this->Groups.find(groupId);
	if (group == this->Groups.end())
	{
		return nullptr;
	}
	for (const UnitKey& key : this->SelectedUnits)
	{
		if (group->second.Members.find(key) == group->second.Members.end())
		{
			continue;
		}
		TechnoClass* unit = key.Resolve();
		if (IsPanelUnit(unit))
		{
			return unit;
		}
	}
	return nullptr;
}

TechnoClass* SkillUIManager::PanelRepresentative(
	const std::string& groupId) const
{
	auto group = this->Groups.find(groupId);
	if (group != this->Groups.end() && group->second.Global)
	{
		return this->GroupFocus(groupId);
	}
	if (TechnoClass* selected = this->FirstSelectedGroupMember(groupId))
	{
		return selected;
	}
	return this->GroupFocus(groupId);
}

TechnoClass* SkillUIManager::ActivePanelFocus() const
{
	return this->PanelRepresentative(this->DisplayedGroup);
}

void SkillUIManager::UpdateUnitAnchoredPanels()
{
	if (!this->HasUnitAnchoredPanels || !TacticalClass::Instance || this->Panels.empty())
	{
		return;
	}
	const RectangleStruct& view = DSurface::ViewBounds.get();
	constexpr int margin = 4;
	for (SkillPanel& panel : this->Panels)
	{
		if (!panel.Set || panel.Global
			|| panel.Set->Anchor != CommandAnchor::Unit
			|| panel.Presentation != SkillPanelPresentation::Screen
			|| !panel.Bar)
		{
			continue;
		}
		TechnoClass* anchor = this->PanelRepresentative(panel.Group);
		if (!anchor)
		{
			continue;
		}
		Point2D screen{};
		if (!TacticalClass::Instance->CoordsToClient(
			anchor->GetCoords(), &screen))
		{
			continue;
		}
		if (!panel.LayoutDirty
			&& panel.LastAnchorScreen.X == screen.X
			&& panel.LastAnchorScreen.Y == screen.Y
			&& panel.LastAnchorView.X == view.X
			&& panel.LastAnchorView.Y == view.Y
			&& panel.LastAnchorView.Width == view.Width
			&& panel.LastAnchorView.Height == view.Height)
		{
			continue;
		}
		panel.LastAnchorScreen = screen;
		panel.LastAnchorView = view;
		LayoutPanel(panel, screen.X + panel.Set->X,
			screen.Y + panel.Set->Y, 0);
		panel.LayoutDirty = false;

		bool haveBounds = false;
		int minX = 0;
		int minY = 0;
		int maxX = 0;
		int maxY = 0;
		auto include = [&](int x, int y, int w, int h)
		{
			if (!haveBounds)
			{
				haveBounds = true;
				minX = x;
				minY = y;
				maxX = x + w;
				maxY = y + h;
				return;
			}
			minX = std::min(minX, x);
			minY = std::min(minY, y);
			maxX = std::max(maxX, x + w);
			maxY = std::max(maxY, y + h);
		};
		include(panel.Bar->X, panel.Bar->Y,
			panel.Bar->Width, panel.Bar->Height);
		for (SkillButton* button : panel.Buttons)
		{
			if (button && button->Button)
			{
				include(button->X, button->Y,
					button->Width, button->Height);
			}
		}
		if (!haveBounds)
		{
			continue;
		}
		int dx = 0;
		int dy = 0;
		if (minX < view.X + margin)
		{
			dx = view.X + margin - minX;
		}
		else if (maxX > view.X + view.Width - margin)
		{
			dx = view.X + view.Width - margin - maxX;
		}
		if (minY < view.Y + margin)
		{
			dy = view.Y + margin - minY;
		}
		else if (maxY > view.Y + view.Height - margin)
		{
			dy = view.Y + view.Height - margin - maxY;
		}
		if (dx || dy)
		{
			panel.LayoutX += dx;
			panel.LayoutY += dy;
			panel.Bar->SetPosition(panel.Bar->X + dx, panel.Bar->Y + dy);
			for (SkillButton* button : panel.Buttons)
			{
				if (button)
				{
					button->SetPosition(button->X + dx, button->Y + dy);
				}
			}
		}
	}
}

std::vector<TechnoClass*> SkillUIManager::PanelUnitsForScope(
	const std::vector<TechnoClass*>& scope) const
{
	std::vector<TechnoClass*> units{};
	for (TechnoClass* unit : scope)
	{
		if (!IsLocalPanelUnit(unit))
		{
			continue;
		}
		SkillStatus* status = SkillStatus::From(unit);
		if (status && status->HasAnySkill())
		{
			units.push_back(unit);
		}
	}
	return units;
}

std::vector<TechnoClass*> SkillUIManager::PanelUnitsForScope(
	const std::vector<UnitKey>& scope) const
{
	return this->PanelUnitsForScope(ResolveUnitKeys(scope));
}

std::vector<TechnoClass*> SkillUIManager::PanelUnitsForRebuild() const
{
	return this->PanelUnitsForScope(this->SelectedUnits);
}

void SkillUIManager::AddUnitToGroup(GroupRuntime& group, TechnoClass* unit)
{
	const UnitKey key = MakeUnitKey(unit);
	if (!key.IsValid())
	{
		return;
	}
	if (group.Members.find(key) == group.Members.end())
	{
		UnitRuntime runtime{};
		runtime.Unit = key;
		group.Members.emplace(key, std::move(runtime));
		if (std::find(group.MemberOrder.begin(), group.MemberOrder.end(), key)
			== group.MemberOrder.end())
		{
			group.MemberOrder.push_back(key);
		}
	}
	if (!group.Focus.IsValid())
	{
		group.Focus = key;
	}

	SkillStatus* status = SkillStatus::From(unit);
	if (status)
	{
		for (const auto& [skillId, runtime] : status->GetRuntimes())
		{
			const SkillTypeData* data = runtime.Data
				? runtime.Data : SkillTypeRegistry::Get(skillId);
			int blockingCooldown = runtime.Cooldown;
			if (data)
			{
				int unusedRemain = 0;
				int unusedDur = 0;
				status->GetEffectiveClockState(data, runtime,
					blockingCooldown, unusedRemain, unusedDur);
			}
			if (blockingCooldown > 0)
			{
				const int deadline =
					static_cast<int>(Unsorted::CurrentFrame.get()) + blockingCooldown;
				group.Cooldowns.Push(skillId, key, deadline);
			}
		}
	}
	group.Dirty = true;
}

void SkillUIManager::RecomputeGroupFocus(GroupRuntime& group)
{
	if (group.Focus.IsValid() && group.Members.find(group.Focus) != group.Members.end())
	{
		return;
	}
	group.Focus = UnitKey{};
	for (const UnitKey& key : group.MemberOrder)
	{
		if (group.Members.find(key) != group.Members.end())
		{
			group.Focus = key;
			return;
		}
	}
	if (!group.Members.empty())
	{
		group.Focus = group.Members.begin()->first;
	}
}

void SkillUIManager::SortGroupSets(GroupRuntime& group)
{
	std::stable_sort(group.Sets.begin(), group.Sets.end(),
		[](const CommandSetData* a, const CommandSetData* b)
		{
			return a && b && a->Priority > b->Priority;
		});
}

static void AddGroupPresetButton(GroupPreset& group, const CommandSetData* set,
	const std::string& buttonId, int slot)
{
	CommandButtonData* button = CommandSetRegistry::GetButton(buttonId);
	if (!button)
	{
		return;
	}
	const bool exists = std::any_of(group.Buttons.begin(), group.Buttons.end(),
		[&](const ButtonPreset& entry) { return entry.Button == button; });
	if (!exists)
	{
		group.Buttons.push_back(ButtonPreset{
			button->SkillId, button, set, {}, slot });
	}
}

static void AddGroupPresetFromSet(GroupPreset& group, const CommandSetData* set)
{
	if (!set)
	{
		return;
	}
	if (!group.BaseSet)
	{
		group.BaseSet = set;
	}
	else if (set != group.BaseSet
		&& std::find(group.AddSets.begin(), group.AddSets.end(), set)
			== group.AddSets.end())
	{
		group.AddSets.push_back(set);
	}
	group.Priority = std::max(group.Priority, set->Priority);

	for (size_t index = 0; index < set->Buttons.size(); ++index)
	{
		AddGroupPresetButton(group, set, set->Buttons[index],
			static_cast<int>(index));
	}
	for (const auto& [slot, ids] : set->SlotButtons)
	{
		if (ids.empty())
		{
			continue;
		}
		const bool exists = std::any_of(group.Buttons.begin(), group.Buttons.end(),
			[&](const ButtonPreset& entry)
			{
				return entry.Set == set && entry.Slot == slot
					&& !entry.ChoiceIds.empty();
			});
		if (!exists)
		{
			ButtonPreset preset{};
			preset.Set = set;
			preset.ChoiceIds = ids;
			preset.Slot = slot;
			group.Buttons.push_back(std::move(preset));
		}
	}
}

void SkillUIManager::RebuildGroupPresets()
{
	this->GroupPresets.clear();
	this->GroupCreationOrder.clear();
	this->Groups.clear();

	for (const auto& [id, setValue] : CommandSetRegistry::GetAllSets())
	{
		(void)id;
		const CommandSetData* set = &setValue;
		const std::string groupId = NormalizeGroupId(set->Group);
		auto [groupIt, inserted] = this->GroupPresets.try_emplace(groupId);
		GroupPreset& group = groupIt->second;
		if (inserted)
		{
			group.GroupId = groupId;
			this->GroupCreationOrder.push_back(groupId);
		}
		AddGroupPresetFromSet(group, set);
	}
}

bool SkillUIManager::BuildPanel(SkillPanel& panel,
	const std::vector<CommandSetData*>& sets,
	const std::vector<TechnoClass*>& units)
{
	if (sets.empty() || !sets.front() || units.empty())
	{
		return false;
	}
	std::vector<TechnoClass*> scopedUnits{};
	scopedUnits.reserve(units.size());
	for (TechnoClass* unit : units)
	{
		if (!IsLocalPanelUnit(unit) || !UnitMatchesPanelSets(unit, sets))
		{
			continue;
		}
		if (!panel.Global
			&& std::find(this->SelectedUnits.begin(), this->SelectedUnits.end(), UnitKey(unit))
				== this->SelectedUnits.end())
		{
			continue;
		}
		scopedUnits.push_back(unit);
	}
	if (scopedUnits.empty())
	{
		return false;
	}
	EnsurePanelAssets(sets);
	const GroupPreset* preset = nullptr;
	auto presetIt = this->GroupPresets.find(panel.Group);
	if (presetIt != this->GroupPresets.end())
	{
		preset = &presetIt->second;
	}
	CommandSetData* base = sets.front();
	for (CommandSetData* candidate : sets)
	{
		if (!candidate)
		{
			continue;
		}
		if (candidate->Priority > base->Priority
			|| (candidate->Priority == base->Priority
				&& candidate->StackMode == CommandStackMode::Add
				&& base->StackMode != CommandStackMode::Add))
		{
			base = candidate;
		}
	}
	std::vector<CommandSetData*> activeSets{ base };
	if (base->StackMode == CommandStackMode::Add || base->Combine)
	{
		for (CommandSetData* candidate : sets)
		{
			if (candidate && candidate != base
				&& candidate->Priority <= base->Priority
				&& std::find(activeSets.begin(), activeSets.end(), candidate)
					== activeSets.end())
			{
				activeSets.push_back(candidate);
			}
		}
	}
	panel.IndependentLocal = !panel.Global && !activeSets.empty()
		&& std::all_of(activeSets.begin(), activeSets.end(),
			[](const CommandSetData* s) { return s && s->ShowPassengers; });

	auto appendPassengerEntries = [&](CommandSetData* passengerSet,
		std::vector<PanelSlotEntry>& dst, int& nextSlotIndex)
	{
		if (!passengerSet || !passengerSet->ShowPassengers
			|| this->SelectedUnits.size() != 1 || scopedUnits.empty())
		{
			return;
		}
		TechnoClass* container = scopedUnits.front();
		if (!container || !this->IsUnitSelected(container)
			|| !UnitMatchesSet(container, passengerSet))
		{
			return;
		}
		const UnitKey containerKey = MakeUnitKey(container);
		std::vector<FootClass*> cargo{};
		for (ObjectClass* cur = container->Passengers.FirstPassenger;
			cur; cur = cur->NextObject)
		{
			if (FootClass* foot = abstract_cast<FootClass*>(cur))
			{
				if (foot->IsAlive)
				{
					cargo.push_back(foot);
				}
			}
		}
		std::reverse(cargo.begin(), cargo.end());
		for (FootClass* foot : cargo)
		{
			PanelSlotEntry entry{};
			entry.Set = passengerSet;
			entry.Slot = ++nextSlotIndex;
			entry.IsPassengerEntry = true;
			entry.MemberIsOccupant = false;
			entry.ContainerKey = containerKey;
			entry.MemberKey = MakeUnitKey(foot);
			dst.push_back(entry);
		}
		if (BuildingClass* bld = abstract_cast<BuildingClass*>(container))
		{
			for (int i = 0; i < bld->Occupants.Count; ++i)
			{
				InfantryClass* occ = bld->Occupants.GetItem(i);
				if (!occ || !occ->IsAlive)
				{
					continue;
				}
				PanelSlotEntry entry{};
				entry.Set = passengerSet;
				entry.Slot = ++nextSlotIndex;
				entry.IsPassengerEntry = true;
				entry.MemberIsOccupant = true;
				entry.ContainerKey = containerKey;
				entry.MemberKey = MakeUnitKey(occ);
				dst.push_back(entry);
			}
		}
	};

	if (panel.IndependentLocal)
	{
		std::vector<PanelSlotEntry> passengerEntries{};
		int passengerSlot = 0;
		for (CommandSetData* candidate : activeSets)
		{
			appendPassengerEntries(candidate, passengerEntries, passengerSlot);
			if (!passengerEntries.empty())
			{
				break;
			}
		}
		if (passengerEntries.empty())
		{
			ClearPanel(panel);
			return false;
		}
		return BuildPanelEntries(panel, base, activeSets, passengerEntries, scopedUnits);
	}

	const std::vector<TechnoClass*>& sourceUnits = scopedUnits;
	std::vector<PanelSlotEntry> entries{};
	int slot = 0;
	std::vector<SkillStatus*> ownerStatuses{};
	for (TechnoClass* unit : sourceUnits)
	{
		if (!IsLocalPanelUnit(unit) || !UnitMatchesPanelSets(unit, sets))
		{
			continue;
		}
		SkillStatus* unitStatus = SkillStatus::From(unit);
		if (unitStatus
			&& std::find(ownerStatuses.begin(), ownerStatuses.end(), unitStatus) == ownerStatuses.end())
		{
			ownerStatuses.push_back(unitStatus);
		}
	}
	CommandSetData* collector = nullptr;
	for (CommandSetData* candidate : activeSets)
	{
		if (candidate && candidate->Collector)
		{
			collector = candidate;
			break;
		}
	}
	if (collector)
	{
		std::vector<PanelSlotEntry> collected{};
		for (CommandButtonData* button : CommandSetRegistry::GetCollectorButtons(*collector))
		{
			for (SkillStatus* ownerStatus : ownerStatuses)
			{
				if (ownerStatus && ownerStatus->pTechno
					&& UnitMatchesSet(ownerStatus->pTechno, collector)
					&& ownerStatus->HasSkill(button->SkillId)
					&& IsCommandButtonVisible(button, ownerStatus, true))
				{
					collected.push_back(PanelSlotEntry{
						button, collector, static_cast<int>(collected.size()) });
					break;
				}
			}
		}
		int passengerSlot = static_cast<int>(collected.size());
		for (CommandSetData* candidate : activeSets)
		{
			if (candidate && candidate->ShowPassengers)
			{
				appendPassengerEntries(candidate, collected, passengerSlot);
			}
		}
		if (collected.empty())
		{
			ClearPanel(panel);
			return false;
		}
		return BuildPanelEntries(panel, collector, activeSets, collected, scopedUnits);
	}

	auto add = [&](CommandSetData* set, CommandButtonData* button)
	{
		if (button && slot < this->MaxSlots)
		{
			entries.push_back(PanelSlotEntry{ button, set, slot++ });
		}
	};

	if (preset && !preset->Buttons.empty())
	{
		for (const ButtonPreset& entry : preset->Buttons)
		{
			CommandSetData* set = const_cast<CommandSetData*>(
				entry.Set ? entry.Set : base);
			CommandButtonData* button = entry.Button;
			if (!button && !entry.ChoiceIds.empty())
			{
				for (SkillStatus* ownerStatus : ownerStatuses)
				{
					if (!ownerStatus || !ownerStatus->pTechno
						|| !UnitMatchesSet(ownerStatus->pTechno, set))
					{
						continue;
					}
					button = PickSlotButton(entry.ChoiceIds, ownerStatus, true);
					if (button)
					{
						break;
					}
				}
			}
			if (!button)
			{
				continue;
			}
			if (entry.Set
				&& std::find(activeSets.begin(), activeSets.end(), entry.Set)
					== activeSets.end())
			{
				continue;
			}
			bool visible = false;
			for (SkillStatus* ownerStatus : ownerStatuses)
			{
				if (ownerStatus && ownerStatus->pTechno
					&& UnitMatchesSet(ownerStatus->pTechno, set)
					&& IsCommandButtonVisible(button, ownerStatus, true))
				{
					visible = true;
					break;
				}
			}
			if (visible && slot < this->MaxSlots)
			{
				entries.push_back(PanelSlotEntry{ button, set, entry.Slot });
			}
		}
	}
	else
	{
		for (CommandSetData* set : activeSets)
		{
			if (!set)
			{
				continue;
			}
			if (!set->SlotButtons.empty())
			{
				for (const auto& [slotNumber, ids] : set->SlotButtons)
				{
					for (SkillStatus* ownerStatus : ownerStatuses)
					{
						if (!ownerStatus || !ownerStatus->pTechno
							|| !UnitMatchesSet(ownerStatus->pTechno, set))
						{
							continue;
						}
						CommandButtonData* button = PickSlotButton(ids, ownerStatus, true);
						if (button)
						{
							add(set, button);
							break;
						}
					}
				}
			}
			else
			{
				for (const std::string& id : set->Buttons)
				{
					CommandButtonData* button = CommandSetRegistry::GetButton(id);
					if (!button)
					{
						continue;
					}
					for (SkillStatus* ownerStatus : ownerStatuses)
					{
						if (!ownerStatus || !ownerStatus->pTechno
							|| !UnitMatchesSet(ownerStatus->pTechno, set))
						{
							continue;
						}
						if (IsCommandButtonVisible(button, ownerStatus, true))
						{
							add(set, button);
							break;
						}
					}
				}
			}
		}
	}
	for (CommandSetData* candidate : activeSets)
	{
		if (candidate && candidate->ShowPassengers)
		{
			appendPassengerEntries(candidate, entries, slot);
		}
	}
	return BuildPanelEntries(panel, base, activeSets, entries, scopedUnits);
}

bool SkillUIManager::RefreshPanel(SkillPanel& panel,
	const std::vector<CommandSetData*>& sets,
	const std::vector<TechnoClass*>& units)
{
	if (sets.empty() || !sets.front() || units.empty())
	{
		ClearPanel(panel);
		return false;
	}
	if (!BuildPanel(panel, sets, units))
	{
		return false;
	}
	CommandSetData* baseSet = panel.Set;
	if (!baseSet)
	{
		ClearPanel(panel);
		return false;
	}

	int count = 0;
	for (SkillButton* button : panel.Buttons)
	{
		if (button && button->Button)
		{
			++count;
		}
	}
	if (count <= 0)
	{
		ClearPanel(panel);
		return false;
	}

	if (baseSet->Anchor == CommandAnchor::Unit && !panel.Global
		&& TacticalClass::Instance)
	{
		TechnoClass* followUnit = this->PanelRepresentative(panel.Group);
		Point2D screen{};
		if (followUnit
			&& TacticalClass::Instance->CoordsToClient(
				followUnit->GetCoords(), &screen))
		{
			LayoutPanel(panel, screen.X + baseSet->X,
				screen.Y + baseSet->Y, count);
			return true;
		}
	}

	// Lay out relative to (0,0), measure the whole stack, then resolve the
	// base set's screen anchor against the union bounds.
	LayoutPanel(panel, 0, 0, count);
	bool haveBounds = false;
	int minX = 0;
	int minY = 0;
	int maxX = 0;
	int maxY = 0;
	for (SkillButton* button : panel.Buttons)
	{
		if (!button || !button->Button)
		{
			continue;
		}
		const int right = button->X + button->Width;
		const int bottom = button->Y + button->Height;
		if (!haveBounds)
		{
			haveBounds = true;
			minX = button->X;
			minY = button->Y;
			maxX = right;
			maxY = bottom;
		}
		else
		{
			minX = std::min(minX, button->X);
			minY = std::min(minY, button->Y);
			maxX = std::max(maxX, right);
			maxY = std::max(maxY, bottom);
		}
	}
	if (!haveBounds)
	{
		ClearPanel(panel);
		return false;
	}
	int anchorWidth = maxX - minX;
	int anchorHeight = maxY - minY;
	if (baseSet->ShowPassengers && !panel.Combine)
	{
		int maxCap = 0;
		TechnoClass* container = units.size() == 1 ? units.front() : nullptr;
		if (const BuildingClass* bld = abstract_cast<const BuildingClass*>(container))
		{
			if (bld->Type && (bld->Type->CanBeOccupied || bld->Type->MaxNumberOccupants > 0))
			{
				maxCap = std::max(maxCap, bld->Type->MaxNumberOccupants);
			}
		}
		if (container && container->GetTechnoType())
		{
			maxCap = std::max(maxCap, container->GetTechnoType()->Passengers);
		}
		if (maxCap <= 0)
		{
			maxCap = std::max(1, baseSet->Columns > 0 ? baseSet->Columns : count);
		}

		const int bw = ClampInt(baseSet->ButtonWidth, 16, 128);
		const int bh = ClampInt(baseSet->ButtonHeight, 16, 128);
		const int sp = ClampInt(baseSet->Spacing, 0, 32);
		int refCols = 1;
		int refRows = 1;
		if (baseSet->Layout == CommandLayout::Vertical)
		{
			refCols = 1;
			refRows = baseSet->Rows > 0 ? baseSet->Rows : maxCap;
		}
		else if (baseSet->Layout == CommandLayout::Horizontal)
		{
			refCols = baseSet->Columns > 0 ? baseSet->Columns : maxCap;
			refRows = 1;
		}
		else
		{
			refCols = baseSet->Columns > 0 ? baseSet->Columns : maxCap;
			refCols = std::max(1, std::min(refCols, 32));
			refRows = baseSet->Rows > 0
				? baseSet->Rows
				: std::max(1, (maxCap + refCols - 1) / refCols);
		}
		refCols = std::max(1, std::min(refCols, 32));
		refRows = std::max(1, refRows);

		const SkillGroupData* grp = SkillGroupRegistry::Find(panel.Group);
		const int maxColsCfg = baseSet->MaxColumns > 0
			? baseSet->MaxColumns : (grp ? grp->MaxColumns : 0);
		const int maxRowsCfg = baseSet->MaxRows > 0
			? baseSet->MaxRows : (grp ? grp->MaxRows : 0);
		if (maxColsCfg > 0)
		{
			refCols = std::min(refCols, maxColsCfg);
		}
		if (maxRowsCfg > 0)
		{
			refRows = std::min(refRows, maxRowsCfg);
		}

		anchorWidth = std::max(0, refCols * (bw + sp) - sp);
		anchorHeight = std::max(0, refRows * (bh + sp) - sp);
	}

	int targetX = 0;
	int targetY = 0;
	if (!TryResolveScreenPosition(baseSet, anchorWidth, anchorHeight,
		targetX, targetY))
	{
		ClearPanel(panel);
		return false;
	}
	LayoutPanel(panel, targetX - minX, targetY - minY, count);
	return true;
}

bool SkillUIManager::BuildPanelEntries(SkillPanel& panel, CommandSetData* baseSet,
	const std::vector<CommandSetData*>& sets,
	const std::vector<PanelSlotEntry>& entries,
	const std::vector<TechnoClass*>& units)
{
	++SkillPerf::PanelBuilds;

	if (!baseSet || sets.empty() || entries.empty() || units.empty())
	{
		ClearPanel(panel);
		return false;
	}

	const bool setChanged = panel.Set != baseSet || panel.Sets != sets;
	if (setChanged)
	{
		this->UnregisterPanelSubscriptions(panel);
		this->ReleasePanelButtons(panel);
	}

	std::vector<SkillButton*> oldButtons{};
	if (!setChanged)
	{
		oldButtons = std::move(panel.Buttons);
		panel.Buttons.clear();
	}

	panel.Set = baseSet;
	panel.Sets = sets;
	panel.Combine = baseSet && baseSet->Combine;
	std::vector<PanelSlotEntry> effectiveEntries = entries;
	if (panel.Combine)
	{
		std::set<int> occupied{};
		for (const auto& [slot, ids] : baseSet->SlotButtons)
		{
			if (!ids.empty())
			{
				occupied.insert(slot);
			}
		}
		for (const PanelSlotEntry& entry : effectiveEntries)
		{
			if (entry.Set == baseSet && entry.Slot > 0)
			{
				occupied.insert(entry.Slot);
			}
		}
		int baseSlot = 1;
		for (PanelSlotEntry& entry : effectiveEntries)
		{
			if (entry.Set != baseSet || entry.Slot > 0)
			{
				continue;
			}
			while (occupied.find(baseSlot) != occupied.end())
			{
				++baseSlot;
			}
			entry.Slot = baseSlot;
			occupied.insert(baseSlot);
			++baseSlot;
		}
		int nextSlot = 1;
		for (PanelSlotEntry& entry : effectiveEntries)
		{
			if (entry.Set == baseSet)
			{
				continue;
			}
			while (occupied.find(nextSlot) != occupied.end())
			{
				++nextSlot;
			}
			entry.Slot = nextSlot;
			occupied.insert(nextSlot);
			++nextSlot;
		}
	}
	const std::vector<TechnoClass*>& castUnits = units;

	auto releaseButton = [&](SkillButton* button)
	{
		if (!button)
		{
			return;
		}
		this->UnregisterButton(button);
		SetGadgetInGScreen(button, button->InGScreen, false);
		GameDelete(button);
	};

	const bool limitSlots = !baseSet->Collector && !baseSet->ShowPassengers
		&& !std::any_of(sets.begin(), sets.end(),
			[](const CommandSetData* s) { return s && (s->Collector || s->ShowPassengers); });
	for (const PanelSlotEntry& entry : effectiveEntries)
	{
		if ((!entry.IsPassengerEntry && !entry.Data)
			|| (limitSlots && static_cast<int>(panel.Buttons.size()) >= this->MaxSlots))
		{
			continue;
		}

		if (entry.IsPassengerEntry)
		{
			TechnoClass* container = entry.ContainerKey.Resolve();
			TechnoClass* member = entry.MemberKey.Resolve();
			if (!container || !member || !member->IsAlive)
			{
				continue;
			}

			SkillButton* button = nullptr;
			for (auto it = oldButtons.begin(); it != oldButtons.end(); ++it)
			{
				if (*it && (*it)->IsPassengerButton
					&& (*it)->MemberKey == entry.MemberKey
					&& (*it)->MemberIsOccupant == entry.MemberIsOccupant)
				{
					button = *it;
					oldButtons.erase(it);
					break;
				}
			}
			if (!button)
			{
				for (auto it = oldButtons.begin(); it != oldButtons.end(); ++it)
				{
					if (*it && (*it)->IsPassengerButton)
					{
						button = *it;
						oldButtons.erase(it);
						break;
					}
				}
			}
			if (!button)
			{
				button = GameCreate<SkillButton>(
					entry.Slot, 0, 0, this->ButtonWidth, this->ButtonHeight);
				if (!button)
				{
					continue;
				}
				const bool inScreen = (panel.Presentation == SkillPanelPresentation::Screen);
				button->SetUiHidden(panel.Presentation == SkillPanelPresentation::Hidden);
				SetGadgetInGScreen(button, button->InGScreen, inScreen);
			}

			button->IsPassengerButton = true;
			button->MemberIsOccupant = entry.MemberIsOccupant;
			button->ContainerKey = entry.ContainerKey;
			button->MemberKey = entry.MemberKey;
			button->DynamicButtonData = CommandButtonData{};
			button->DynamicButtonData.Action = CommandAction::EjectPassenger;

			if (TechnoTypeClass* memberType = member->GetTechnoType())
			{
				const bool elite = member->Veterancy.IsElite();
				SHPStruct* cameo = (elite && memberType->AltCameo)
					? memberType->AltCameo : memberType->GetCameo();
				if (!cameo)
				{
					cameo = memberType->Cameo;
				}
				std::string pcxName{};
				if (INIBufferReader* rulesReader = INI::GetSection(INI::Rules, memberType->ID))
				{
					const std::string image = rulesReader->Get<std::string>("Image", memberType->ID);
					if (INIBufferReader* artReader = INI::GetSection(INI::Art, image.c_str()))
					{
						if (elite)
						{
							pcxName = artReader->Get<std::string>("AltCameoPCX", pcxName);
						}
						if (pcxName.empty())
						{
							pcxName = artReader->Get<std::string>("CameoPCX", pcxName);
						}
					}
					if (elite && pcxName.empty())
					{
						pcxName = rulesReader->Get<std::string>("AltCameoPCX", pcxName);
					}
					if (pcxName.empty())
					{
						pcxName = rulesReader->Get<std::string>("CameoPCX", pcxName);
					}
				}
				if (!pcxName.empty())
				{
					button->DynamicButtonData.IconPCX = pcxName;
				}
				else if (cameo)
				{
					button->DynamicButtonData.IconSHP = cameo;
					button->DynamicButtonData.IconSHPLoaded = true;
				}
			}

			button->Button = &button->DynamicButtonData;
			button->Slot = entry.Slot;
			button->Set = entry.Set ? entry.Set : baseSet;
			button->PanelId = this->EnsurePanelId(panel);
			button->GlobalPanel = panel.Global;
			button->CastDisabled = !container->IsOwnedByCurrentPlayer;
			button->SetUiHidden(panel.Presentation == SkillPanelPresentation::Hidden);
			this->EnsureButtonId(button);
			button->EnsureIcon();
			panel.Buttons.push_back(button);
			continue;
		}

		SkillButton* button = nullptr;
		for (auto it = oldButtons.begin(); it != oldButtons.end(); ++it)
		{
			if (*it && !(*it)->IsPassengerButton && (*it)->Button == entry.Data)
			{
				button = *it;
				oldButtons.erase(it);
				break;
			}
		}

		if (!button)
		{
			button = GameCreate<SkillButton>(
				entry.Slot, 0, 0, this->ButtonWidth, this->ButtonHeight);
			if (!button)
			{
				continue;
			}
			button->Button = entry.Data;
			const bool inScreen = (panel.Presentation == SkillPanelPresentation::Screen);
			button->SetUiHidden(panel.Presentation == SkillPanelPresentation::Hidden);
			SetGadgetInGScreen(button, button->InGScreen, inScreen);
		}
		else
		{
			button->Button = entry.Data;
		}
		button->IsPassengerButton = false;
		button->MemberIsOccupant = false;
		button->ContainerKey = {};
		button->MemberKey = {};

		this->EnsureButtonRuntime(panel.Group, entry.Data);
		button->Slot = entry.Slot;
		button->Set = entry.Set ? entry.Set : baseSet;
		std::vector<TechnoClass*> buttonUnits{};
		if (entry.Data->Action == CommandAction::CastSkill)
		{
			for (TechnoClass* unit : castUnits)
			{
				if (!UnitMatchesSet(unit, entry.Set ? entry.Set : baseSet))
				{
					continue;
				}
				SkillStatus* unitStatus = SkillStatus::From(unit);
				if (unitStatus && unitStatus->HasSkill(entry.Data->SkillId))
				{
					buttonUnits.push_back(unit);
				}
			}
		}
		else
		{
			buttonUnits = castUnits;
		}
		button->PanelId = this->EnsurePanelId(panel);
		button->GlobalPanel = panel.Global;
		button->SetUiHidden(panel.Presentation == SkillPanelPresentation::Hidden);
		this->EnsureButtonId(button);
		button->RefreshAvailability(buttonUnits);
		panel.Buttons.push_back(button);
	}

	for (SkillButton* button : oldButtons)
	{
		releaseButton(button);
	}
	if (panel.Buttons.empty())
	{
		ClearPanel(panel);
		return false;
	}

	this->RegisterPanelSubscriptions(panel);
	this->ValidatePanelOwnership(panel);
	return !panel.Buttons.empty();
}

bool SkillUIManager::BuildGroupViewport(SkillPanel& panel, int x, int y,
	int columns, int width, int height, int spacing, bool useSlot,
	PanelLayoutResult& result)
{
	SkillGroupData* group = SkillGroupRegistry::Find(panel.Group);
	CommandSetData* collector = panel.Set && (panel.Set->Collector || panel.Set->ShowPassengers)
		? panel.Set : nullptr;
	if (!group && !collector)
	{
		return false;
	}

	const bool useCameoLayout = (collector && collector->OverrideOriginal)
		|| (group && group->OverrideOriginal);
	if (useCameoLayout)
	{
		panel.VisibleStartRow = 0;
		panel.VisibleStartColumn = 0;
		return false;
	}

	const int groupMaxRows = group ? group->MaxRows : 0;
	const int groupMaxColumns = group ? group->MaxColumns : 0;
	const int groupScrollMode = group ? group->ScrollMode : 0;
	const int groupScrollStep = group ? group->ScrollStep : 1;
	const int maxRowsConfig = collector && collector->MaxRows > 0
		? collector->MaxRows : groupMaxRows;
	const int maxColumnsConfig = collector && collector->MaxColumns > 0
		? collector->MaxColumns : groupMaxColumns;
	const int scrollMode = collector && collector->ScrollMode != 0
		? collector->ScrollMode : groupScrollMode;
	const int scrollStep = collector && collector->ScrollStep > 0
		? collector->ScrollStep : groupScrollStep;
	(void)scrollStep;

	if ((maxRowsConfig <= 0 && maxColumnsConfig <= 0 && scrollMode == 0)
		|| columns <= 0 || panel.Buttons.empty())
	{
		panel.VisibleStartRow = 0;
		panel.VisibleStartColumn = 0;
		return false;
	}

	const int count = static_cast<int>(panel.Buttons.size());
	const int fullRows = std::max(1, (count + columns - 1) / columns);
	const int maxRows = maxRowsConfig > 0
		? std::min(fullRows, maxRowsConfig) : fullRows;
	const int maxColumns = maxColumnsConfig > 0
		? std::min(columns, maxColumnsConfig) : columns;

	int startRow = 0;
	int startColumn = 0;
	if (scrollMode == 1)
	{
		startRow = std::clamp(panel.VisibleStartRow, 0, std::max(0, fullRows - maxRows));
	}
	else if (scrollMode == 2)
	{
		startColumn = std::clamp(panel.VisibleStartColumn, 0,
			std::max(0, columns - maxColumns));
	}
	panel.VisibleStartRow = startRow;
	panel.VisibleStartColumn = startColumn;

	const int visibleRows = std::min(maxRows, std::max(0, fullRows - startRow));
	const int visibleColumns = std::min(maxColumns, std::max(0, columns - startColumn));
	const int pitchX = width + spacing;
	const int pitchY = height + spacing;

	for (size_t i = 0; i < panel.Buttons.size(); ++i)
	{
		SkillButton* button = panel.Buttons[i];
		if (!button)
		{
			continue;
		}
		const int slot = useSlot ? std::max(0, button->Slot - 1) : static_cast<int>(i);
		const int row = slot / columns;
		const int column = slot % columns;
		const bool visible = row >= startRow && row < startRow + visibleRows
			&& column >= startColumn && column < startColumn + visibleColumns;
		result.ButtonVisible[i] = visible ? 1 : 0;
		if (visible)
		{
			result.ButtonRects[i] = {
				x + (column - startColumn) * pitchX,
				y + (row - startRow) * pitchY,
				width, height };
		}
	}

	result.BarRect = {
		x, y,
		std::max(0, visibleColumns * pitchX - spacing),
		std::max(0, visibleRows * pitchY - spacing) };
	result.BarVisible = visibleColumns > 0 && visibleRows > 0;
	return true;
}

void SkillUIManager::ApplyPanelLayout(SkillPanel& panel, const PanelLayoutResult& result)
{
	if (!panel.Bar)
	{
		return;
	}
	if (panel.Presentation == SkillPanelPresentation::Screen
		&& TacticalClass::Instance
		&& panel.Bar->Width > 0 && panel.Bar->Height > 0
		&& (panel.Bar->X != result.BarRect.X
			|| panel.Bar->Y != result.BarRect.Y
			|| panel.Bar->Width != result.BarRect.Width
			|| panel.Bar->Height != result.BarRect.Height
			|| !result.BarVisible))
	{
		TacticalClass::Instance->RegisterDirtyArea(
			RectangleStruct{ panel.Bar->X, panel.Bar->Y, panel.Bar->Width, panel.Bar->Height },
			false);
	}
	panel.Bar->SetPosition(result.BarRect.X, result.BarRect.Y);
	panel.Bar->SetDimension(result.BarRect.Width, result.BarRect.Height);
	panel.Bar->SetUiHidden(!result.BarVisible
		|| panel.Presentation != SkillPanelPresentation::Screen);

	const size_t count = std::min(panel.Buttons.size(), result.ButtonRects.size());
	for (size_t i = 0; i < count; ++i)
	{
		SkillButton* button = panel.Buttons[i];
		if (!button)
		{
			continue;
		}
		const RectangleStruct& rect = result.ButtonRects[i];
		button->SetPosition(rect.X, rect.Y);
		button->SetDimension(rect.Width, rect.Height);
		button->LayoutVisible = i < result.ButtonVisible.size()
			&& result.ButtonVisible[i] != 0;
	}
}

void SkillUIManager::LayoutPanel(SkillPanel& panel, int x, int y, int countOverride)
{
	(void)countOverride;
	panel.LayoutX = x;
	panel.LayoutY = y;
	panel.LastAnchorScreen = { INT_MIN, INT_MIN };
	if (!panel.Bar)
	{
		return;
	}

	PanelLayoutResult result;
	result.ButtonRects.resize(panel.Buttons.size());
	result.ButtonVisible.assign(panel.Buttons.size(), 1);
	for (size_t i = 0; i < panel.Buttons.size(); ++i)
	{
		SkillButton* button = panel.Buttons[i];
		if (!button)
		{
			result.ButtonVisible[i] = 0;
			continue;
		}
		result.ButtonRects[i] = { button->X, button->Y, button->Width, button->Height };
	}

	auto setButtonRect = [&](size_t index, int bx, int by, int bw, int bh)
	{
		if (index < result.ButtonRects.size())
		{
			result.ButtonRects[index] = { bx, by, bw, bh };
		}
	};

	std::vector<CommandSetData*> sets = panel.Sets;
	if (panel.Set && (panel.Set->Collector || (panel.Set->ShowPassengers && !panel.Combine)))
	{
		CommandSetData* base = panel.Set;
		const int width = ClampInt(base->ButtonWidth, 16, 128);
		const int height = ClampInt(base->ButtonHeight, 16, 128);
		const int spacing = ClampInt(base->Spacing, 0, 32);
		const int count = static_cast<int>(panel.Buttons.size());
		int columns = base->Columns > 0 ? base->Columns : std::max(1, count);
		if (base->Layout == CommandLayout::Vertical)
		{
			columns = 1;
		}
		columns = std::max(1, std::min(columns, 32));
		for (size_t i = 0; i < panel.Buttons.size(); ++i)
		{
			const int col = static_cast<int>(i) % columns;
			const int row = static_cast<int>(i) / columns;
			setButtonRect(i, x + col * (width + spacing),
				y + row * (height + spacing), width, height);
		}
		const int rows = std::max(1, (count + columns - 1) / columns);
		result.BarRect = { x, y,
			columns * (width + spacing) - spacing,
			rows * (height + spacing) - spacing };
		result.BarVisible = true;
		BuildGroupViewport(panel, x, y, columns, width, height, spacing, false, result);
		ApplyPanelLayout(panel, result);
		return;
	}
	if (panel.Combine && panel.Set)
	{
		CommandSetData* base = panel.Set;
		const int width = ClampInt(base->ButtonWidth, 16, 128);
		const int height = ClampInt(base->ButtonHeight, 16, 128);
		const int spacing = ClampInt(base->Spacing, 0, 32);
		const int count = static_cast<int>(panel.Buttons.size());
		int columns = base->Columns > 0 ? base->Columns : std::max(1, count);
		if (base->Layout == CommandLayout::Vertical)
		{
			columns = 1;
		}
		columns = std::max(1, std::min(columns, 32));
		for (size_t i = 0; i < panel.Buttons.size(); ++i)
		{
			SkillButton* button = panel.Buttons[i];
			if (!button)
			{
				continue;
			}
			const int slot = std::max(0, button->Slot - 1);
			const int col = slot % columns;
			const int row = slot / columns;
			setButtonRect(i, x + col * (width + spacing),
				y + row * (height + spacing), width, height);
		}
		const int rows = std::max(1, (count + columns - 1) / columns);
		result.BarRect = { x, y,
			columns * (width + spacing) - spacing,
			rows * (height + spacing) - spacing };
		result.BarVisible = true;
		BuildGroupViewport(panel, x, y, columns, width, height, spacing, true, result);
		ApplyPanelLayout(panel, result);
		return;
	}

	if (sets.empty() && panel.Set)
	{
		sets.push_back(panel.Set);
	}
	if (sets.empty())
	{
		result.ButtonVisible.assign(panel.Buttons.size(), 0);
		result.BarVisible = false;
		result.BarRect = { 0, 0, 0, 0 };
		ApplyPanelLayout(panel, result);
		return;
	}

	bool haveButtons = false;
	int minX = 0;
	int minY = 0;
	int maxX = 0;
	int maxY = 0;
	int lastX = x;
	int lastY = y;

	for (CommandSetData* set : sets)
	{
		if (!set)
		{
			continue;
		}
		std::vector<SkillButton*> setButtons{};
		for (SkillButton* button : panel.Buttons)
		{
			if (!button || !button->Button)
			{
				continue;
			}
			if (button->Set == set || (!button->Set && set == panel.Set))
			{
				setButtons.push_back(button);
			}
		}
		if (setButtons.empty())
		{
			continue;
		}

		int originX = x;
		int originY = y;
		if (haveButtons)
		{
			originX = lastX + set->StackOffset.X;
			originY = lastY + set->StackOffset.Y;
		}

		const int buttonWidth = ClampInt(set->ButtonWidth, 16, 128);
		const int buttonHeight = ClampInt(set->ButtonHeight, 16, 128);
		const int spacing = ClampInt(set->Spacing, 0, 32);
		const int count = static_cast<int>(setButtons.size());
		int columns = set->Columns > 0 ? set->Columns : std::max(1, count);
		int rows = set->Rows > 0 ? set->Rows : (count + columns - 1) / columns;
		if (set->Layout == CommandLayout::Horizontal)
		{
			columns = count;
			rows = 1;
		}
		else if (set->Layout == CommandLayout::Vertical)
		{
			columns = 1;
			rows = count;
		}

		for (int i = 0; i < count; ++i)
		{
			SkillButton* button = setButtons[i];
			const int column = i % columns;
			const int row = i / columns;
			const int buttonX = originX + column * (buttonWidth + spacing);
			const int buttonY = originY + row * (buttonHeight + spacing);
			const auto it = std::find(panel.Buttons.begin(), panel.Buttons.end(), button);
			if (it == panel.Buttons.end())
			{
				continue;
			}
			setButtonRect(static_cast<size_t>(it - panel.Buttons.begin()),
				buttonX, buttonY, buttonWidth, buttonHeight);
			lastX = buttonX;
			lastY = buttonY;

			const int right = buttonX + buttonWidth;
			const int bottom = buttonY + buttonHeight;
			if (!haveButtons)
			{
				haveButtons = true;
				minX = buttonX;
				minY = buttonY;
				maxX = right;
				maxY = bottom;
			}
			else
			{
				minX = std::min(minX, buttonX);
				minY = std::min(minY, buttonY);
				maxX = std::max(maxX, right);
				maxY = std::max(maxY, bottom);
			}
		}
	}

	if (!haveButtons)
	{
		result.ButtonVisible.assign(panel.Buttons.size(), 0);
		result.BarVisible = false;
		result.BarRect = { 0, 0, 0, 0 };
		ApplyPanelLayout(panel, result);
		return;
	}
	result.BarRect = { minX - 4, minY - 4, maxX - minX + 8, maxY - minY + 8 };
	result.BarVisible = true;
	if (sets.size() == 1 && panel.Set && panel.Set->Layout == CommandLayout::Grid)
	{
		const int columns = panel.Set->Columns > 0
			? panel.Set->Columns : std::max(1, static_cast<int>(panel.Buttons.size()));
		const int width = ClampInt(panel.Set->ButtonWidth, 16, 128);
		const int height = ClampInt(panel.Set->ButtonHeight, 16, 128);
		const int spacing = ClampInt(panel.Set->Spacing, 0, 32);
		BuildGroupViewport(panel, x, y, columns, width, height, spacing, false, result);
	}
	ApplyPanelLayout(panel, result);
}

void SkillUIManager::RegisterGlobalUnit(TechnoClass* unit)
{
	if (!unit)
	{
		return;
	}
	IndexLiveUnit(unit);
	const UnitKey key = MakeUnitKey(unit);
	if (SkillUIManager::Instance.UnitCreationOrder.find(key)
		== SkillUIManager::Instance.UnitCreationOrder.end())
	{
		SkillUIManager::Instance.UnitCreationOrder[key] =
			++SkillUIManager::Instance.NextUnitCreationOrder;
	}
	if (SkillUIManager::Instance.IsGlobalIndexReady())
	{
		SkillUIManager::Instance.RefreshGlobalForUnit(unit);
	}
}

void SkillUIManager::UnregisterGlobalUnit(TechnoClass* unit)
{
	if (!unit)
	{
		return;
	}
	const UnitKey key = MakeUnitKey(unit);
	if (SkillUIManager::Instance.IsGlobalIndexReady())
	{
		SkillUIManager::Instance.RefreshGlobalForUnit(unit, false);
	}
	else
	{
		SkillUIManager::Instance.GlobalCarrierIndex.erase(key);
	}
	SkillUIManager::Instance.UnitCreationOrder.erase(key);
}

void SkillUIManager::RebuildGlobalIndexForUnit(const UnitKey& key)
{
	this->GlobalCarrierIndex.erase(key);
	std::vector<std::string> groups{};
	for (const auto& [groupId, group] : this->Groups)
	{
		if (group.Global && group.Members.find(key) != group.Members.end())
		{
			groups.push_back(groupId);
		}
	}
	if (!groups.empty())
	{
		this->GlobalCarrierIndex[key] = std::move(groups);
	}
}

void SkillUIManager::RebuildGlobalIndex()
{
	this->GlobalCarrierIndex.clear();
	for (const auto& [groupId, group] : this->Groups)
	{
		if (!group.Global)
		{
			continue;
		}
		for (const auto& [key, runtime] : group.Members)
		{
			(void)runtime;
			this->GlobalCarrierIndex[key].push_back(groupId);
		}
	}
}

void SkillUIManager::RefreshGlobalForUnit(TechnoClass* unit, bool collect,
	int eligibleOverride)
{
	if (!unit || !this->IsGlobalIndexReady())
	{
		return;
	}
	const bool eligible = eligibleOverride >= 0
		? eligibleOverride != 0 : IsPanelUnit(unit);
	const UnitKey key = MakeUnitKey(unit);
	const bool indexed = this->GlobalCarrierIndex.find(key)
		!= this->GlobalCarrierIndex.end();
	if (!indexed && !eligible)
	{
		this->RemoveUnitFromGroupScope(unit, true);
		this->RebuildGlobalIndexForUnit(key);
		return;
	}
	for (const auto& [groupId, group] : this->Groups)
	{
		if (group.Global && group.Members.find(key) != group.Members.end())
		{
			this->Invalidate(SkillInvalidateReason::GlobalGroups, groupId);
		}
	}
	this->GlobalCarrierIndex.erase(key);

	this->RemoveUnitFromGroupScope(unit, true);

	if (collect && eligible)
	{
		this->CollectGroupsForUnits({ unit }, true);
	}
	for (const auto& [groupId, group] : this->Groups)
	{
		if (group.Global && group.Members.find(key) != group.Members.end())
		{
			this->Invalidate(SkillInvalidateReason::GlobalGroups, groupId);
		}
	}
	this->RebuildGlobalIndexForUnit(key);
}

void SkillUIManager::EnsureGlobalCarrierIndex()
{
	if (!this->GlobalSetsReady)
	{
		const auto rules = INI::GetRules();
		if (!rules.empty())
		{
			for (const std::string& fileName : rules)
			{
				INIFileBuffer* file = INIBufferManager::FindFile(fileName);
				if (!file)
				{
					continue;
				}
				for (const std::string& section : file->GetSectionNames())
				{
					INIBufferReader* reader = INI::GetSection(INI::Rules, section.c_str());
					if (reader && reader->Get<bool>("UI.IsGlobal", false))
					{
						CommandSetRegistry::GetOrRegister(section);
					}
				}
			}
		}
		this->GlobalSetsReady = true;
		for (const std::string& id : EffectiveDefaultPassengerSets())
		{
			if (!id.empty())
			{
				CommandSetRegistry::GetOrRegister(id);
			}
		}
		this->RebuildGroupPresets();
	}

	if (!this->IsGlobalIndexReady())
	{
		this->GlobalCarrierIndex.clear();
		for (auto it = this->Groups.begin(); it != this->Groups.end();)
		{
			if (it->second.Global)
			{
				it = this->Groups.erase(it);
			}
			else
			{
				++it;
			}
		}
		if (TechnoClass::Array)
		{
			for (int i = 0; i < TechnoClass::Array->Count; ++i)
			{
				TechnoClass* unit = TechnoClass::Array->GetItem(i);
				if (IsPanelUnit(unit))
				{
					this->CollectGroupsForUnits({ unit }, true);
				}
			}
		}
		this->RebuildGlobalIndex();
		this->DirtyGlobalGroups.erase(this->GlobalAllGroupsKey);
	}
}

static int PanelGroupPriority(const SkillPanel* panel)
{
	if (!panel)
	{
		return 0;
	}
	auto preset = SkillUIManager::Instance.GroupPresets.find(panel->Group);
	if (preset != SkillUIManager::Instance.GroupPresets.end())
	{
		return preset->second.Priority;
	}
	return panel->Set ? panel->Set->Priority : 0;
}

static int PanelGroupCreationOrder(const SkillPanel* panel)
{
	if (!panel)
	{
		return std::numeric_limits<int>::max();
	}
	const auto& order = SkillUIManager::Instance.GroupCreationOrder;
	auto it = std::find(order.begin(), order.end(), panel->Group);
	return it == order.end()
		? std::numeric_limits<int>::max()
		: static_cast<int>(std::distance(order.begin(), it));
}

static std::vector<SkillPanel*> DisplayablePanels()
{
	std::vector<SkillPanel*> active{};
	for (SkillPanel& panel : SkillUIManager::Instance.Panels)
	{
		if (panel.Global || panel.IndependentLocal
			|| !panel.Set || !panel.Bar || panel.Buttons.empty())
		{
			continue;
		}
		active.push_back(&panel);
	}
	std::sort(active.begin(), active.end(),
		[](const SkillPanel* a, const SkillPanel* b)
		{
			const int aPriority = PanelGroupPriority(a);
			const int bPriority = PanelGroupPriority(b);
			if (aPriority != bPriority)
			{
				return aPriority > bPriority;
			}
			const int aOrder = PanelGroupCreationOrder(a);
			const int bOrder = PanelGroupCreationOrder(b);
			if (aOrder != bOrder)
			{
				return aOrder < bOrder;
			}
			return a->Group < b->Group;
		});
	return active;
}

void SkillUIManager::RemoveUnitFromGroupScope(TechnoClass* unit, bool global)
{
	if (!unit)
	{
		return;
	}
	const UnitKey key = MakeUnitKey(unit);
	for (auto it = this->Groups.begin(); it != this->Groups.end();)
	{
		GroupRuntime& group = it->second;
		if (group.Global != global || group.Members.find(key) == group.Members.end())
		{
			++it;
			continue;
		}
		group.Members.erase(key);
		for (ButtonRuntime& button : group.Buttons)
		{
			button.Contributions.erase(key);
			button.Aggregate = BuildButtonAggregate(button, button.SkillId);
		}
		group.Cooldowns.EraseUnit(key);
		group.MemberOrder.erase(
			std::remove(group.MemberOrder.begin(), group.MemberOrder.end(), key),
			group.MemberOrder.end());
		if (group.Focus == key)
		{
			group.Focus = UnitKey{};
		}
		this->RecomputeGroupFocus(group);
		group.Dirty = true;
		if (group.Members.empty() && !this->GroupHasVisibleButton(group))
		{
			it = this->Groups.erase(it);
		}
		else
		{
			++it;
		}
	}
}

void SkillUIManager::AddLocalUnit(TechnoClass* unit)
{
	if (IsLocalPanelUnit(unit))
	{
		this->CollectGroupsForUnits({ unit }, false);
	}
}

void SkillUIManager::RemoveLocalUnit(TechnoClass* unit)
{
	this->RemoveUnitFromGroupScope(unit, false);
}

void SkillUIManager::SortLocalGroups()
{
	for (auto& [groupId, group] : this->Groups)
	{
		(void)groupId;
		if (!group.Global)
		{
			this->SortGroupSets(group);
		}
	}
}

void SkillUIManager::ApplyLocalSelectionDelta(
	const std::vector<TechnoClass*>& previous,
	const std::vector<TechnoClass*>& current)
{
	std::unordered_set<TechnoClass*> currentSet(current.begin(), current.end());
	std::unordered_set<TechnoClass*> previousSet(previous.begin(), previous.end());
	const bool singleSelectTransition = (previous.size() == 1) != (current.size() == 1);
	for (TechnoClass* unit : previous)
	{
		if (currentSet.find(unit) == currentSet.end())
		{
			this->RemoveLocalUnit(unit);
		}
		else if (singleSelectTransition)
		{
			this->RemoveLocalUnit(unit);
			this->AddLocalUnit(unit);
		}
	}
	for (TechnoClass* unit : current)
	{
		if (previousSet.find(unit) == previousSet.end())
		{
			this->AddLocalUnit(unit);
		}
	}
	this->SortLocalGroups();
	this->Invalidate(SkillInvalidateReason::LocalGroups);
}

void SkillUIManager::RefreshLocalForUnit(TechnoClass* unit, bool resetPinned)
{
	if (!this->IsUnitSelected(unit))
	{
		return;
	}
	if (!IsLocalPanelUnit(unit))
	{
		this->RemoveLocalUnit(unit);
		this->Invalidate(SkillInvalidateReason::LocalGroups);
		return;
	}
	this->RemoveLocalUnit(unit);
	this->AddLocalUnit(unit);
	this->SortLocalGroups();
	if (resetPinned)
	{
		this->DisplayPinned = false;
	}
	this->Invalidate(SkillInvalidateReason::LocalGroups);
}

bool SkillUIManager::CollectGroupsForUnits(
	const std::vector<TechnoClass*>& units, bool global,
	const std::set<std::string>* onlyGroups)
{
	bool any = false;
	auto acceptGroup = [&](const CommandSetData* set)
	{
		return set && (!onlyGroups
			|| onlyGroups->find(NormalizeGroupId(set->Group)) != onlyGroups->end());
	};
	auto tryAddSetForUnit = [&](TechnoClass* unit, CommandSetData* set, bool requirePassengerSet)
	{
		if (!set || set->IsGlobal != global || !acceptGroup(set))
		{
			return;
		}
		if (requirePassengerSet && !set->ShowPassengers)
		{
			return;
		}
		if (set->ShowPassengers)
		{
			if (global || this->SelectedUnits.size() != 1
				|| !this->IsUnitSelected(unit)
				|| CountContainerMembers(unit) <= 0)
			{
				return;
			}
		}
		if (!UnitMatchesSet(unit, set))
		{
			return;
		}
		if (global && !SetHasVisibleContribution(unit, set))
		{
			return;
		}
		GroupRuntime* group = this->FindOrCreateGroup(set->Group, global, set);
		if (!group)
		{
			return;
		}
		group->Global = global;
		if (std::find(group->Sets.begin(), group->Sets.end(), set)
			== group->Sets.end())
		{
			group->Sets.push_back(set);
		}
		this->AddUnitToGroup(*group, unit);
		any = true;
	};
	for (TechnoClass* unit : units)
	{
		if (global ? !IsPanelUnit(unit) : !IsLocalPanelUnit(unit))
		{
			continue;
		}
		TechnoTypeExt::TypeData* typeData =
			GetTypeData<TechnoTypeExt, TechnoTypeExt::TypeData>(unit->GetTechnoType());
		if (typeData)
		{
			for (const std::string& id : typeData->CommandSets)
			{
				tryAddSetForUnit(unit, CommandSetRegistry::GetOrRegister(id), false);
			}
		}
		if (SkillStatus* status = SkillStatus::From(unit))
		{
			for (const std::string& id : status->GetGrantedCommandSets())
			{
				tryAddSetForUnit(unit, CommandSetRegistry::GetOrRegister(id), false);
			}
		}
		if (!global && IsPotentialContainerTechno(unit))
		{
			for (const std::string& id : EffectiveDefaultPassengerSets())
			{
				tryAddSetForUnit(unit, CommandSetRegistry::GetOrRegister(id), true);
			}
		}
	}
	return any;
}

void SkillUIManager::RebuildGroupsForUnits(
	const std::vector<TechnoClass*>& units, bool global,
	const std::set<std::string>* onlyGroups)
{
	auto acceptGroup = [&](const std::string& groupId)
	{
		return !onlyGroups || onlyGroups->find(groupId) != onlyGroups->end();
	};
	std::map<std::string, UnitKey> previousFocus{};
	for (const auto& [groupId, group] : this->Groups)
	{
		if (group.Global == global && acceptGroup(groupId) && group.Focus.IsValid())
		{
			previousFocus[groupId] = group.Focus;
		}
	}

	for (auto it = this->Groups.begin(); it != this->Groups.end();)
	{
		if (it->second.Global == global && acceptGroup(it->first))
		{
			it = this->Groups.erase(it);
		}
		else
		{
			++it;
		}
	}

	this->CollectGroupsForUnits(units, global, onlyGroups);
	if (!global)
	{
		for (const SkillSetOverride& entry : this->ActiveOverrides)
		{
			CommandSetData* set = CommandSetRegistry::GetOrRegister(entry.Id);
			if (!set || set->IsGlobal
				|| !acceptGroup(NormalizeGroupId(set->Group)))
			{
				continue;
			}
			GroupRuntime* group = this->FindOrCreateGroup(set->Group, false, set);
			if (!group)
			{
				continue;
			}
			group->Global = false;
			if (std::find(group->Sets.begin(), group->Sets.end(), set)
				== group->Sets.end())
			{
				group->Sets.push_back(set);
			}
			for (TechnoClass* unit : ResolveUnitKeys(entry.Units))
			{
				if (UnitMatchesSet(unit, set))
				{
					this->AddUnitToGroup(*group, unit);
				}
			}
		}
	}

	for (auto& [groupId, group] : this->Groups)
	{
		if (group.Global == global && acceptGroup(groupId))
		{
			this->SortGroupSets(group);
		}
	}
	for (auto& [groupId, group] : this->Groups)
	{
		if (!acceptGroup(groupId))
		{
			continue;
		}
		auto previous = previousFocus.find(groupId);
		if (previous != previousFocus.end()
			&& group.Members.find(previous->second) != group.Members.end())
		{
			group.Focus = previous->second;
		}
		else
		{
			this->RecomputeGroupFocus(group);
		}
	}
}

void SkillUIManager::RefreshDirtyButtons()
{
	if (!this->AnyButtonDirty)
	{
		return;
	}
	this->AnyButtonDirty = false;
	for (SkillPanel& panel : this->Panels)
	{
		for (SkillButton* button : panel.Buttons)
		{
			if (!button || !button->Button)
			{
				continue;
			}
			ButtonRuntime* runtime = button->Runtime();
			if (!runtime || !runtime->Dirty)
			{
				continue;
			}
			runtime->Aggregate = BuildButtonAggregate(
				*runtime, button->Button->SkillId);
			button->CastDisabled = !runtime->Aggregate.CanCast
				|| !runtime->Aggregate.OwnerCanCast;
			runtime->Dirty = false;
			if (button->SidebarSurface)
			{
				OriginalSidebar::MarkDirty();
			}
		}
	}
}

void SkillUIManager::MarkHouseConditionsDirty()
{
	this->Invalidate(SkillInvalidateReason::HouseConditions);
}

void SkillUIManager::Invalidate(SkillInvalidateReason reason,
	const std::string& groupId)
{
	switch (reason)
	{
	case SkillInvalidateReason::LocalGroups:
		this->InvalidateMask |= static_cast<uint8_t>(SkillInvalidateBit::Local);
		break;
	case SkillInvalidateReason::GlobalGroups:
		if (groupId.empty())
		{
			this->DirtyGlobalGroups.insert(this->GlobalAllGroupsKey);
		}
		else
		{
			this->DirtyGlobalGroups.insert(groupId);
		}
		break;
	case SkillInvalidateReason::HouseConditions:
		for (auto& [id, group] : this->Groups)
		{
			group.Dirty = true;
			if (group.Global)
			{
				this->DirtyGlobalGroups.insert(id);
			}
			else
			{
				this->InvalidateMask |= static_cast<uint8_t>(SkillInvalidateBit::Local);
			}
		}
		break;
	case SkillInvalidateReason::DisplayCycle:
		this->InvalidateMask |= static_cast<uint8_t>(SkillInvalidateBit::Display);
		break;
	case SkillInvalidateReason::All:
	default:
		this->InvalidateMask |= static_cast<uint8_t>(SkillInvalidateBit::Local)
			| static_cast<uint8_t>(SkillInvalidateBit::Display);
		this->DirtyGlobalGroups.insert(this->GlobalAllGroupsKey);
		break;
	}
}

void SkillUIManager::ApplyGroups(bool fullGlobalRefresh)
{
	std::unordered_set<std::string> active{};
	for (auto& [groupId, group] : this->Groups)
	{
		if (group.Members.empty())
		{
			continue;
		}
		const bool globalDirtyForGroup = fullGlobalRefresh
			|| this->DirtyGlobalGroups.find(groupId) != this->DirtyGlobalGroups.end();
		const bool dirty = (group.Global && globalDirtyForGroup) || group.Dirty;
		if (group.Dormant && !dirty)
		{
			continue;
		}
		SkillPanel* panel = nullptr;
		for (SkillPanel& existing : this->Panels)
		{
			if (existing.Group == groupId)
			{
				panel = &existing;
				break;
			}
		}
		if (!panel && dirty)
		{
			for (SkillPanel& existing : this->Panels)
			{
				if (!existing.Set && existing.Buttons.empty())
				{
					panel = &existing;
					break;
				}
			}
		}
		if (!panel && dirty)
		{
			const int usedPanels = static_cast<int>(std::count_if(
				this->Panels.begin(), this->Panels.end(),
				[](const SkillPanel& existing) { return existing.Set != nullptr; }));
			if (usedPanels < 32)
			{
				this->Panels.emplace_back();
				panel = &this->Panels.back();
			}
		}
		if (panel)
		{
			panel->Global = group.Global;
			if (panel->Bar)
			{
				panel->Bar->GlobalPanel = panel->Global;
			}
		}
		if (panel && panel->Group != groupId)
		{
			panel->Group = groupId;
			this->EnsureDynamicPanel(*panel);
		}
		if (!panel)
		{
			continue;
		}
		if (!dirty)
		{
			active.insert(groupId);
			continue;
		}
		if (group.Sets.empty())
		{
			group.Dormant = true;
			group.Dirty = false;
			continue;
		}

		std::vector<TechnoClass*> units{};
		units.reserve(group.Members.size());
		for (const UnitKey& key : group.MemberOrder)
		{
			auto member = group.Members.find(key);
			if (member != group.Members.end())
			{
				TechnoClass* resolved = member->second.Unit.Resolve();
				if (resolved && std::find(units.begin(), units.end(), resolved) == units.end())
				{
					units.push_back(resolved);
				}
			}
		}
		if (units.empty())
		{
			group.Dormant = true;
			group.Dirty = false;
			continue;
		}

		if (this->RefreshPanel(*panel, group.Sets, units))
		{
			if (!this->PanelHasVisibleButton(*panel))
			{
				group.Dormant = true;
				group.Dirty = false;
				this->ClearPanel(*panel);
				continue;
			}
			group.Dormant = false;
			group.Dirty = false;
			active.insert(groupId);
		}
		else
		{
			group.Dormant = true;
			group.Dirty = false;
		}
	}

	for (SkillPanel& panel : this->Panels)
	{
		if (!panel.Group.empty() && active.find(panel.Group) == active.end())
		{
			this->ClearPanel(panel);
		}
	}
	this->DirtyGlobalGroups.clear();
#ifdef _DEBUG
	if (!this->ValidateGroups())
	{
		++this->GroupInvariantFailures;
		static bool reported = false;
		if (!reported)
		{
			reported = true;
			Debug::Log("[SkillUI] group invariant failed groups=%d failures=%llu\n",
				static_cast<int>(this->Groups.size()),
				static_cast<unsigned long long>(this->GroupInvariantFailures));
		}
	}
#endif
	this->EnsureDisplayedGroup();
	this->RebuildActivePanels();
}

bool SkillUIManager::PanelHasVisibleButton(const SkillPanel& panel) const
{
	for (SkillButton* button : panel.Buttons)
	{
		if (!button || !button->Button)
		{
			continue;
		}
		if (button->Button->Action != CommandAction::CastSkill)
		{
			return true;
		}
		const ButtonRuntime* runtime = this->FindButtonRuntime(
			panel.Group, button->Button);
		if (runtime && runtime->Aggregate.Visible)
		{
			return true;
		}
	}
	return false;
}

bool SkillUIManager::GroupHasVisibleButton(const GroupRuntime& group) const
{
	for (const ButtonRuntime& button : group.Buttons)
	{
		if (button.Aggregate.Visible)
		{
			return true;
		}
	}
	return false;
}

bool SkillUIManager::ValidateGroups() const
{
	for (const auto& [groupId, group] : this->Groups)
	{
		if (group.PresetId.empty() || group.PresetId != groupId)
		{
			return false;
		}
		for (CommandSetData* set : group.Sets)
		{
			if (!set)
			{
				return false;
			}
		}
		std::set<UnitKey> ordered{};
		for (const UnitKey& key : group.MemberOrder)
		{
			if (!ordered.insert(key).second
				|| group.Members.find(key) == group.Members.end())
			{
				return false;
			}
		}
		if (group.Focus.IsValid()
			&& group.Members.find(group.Focus) == group.Members.end())
		{
			return false;
		}
		for (const auto& [key, runtime] : group.Members)
		{
			if (!key.Resolve() || runtime.Unit != key)
			{
				return false;
			}
		}
		for (const ButtonRuntime& button : group.Buttons)
		{
			for (const auto& [key, contribution] : button.Contributions)
			{
				(void)contribution;
				if (group.Members.find(key) == group.Members.end())
				{
					return false;
				}
			}
		}
		if (group.Global)
		{
			for (const auto& [key, runtime] : group.Members)
			{
				(void)runtime;
				auto index = this->GlobalCarrierIndex.find(key);
				if (index == this->GlobalCarrierIndex.end()
					|| std::find(index->second.begin(), index->second.end(), groupId)
						== index->second.end())
				{
					return false;
				}
			}
		}
	}
	return true;
}

void SkillUIManager::EnsureDisplayedGroup()
{
	const std::vector<SkillPanel*> active = DisplayablePanels();
	if (active.empty())
	{
		this->DisplayedGroup.clear();
		return;
	}
	SkillPanel* best = nullptr;
	for (SkillPanel* panel : active)
	{
		if (!panel)
		{
			continue;
		}
		if (!best || (panel->Set && best->Set
			&& panel->Set->Priority > best->Set->Priority))
		{
			best = panel;
		}
		if (this->DisplayPinned && panel->Group == this->DisplayedGroup)
		{
			return;
		}
	}
	if (best)
	{
		this->DisplayedGroup = best->Group;
	}
}

void SkillUIManager::CycleDisplayedGroup()
{
	const std::vector<SkillPanel*> active = DisplayablePanels();
	if (active.empty())
	{
		this->DisplayedGroup.clear();
		return;
	}
	size_t current = active.size();
	for (size_t i = 0; i < active.size(); ++i)
	{
		if (active[i]->Group == this->DisplayedGroup)
		{
			current = i;
			break;
		}
	}
	if (current == active.size())
	{
		this->EnsureDisplayedGroup();
		return;
	}
	const size_t next = (current + 1) % active.size();
	this->DisplayedGroup = active[next]->Group;
	this->DisplayPinned = true;
}

bool SkillUIManager::PanelOverrideActive(const SkillPanel& panel)
{
	const CommandSetData* collector = panel.Set && (panel.Set->Collector || panel.Set->ShowPassengers)
		? panel.Set : nullptr;
	if (collector && collector->OverrideOriginal)
	{
		return true;
	}
	const SkillGroupData* group = SkillGroupRegistry::Find(panel.Group);
	return group && group->OverrideOriginal;
}

void SkillUIManager::SetGadgetInGScreen(GadgetClass* gadget, bool& inGScreen, bool desired)
{
	if (!gadget || inGScreen == desired || !GScreenClass::Instance)
	{
		return;
	}
	if (desired)
	{
		inGScreen = GScreenAddButton(GScreenClass::Instance.get(), gadget);
		return;
	}
	ClearGadgetReferences(gadget);
	GScreenRemoveButton(GScreenClass::Instance.get(), gadget);
	inGScreen = false;
}

void SkillUIManager::ApplyPanelPresentation(SkillPanel& panel, SkillPanelPresentation mode)
{
	const bool changed = (panel.Presentation != mode);
	if (changed && panel.Presentation == SkillPanelPresentation::Screen
		&& TacticalClass::Instance && panel.Bar
		&& panel.Bar->Width > 0 && panel.Bar->Height > 0)
	{
		TacticalClass::Instance->RegisterDirtyArea(
			RectangleStruct{ panel.Bar->X, panel.Bar->Y, panel.Bar->Width, panel.Bar->Height },
			false);
	}

	if (mode == SkillPanelPresentation::Hidden)
	{
		if (panel.Bar)
		{
			panel.Bar->SidebarSurface = false;
			panel.Bar->SetUiHidden(true);
			SetGadgetInGScreen(panel.Bar, panel.Bar->InGScreen, false);
		}
		for (SkillButton* button : panel.Buttons)
		{
			if (!button)
			{
				continue;
			}
			button->SidebarSurface = false;
			button->LayoutVisible = false;
			button->SetUiHidden(true);
			SetGadgetInGScreen(button, button->InGScreen, false);
		}
	}
	else if (mode == SkillPanelPresentation::Sidebar)
	{
		if (panel.Bar)
		{
			panel.Bar->SidebarSurface = false;
			panel.Bar->SetUiHidden(true);
			SetGadgetInGScreen(panel.Bar, panel.Bar->InGScreen, false);
		}
		for (SkillButton* button : panel.Buttons)
		{
			if (!button)
			{
				continue;
			}
			button->SidebarSurface = false;
			button->LayoutVisible = false;
			button->SetUiHidden(false);
			SetGadgetInGScreen(button, button->InGScreen, false);
		}
	}
	else
	{
		if (panel.Bar)
		{
			panel.Bar->SidebarSurface = false;
			if (changed)
			{
				panel.Bar->SetUiHidden(true);
			}
			SetGadgetInGScreen(panel.Bar, panel.Bar->InGScreen, true);
		}
		for (SkillButton* button : panel.Buttons)
		{
			if (!button)
			{
				continue;
			}
			button->SidebarSurface = false;
			if (changed)
			{
				button->LayoutVisible = false;
			}
			button->SetUiHidden(false);
			SetGadgetInGScreen(button, button->InGScreen, true);
		}
	}
	if (changed)
	{
		panel.LayoutDirty = mode != SkillPanelPresentation::Hidden;
		panel.Presentation = mode;
	}
}

void SkillUIManager::RefreshActivePanelLayouts()
{
	for (SkillPanel& panel : this->Panels)
	{
		if (!panel.LayoutDirty)
		{
			continue;
		}
		if (panel.Presentation == SkillPanelPresentation::Screen)
		{
			LayoutPanel(panel, panel.LayoutX, panel.LayoutY, 0);
			panel.LayoutDirty = false;
		}
		else if (panel.Presentation == SkillPanelPresentation::Hidden)
		{
			panel.LayoutDirty = false;
		}
	}
}

void SkillUIManager::MarkSidebarLayoutClean()
{
	for (SkillPanel& panel : this->Panels)
	{
		if (panel.Presentation == SkillPanelPresentation::Sidebar)
		{
			panel.LayoutDirty = false;
		}
	}
}

void SkillUIManager::CommitPresentationState(bool hideAll)
{
	this->ActivePanels.clear();
	bool anyUnitAnchored = false;
	for (SkillPanel& panel : this->Panels)
	{
		const bool active = !hideAll && (panel.Global || panel.IndependentLocal
			|| (!this->DisplayedGroup.empty() && panel.Group == this->DisplayedGroup));
		if (!active || !panel.Set || !panel.Bar || panel.Buttons.empty())
		{
			this->ApplyPanelPresentation(panel, SkillPanelPresentation::Hidden);
			continue;
		}

		const auto mode = PanelOverrideActive(panel)
			? SkillPanelPresentation::Sidebar
			: SkillPanelPresentation::Screen;
		this->ApplyPanelPresentation(panel, mode);
		this->ActivePanels.push_back(this->EnsurePanelId(panel));
		if (mode == SkillPanelPresentation::Screen
			&& !panel.Global && panel.Set->Anchor == CommandAnchor::Unit)
		{
			anyUnitAnchored = true;
		}
	}
	this->HasUnitAnchoredPanels = anyUnitAnchored;
	this->Visible = !this->ActivePanels.empty();
}

void SkillUIManager::RebuildActivePanels()
{
	this->CommitPresentationState(false);
}

void SkillUIManager::NotifySelectionChanged()
{
	SkillUiEvent event{};
	event.Type = SkillUiEventType::SelectionChanged;
	for (auto it = SkillUIManager::Instance.SkillUiEvents.begin();
		it != SkillUIManager::Instance.SkillUiEvents.end();)
	{
		if (it->Type == SkillUiEventType::SelectionChanged)
		{
			it = SkillUIManager::Instance.SkillUiEvents.erase(it);
		}
		else
		{
			++it;
		}
	}
	SkillUIManager::Instance.SkillUiEvents.push_back(std::move(event));
}

void SkillUIManager::NotifyContainerMembersChanged(TechnoClass* container)
{
	if (!container || Unsorted::ScenarioInit > 0)
	{
		return;
	}
	SkillUIManager& mgr = SkillUIManager::Instance;
	if (mgr.SelectedUnits.size() != 1 || !mgr.IsUnitSelected(container))
	{
		return;
	}
	const UnitKey key = MakeUnitKey(container);
	if (!key.IsValid() || mgr.RetiredUnits.find(key) != mgr.RetiredUnits.end())
	{
		return;
	}
	for (const SkillUiEvent& queued : mgr.SkillUiEvents)
	{
		if (queued.Type == SkillUiEventType::ContainerMembersChanged
			&& queued.Key == key)
		{
			return;
		}
	}
	SkillUiEvent event{};
	event.Type = SkillUiEventType::ContainerMembersChanged;
	event.Key = key;
	event.UnitId = container->UniqueID;
	mgr.SkillUiEvents.push_back(std::move(event));
}

void SkillUIManager::NotifyUnitRemoved(TechnoClass* unit)
{
	if (!unit)
	{
		return;
	}
	SkillUIManager::Instance.RemoveUnit(unit);
}

void SkillUIManager::EnqueueSkillUiEvent(SkillUiEventType type, TechnoClass* unit,
	HouseClass* oldOwner, HouseClass* newOwner, int oldValue, int newValue)
{
	if (type != SkillUiEventType::SelectionChanged && !unit)
	{
		return;
	}
	const UnitKey key = MakeUnitKey(unit);
	if (SkillUIManager::Instance.RetiredUnits.find(key)
		!= SkillUIManager::Instance.RetiredUnits.end())
	{
		return;
	}
	if (type == SkillUiEventType::UnitLimboChanged)
	{
		for (SkillUiEvent& queued : SkillUIManager::Instance.SkillUiEvents)
		{
			if (queued.Type == type && queued.Key == key)
			{
				queued.NewValue = newValue;
				return;
			}
		}
	}
	SkillUiEvent event{};
	event.Type = type;
	event.Key = key;
	event.UnitId = unit ? unit->UniqueID : 0;
	event.HasOwner = oldOwner != nullptr || newOwner != nullptr;
	event.OldOwnerId = oldOwner ? oldOwner->UniqueID : 0;
	event.NewOwnerId = newOwner ? newOwner->UniqueID : 0;
	event.OldValue = oldValue;
	event.NewValue = newValue;
	SkillUIManager::Instance.SkillUiEvents.push_back(event);
}

void SkillUIManager::NotifyHouseTechChanged(HouseClass* house)
{
	if (!house || house != HouseClass::CurrentPlayer || Unsorted::ScenarioInit > 0)
	{
		return;
	}
	for (const SkillUiEvent& event : SkillUIManager::Instance.SkillUiEvents)
	{
		if (event.Type == SkillUiEventType::HouseTechChanged
			&& event.HouseId == house->UniqueID)
		{
			return;
		}
	}
	SkillUiEvent event{};
	event.Type = SkillUiEventType::HouseTechChanged;
	event.HouseId = house->UniqueID;
	SkillUIManager::Instance.SkillUiEvents.push_back(event);
}

void SkillUIManager::NotifyHouseInventoryChanged(HouseClass* house)
{
	if (!house || house != HouseClass::CurrentPlayer
		|| Unsorted::ScenarioInit > 0
		|| !SkillTypeRegistry::AnyUsesInventoryConditions())
	{
		return;
	}
	for (const SkillUiEvent& event : SkillUIManager::Instance.SkillUiEvents)
	{
		if (event.Type == SkillUiEventType::HouseInventoryChanged
			&& event.HouseId == house->UniqueID)
		{
			return;
		}
	}
	SkillUiEvent event{};
	event.Type = SkillUiEventType::HouseInventoryChanged;
	event.HouseId = house->UniqueID;
	SkillUIManager::Instance.SkillUiEvents.push_back(event);
}

bool SkillUIManager::UnitUsesAttachConditions(TechnoClass* unit) const
{
	if (!unit)
	{
		return false;
	}
	SkillStatus* status = SkillStatus::From(unit);
	if (status)
	{
		for (const auto& [skillId, runtime] : status->GetRuntimes())
		{
			const SkillTypeData* data = runtime.Data ? runtime.Data : SkillTypeRegistry::Get(skillId);
			if (data && data->UsesAttachConditions)
			{
				return true;
			}
		}
		if (CommandSetRegistry::AnyButtonUsesAttachConditions()
			&& !status->GetGrantedCommandSets().empty())
		{
			return true;
		}
	}
	if (CommandSetRegistry::AnyButtonUsesAttachConditions())
	{
		TechnoTypeExt::TypeData* typeData =
			GetTypeData<TechnoTypeExt, TechnoTypeExt::TypeData>(unit->GetTechnoType());
		if (typeData && !typeData->CommandSets.empty())
		{
			return true;
		}
	}
	return false;
}

bool SkillUIManager::UnitUsesVeterancyConditions(TechnoClass* unit) const
{
	SkillStatus* status = SkillStatus::From(unit);
	if (!status)
	{
		return false;
	}
	for (const auto& [skillId, runtime] : status->GetRuntimes())
	{
		const SkillTypeData* data = runtime.Data ? runtime.Data : SkillTypeRegistry::Get(skillId);
		if (data && data->UsesVeterancyConditions)
		{
			return true;
		}
	}
	return false;
}

void SkillUIManager::NotifyUnitAvailabilityChanged(TechnoClass* unit,
	SkillAvailabilityChangeReason reason)
{
	if (!unit || Unsorted::ScenarioInit > 0)
	{
		return;
	}

	SkillUIManager& mgr = SkillUIManager::Instance;
	if (reason == SkillAvailabilityChangeReason::CommandSet)
	{
		mgr.RefreshGlobalForUnit(unit);
		mgr.RefreshLocalForUnit(unit, true);
		return;
	}

	const UnitKey key = MakeUnitKey(unit);
	if (mgr.RetiredUnits.find(key) != mgr.RetiredUnits.end())
	{
		return;
	}

	const bool isSelected = mgr.IsUnitSelected(key);
	const bool isTrackedGlobal = mgr.GlobalCarrierIndex.find(key) != mgr.GlobalCarrierIndex.end();
	if (!unit->IsOwnedByCurrentPlayer && !isSelected && !isTrackedGlobal)
	{
		return;
	}

	if (reason == SkillAvailabilityChangeReason::AttachEffect)
	{
		if (!mgr.UnitUsesAttachConditions(unit))
		{
			return;
		}
	}
	else if (reason == SkillAvailabilityChangeReason::Veterancy)
	{
		if (!mgr.UnitUsesVeterancyConditions(unit))
		{
			return;
		}
	}

	for (SkillUiEvent& queued : mgr.SkillUiEvents)
	{
		if (queued.Type == SkillUiEventType::UnitAvailabilityChanged
			&& queued.Key == key)
		{
			return;
		}
	}

	SkillUiEvent event{};
	event.Type = SkillUiEventType::UnitAvailabilityChanged;
	event.Key = key;
	event.UnitId = unit->UniqueID;
	event.OldValue = static_cast<int>(reason);
	mgr.SkillUiEvents.push_back(std::move(event));
}

void SkillUIManager::FlushSkillUiEvents()
{
	while (!this->SkillUiEvents.empty())
	{
		SkillUiEvent event = std::move(this->SkillUiEvents.front());
		this->SkillUiEvents.pop_front();
		if (event.Type != SkillUiEventType::SelectionChanged
			&& event.Key.IsValid()
			&& this->RetiredUnits.find(event.Key) != this->RetiredUnits.end())
		{
			continue;
		}
		switch (event.Type)
		{
		case SkillUiEventType::SelectionChanged:
			if (!event.HasSelection)
			{
				event.HasSelection = true;
				event.OldSelection.clear();
				for (TechnoClass* oldUnit : ResolveUnitKeys(this->SelectedUnits))
				{
					if (oldUnit)
					{
						event.OldSelection.push_back(oldUnit->UniqueID);
					}
				}
				event.NewSelection.clear();
				for (int i = 0; i < ObjectClass::CurrentObjects->Count; ++i)
				{
					TechnoClass* techno = abstract_cast<TechnoClass*>(
						ObjectClass::CurrentObjects->GetItem(i));
					if (techno && techno->IsAlive && !techno->InLimbo)
					{
						event.NewSelection.push_back(techno->UniqueID);
					}
				}
			}
			this->ApplySelectionFromEngine(&event);
			break;
		case SkillUiEventType::UnitOwnerChanged:
		{
			TechnoClass* eventUnit = FindUnitById(event.UnitId);
			if (!eventUnit)
			{
				break;
			}
			HouseClass* newOwner = FindHouseById(event.NewOwnerId);
			const bool eligible = event.HasOwner
				&& newOwner == HouseClass::CurrentPlayer;
			this->RefreshGlobalForUnit(eventUnit, true, eligible ? 1 : 0);
			if (eligible)
			{
				this->RefreshLocalForUnit(eventUnit);
			}
			else
			{
				this->RemoveLocalUnit(eventUnit);
				this->Invalidate(SkillInvalidateReason::LocalGroups);
			}
		}
			break;
		case SkillUiEventType::UnitLimboChanged:
		{
			TechnoClass* eventUnit = FindUnitById(event.UnitId);
			if (!eventUnit)
			{
				break;
			}
			if (event.NewValue != 0)
			{
				this->RefreshGlobalForUnit(eventUnit, false, 0);
				this->RemoveLocalUnit(eventUnit);
				this->Invalidate(SkillInvalidateReason::LocalGroups);
			}
			else
			{
				this->RefreshGlobalForUnit(eventUnit);
				this->RefreshLocalForUnit(eventUnit);
			}
			if (eventUnit->Owner == HouseClass::CurrentPlayer
				&& SkillTypeRegistry::AnyUsesInventoryConditions())
			{
				this->MarkHouseConditionsDirty();
			}
		}
			break;
		case SkillUiEventType::UnitAvailabilityChanged:
		{
			TechnoClass* eventUnit = FindUnitById(event.UnitId);
			if (!eventUnit)
			{
				break;
			}
			this->RefreshGlobalForUnit(eventUnit);
			this->RefreshLocalForUnit(eventUnit, false);
		}
			break;
		case SkillUiEventType::SkillReport:
		{
			TechnoClass* eventUnit = FindUnitById(event.UnitId);
			if (eventUnit && (event.Structural || ShouldReport(eventUnit, event.SkillId)))
			{
				OnSkillChanged(eventUnit, event.SkillId, event.Structural,
					event.Kind);
			}
		}
			break;
		case SkillUiEventType::HouseTechChanged:
		case SkillUiEventType::HouseInventoryChanged:
		{
			HouseClass* eventHouse = FindHouseById(event.HouseId);
			if (eventHouse && eventHouse != HouseClass::CurrentPlayer)
			{
				break;
			}
			this->MarkHouseConditionsDirty();
		}
			break;
		case SkillUiEventType::ContainerMembersChanged:
		{
			TechnoClass* eventUnit = FindUnitById(event.UnitId);
			if (!eventUnit)
			{
				break;
			}
			this->RefreshLocalForUnit(eventUnit, false);
		}
			break;
		}
	}
	this->RetiredUnits.clear();
}

void SkillUIManager::ApplySelectionFromEngine(const SkillUiEvent* payload)
{
	std::vector<TechnoClass*> currentUnits{};
	if (payload && payload->HasSelection)
	{
		currentUnits.reserve(payload->NewSelection.size());
		for (DWORD unitId : payload->NewSelection)
		{
			if (TechnoClass* unit = FindUnitById(unitId))
			{
				currentUnits.push_back(unit);
			}
		}
	}
	else
	{
		for (int i = 0; i < ObjectClass::CurrentObjects->Count; ++i)
		{
			TechnoClass* techno = abstract_cast<TechnoClass*>(
				ObjectClass::CurrentObjects->GetItem(i));
			if (!techno || !techno->IsAlive || techno->InLimbo)
			{
				continue;
			}
			currentUnits.push_back(techno);
			++SkillPerf::SelectionScanUnits;
		}
	}

	const int selectedNow = static_cast<int>(currentUnits.size());
	std::vector<UnitKey> currentKeys = MakeUnitKeys(currentUnits);
	if (currentKeys == this->SelectedUnits
		&& selectedNow == this->LastSelectedCount)
	{
		return;
	}

	TechnoClass* firstNow = currentUnits.empty() ? nullptr : currentUnits.front();
	this->LastSelectedCount = selectedNow;
	std::unordered_set<DWORD> nextIds{};
	nextIds.reserve(currentKeys.size());
	for (const UnitKey& key : currentKeys)
	{
		if (key.UniqueID != 0)
		{
			nextIds.insert(key.UniqueID);
		}
	}

	const std::vector<TechnoClass*> oldResolved = ResolveUnitKeys(this->SelectedUnits);
	bool onlyDeadRemoved = !this->SelectedUnits.empty() && !currentUnits.empty();
	for (TechnoClass* oldUnit : oldResolved)
	{
		if (oldUnit && nextIds.find(oldUnit->UniqueID) == nextIds.end()
			&& oldUnit->IsAlive && !oldUnit->InLimbo)
		{
			onlyDeadRemoved = false;
			break;
		}
	}
	if (onlyDeadRemoved)
	{
		for (TechnoClass* newUnit : currentUnits)
		{
			if (newUnit && !this->IsUnitSelected(newUnit->UniqueID))
			{
				onlyDeadRemoved = false;
				break;
			}
		}
	}

	std::vector<TechnoClass*> previousSelected{};
	if (payload && payload->HasSelection)
	{
		previousSelected.reserve(payload->OldSelection.size());
		for (DWORD unitId : payload->OldSelection)
		{
			if (TechnoClass* unit = FindUnitById(unitId))
			{
				previousSelected.push_back(unit);
			}
		}
	}
	else
	{
		previousSelected = oldResolved;
	}
	this->SelectedUnits = std::move(currentKeys);
	this->SelectedUnitIds = std::move(nextIds);
	const bool pruneDeadOnly = onlyDeadRemoved && firstNow;
	if (!pruneDeadOnly)
	{
		this->ActiveOverrides.clear();
		if (this->Targeting || this->PlacementMode)
		{
			this->CancelTargeting();
		}
	}
	this->ApplyLocalSelectionDelta(previousSelected, currentUnits);
}

void SkillUIManager::Update()
{
	InvalidateFrameResolvedClick();
#ifdef _DEBUG
	++SkillPerf::UIRenderTicks;
#endif
	this->FlushSkillUiEvents();
	const bool fullGlobalRefresh = !this->IsGlobalIndexReady();
	if (fullGlobalRefresh)
	{
		this->EnsureGlobalCarrierIndex();
	}
	const bool globalRefresh = fullGlobalRefresh || !this->DirtyGlobalGroups.empty();

	if (this->IsTargeting() && this->TargetingPool.empty())
	{
		this->CancelTargeting();
	}
	ProcessTargetingInput();
	if (this->PlacementMode)
	{
		const SkillTypeData* skill = SkillTypeRegistry::Get(this->PlacementSkill);
		MouseCursorType cursor = SkillCursorInRange(skill);
		bool haveCell = false;
		CellStruct cell{};
		if (WWMouseClass::Instance)
		{
			if (CellClass* targetCell =
				MapClass::Instance->TryGetCellAt(ResolveClickCellFromMouse()))
			{
				cell = targetCell->MapCoords;
				haveCell = true;
			}
		}
		TechnoClass* representative = !this->TargetingPool.empty()
			? this->TargetingPool.front().Resolve() : this->ActivePanelFocus();
		SkillStatus* status = SkillStatus::From(representative);
		if (!haveCell)
		{
			cursor = SkillCursorNoCast(skill);
		}
		else if (status && skill
			&& !status->IsInRangeForSkill(skill, cell, skill->Range, skill->MinRange))
		{
			cursor = SkillCursorOutOfRange(skill);
		}

		if (haveCell && skill && status
			&& !status->PollDesignators(this->PlacementSkill, cell))
		{
			cursor = SkillCursorNoCast(skill);
		}
		if (MouseClass* mouse = MouseClass::Instance)
		{
			mouse->UpdateCursor(cursor, false);
		}
	}
	else if (this->Targeting && MouseClass::Instance)
	{
		const SkillTypeData* skill = SkillTypeRegistry::Get(this->TargetingSkill);
		MouseCursorType cursor = SkillCursorInRange(skill);
		const ResolvedClick& click = GetFrameResolvedClick();
		CellStruct hoverCell = ResolveClickCellFromMouse();
		if (skill && !skill->GlobalRange && skill->Range > 0
			&& skill->Type != SkillType::Self)
		{
			CellStruct targetCell = hoverCell;
			bool haveCell = MapClass::Instance->TryGetCellAt(targetCell) != nullptr;
			ObjectClass* hoverObject = nullptr;
			if (haveCell && (this->TargetingKind == 2 || this->TargetingKind == 3))
			{
				hoverObject = click.Object;
				if (!hoverObject)
				{
					if (CellClass* pCell = MapClass::Instance->GetCellAt(targetCell))
					{
						hoverObject = pCell->GetContent();
					}
				}
				if (hoverObject)
				{
					targetCell = CellClass::Coord2Cell(hoverObject->GetCoords());
				}
			}

			TechnoClass* caster = !this->TargetingPool.empty()
				? this->TargetingPool.front().Resolve() : this->ActivePanelFocus();
			SkillStatus* casterStatus = SkillStatus::From(caster);

			if (TechnoClass* hoverTechno = abstract_cast<TechnoClass*>(hoverObject))
			{
				hoverTechno->IsMouseHovering = true;
			}

			bool invalidTarget = false;
			if (this->TargetingKind == 2)
			{
				invalidTarget = !hoverObject || !casterStatus
					|| !casterStatus->IsValidTarget(this->TargetingSkill, hoverObject);
			}
			else if (this->TargetingKind == 3 && hoverObject)
			{
				TechnoClass* hoverTechno = abstract_cast<TechnoClass*>(hoverObject);
				if (!hoverTechno && skill && skill->AllowGround)
				{
					invalidTarget = false;
				}
				else
				{
					invalidTarget = !casterStatus
						|| !casterStatus->IsValidTarget(this->TargetingSkill, hoverObject);
				}
			}

			if (invalidTarget
				|| (haveCell && casterStatus && casterStatus->IsTooCloseForSkill(skill, targetCell, skill->MinRange)))
			{
				cursor = SkillCursorNoCast(skill);
			}
			else if (haveCell && casterStatus && !casterStatus->IsInRangeForSkill(skill, targetCell, skill->Range, skill->MinRange))
			{
				cursor = SkillCursorOutOfRange(skill);
			}
		}
		TechnoClass* representative = !this->TargetingPool.empty()
			? this->TargetingPool.front().Resolve() : this->ActivePanelFocus();
		SkillStatus* status = SkillStatus::From(representative);
		if (skill && status)
		{
			if (!status->PollDesignators(this->TargetingSkill, hoverCell))
			{
				cursor = SkillCursorNoCast(skill);
			}
		}
		MouseClass::Instance->UpdateCursor(cursor, false);
	}
	static bool focusWasDown = false;
	const bool focusDown = (GetAsyncKeyState(this->FocusKey) & 0x8000) != 0;
	if (IsGameplayKeyboardAllowed() && focusDown && !focusWasDown)
	{
		this->Invalidate(SkillInvalidateReason::DisplayCycle);
	}
	focusWasDown = focusDown;

	const bool localApply =
		(this->InvalidateMask & static_cast<uint8_t>(SkillInvalidateBit::Local)) != 0;
	const bool displayCycle =
		(this->InvalidateMask & static_cast<uint8_t>(SkillInvalidateBit::Display)) != 0;
	this->InvalidateMask &= static_cast<uint8_t>(
		~static_cast<uint8_t>(SkillInvalidateBit::Local)
		& ~static_cast<uint8_t>(SkillInvalidateBit::Display));
	if (!localApply && !globalRefresh && !displayCycle)
	{
		this->RefreshDirtyButtons();
		this->UpdateUnitAnchoredPanels();
		return;
	}
	if (displayCycle)
	{
		this->CycleDisplayedGroup();
	}

	this->ApplyGroups(fullGlobalRefresh);
	this->RefreshDirtyButtons();
	this->RefreshActivePanelLayouts();
	this->UpdateUnitAnchoredPanels();
	OriginalSidebar::Rebuild();
	this->MarkSidebarLayoutClean();
	this->RefreshHoverButton();
}

const std::list<SkillPanel>& SkillUIManager::GetPanels() const
{
	return this->Panels;
}

SkillPanel* SkillUIManager::FindPanel(const std::string& group)
{
	for (SkillPanel& panel : this->Panels)
	{
		if (panel.Group == group)
		{
			return &panel;
		}
	}
	return nullptr;
}

void SkillUIManager::OnButtonClick(SkillButton* button)
{

	if (!button || !button->Button)
	{
		return;
	}
	std::vector<TechnoClass*> buttonUnits = this->ButtonUnits(button);
	const bool castButton = button->Button->Action == CommandAction::CastSkill;
	if (castButton)
	{
		buttonUnits.erase(
			std::remove_if(buttonUnits.begin(), buttonUnits.end(),
				[](TechnoClass* unit) { return !IsPanelUnit(unit); }),
			buttonUnits.end());
	}
	if (castButton && buttonUnits.empty())
	{
		return;
	}

	if (this->Targeting)
	{
		this->CancelTargeting();
	}

	switch (button->Button->Action)
	{
	case CommandAction::OpenSet:
		this->OpenSet(button->Button->CommandSet, this->ButtonScope(button));
		return;

	case CommandAction::Back:
		this->Back();
		return;

	case CommandAction::Cancel:
	{
		const std::vector<TechnoClass*> scope = this->ButtonScope(button);
		this->Cancel(&scope);
	}
		return;

	case CommandAction::EjectPassenger:
	{
		TechnoClass* container = button->ContainerKey.Resolve();
		TechnoClass* member = button->MemberKey.Resolve();
		if (container && member
			&& container->IsAlive && !container->InLimbo
			&& container->IsOwnedByCurrentPlayer)
		{
			SkillCommandEvent::RaiseEjectContainerMember(
				container, member, button->MemberIsOccupant);
		}
	}
		return;

	case CommandAction::CastSkill:
		break;

	default:
		return;
	}

	if (button->Button->SkillId == 0)
	{
		return;
	}

	const SkillTypeData* skill = SkillTypeRegistry::Get(button->Button->SkillId);
	if (skill && IsProductionSkill(skill))
	{
		const std::vector<TechnoClass*>& prodUnits = buttonUnits;
		std::vector<SkillStatus*> statuses{};
		for (TechnoClass* unit : prodUnits)
		{
			if (!unit)
			{
				continue;
			}
			TechnoExt::ExtData* ext = TechnoExt::ExtMap.Find(unit);
			SkillStatus* status = ext ? ext->GetScript<SkillStatus>() : nullptr;
			if (status && status->HasSkill(button->Button->SkillId))
			{
				statuses.push_back(status);
			}
		}
		if (statuses.empty())
		{
			return;
		}

		// Left click on a held production resumes every held caster.
		std::vector<TechnoClass*> resumedCasters{};
		for (SkillStatus* status : statuses)
		{
			if (status->IsProductionHeld(button->Button->SkillId))
			{

				resumedCasters.push_back(status->pTechno);
			}
		}
		if (!resumedCasters.empty())
		{
			SkillCommandEvent::EnqueueBatch(resumedCasters, button->Button->SkillId,
				SkillCommandEvent::Command::ProductionResume);
			return;
		}

// Ready has priority: placement never adds a new order.
		for (SkillStatus* status : statuses)
		{
			if (status->GetProductionReadyCount(button->Button->SkillId) <= 0
				|| status->HasPendingCast())
			{
				continue;
			}
			const uint64_t nextSkill = status->TakeReadyNextSkill(button->Button->SkillId);
			if (skill->ProductionMode == SkillProductionMode::Building)
			{
				SkillCommandEvent::Raise(status->pTechno, button->Button->SkillId,
					SkillCommandEvent::Command::ProductionReadySelect);
				const std::vector<TechnoClass*> scope = this->ButtonScope(button);
				this->BeginPlacement(button->Button->SkillId, nullptr, &scope);
				return;
			}
			if (nextSkill)
			{
				const SkillTypeData* next = SkillTypeRegistry::Get(nextSkill);
				if (next)
				{
					std::vector<TechnoClass*> readyOwners{};
					for (SkillStatus* candidate : statuses)
					{
						if (candidate && candidate->pTechno
							&& candidate->GetProductionReadyCount(button->Button->SkillId) > 0
							&& !candidate->HasPendingCast())
						{
							readyOwners.push_back(candidate->pTechno);
						}
					}
					if (!readyOwners.empty())
					{
						SkillCommandEvent::EnqueueBatch(readyOwners, button->Button->SkillId,
							SkillCommandEvent::Command::ProductionReadySelect);
					}
					this->BeginTargeting(nextSkill, next->AllowGround ? 3 : 2, true,
						&prodUnits);
					return;
				}
			}
			SkillCommandEvent::Raise(status->pTechno, button->Button->SkillId,
				SkillCommandEvent::Command::ProductionReadySelect);
			this->BeginPlacement(button->Button->SkillId);
			return;
		}

		const bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
		const int orderCount = shiftHeld ? 5 : 1;
		if (skill->SelectCaster == SkillSelectCaster::Nearest)
		{
			SkillStatus* leastBusy = nullptr;
			int leastTime = INT_MAX;
			for (SkillStatus* status : statuses)
			{
				if (!status || !status->pTechno
					|| !status->CanCast(button->Button->SkillId)
					|| status->HasPausedProduction(skill->QueueName))
				{
					continue;
				}
				const int remaining = status->GetProductionQueueRemainingTime(
					skill->QueueName);
				if (!leastBusy || remaining < leastTime)
				{
					leastBusy = status;
					leastTime = remaining;
				}
			}
			if (leastBusy)
			{
				for (int i = 0; i < orderCount; ++i)
				{
					SkillCommandEvent::Raise(leastBusy->pTechno,
						button->Button->SkillId,
						SkillCommandEvent::Command::ProductionAdd);
				}
			}
		}
		else
		{
			std::vector<TechnoClass*> addCasters{};
			for (SkillStatus* status : statuses)
			{
				if (status && status->CanCast(button->Button->SkillId)
					&& !status->HasPausedProduction(skill->QueueName))
				{
					addCasters.push_back(status->pTechno);
				}
			}
			for (int i = 0; i < orderCount; ++i)
			{
				SkillCommandEvent::EnqueueBatch(addCasters, button->Button->SkillId,
					SkillCommandEvent::Command::ProductionAdd);
			}
		}
		return;
	}
	if (skill && skill->Type != SkillType::Self)
	{
		this->BeginTargeting(button->Button->SkillId,
			skill->AllowGround ? 3 : 2, false, &buttonUnits);
		return;
	}

	const std::vector<TechnoClass*>& castUnits = buttonUnits;
	std::vector<TechnoClass*> selfCasters{};
	for (TechnoClass* unit : castUnits)
	{
		if (!unit)
		{
			continue;
		}

		SkillStatus* status = SkillStatus::From(unit);
		const bool eligible = skill && skill->Queueable
			? (status && status->CanEnqueueCast(skill))
			: IsEligibleCaster(status, button->Button->SkillId);
		if (!eligible)
		{
			continue;
		}

		selfCasters.push_back(unit);
	}
	const bool queueable = skill && skill->Queueable;
	if (queueable && skill->SelectCaster == SkillSelectCaster::Nearest && selfCasters.size() > 1)
	{
		TechnoClass* chosen = ChooseQueuedCaster(skill, selfCasters,
			CellClass::Coord2Cell(selfCasters.front()->GetCoords()));
		selfCasters.clear();
		if (chosen)
		{
			selfCasters.push_back(chosen);
		}
	}
	SkillCastEvent::EnqueueBatch(selfCasters, button->Button->SkillId,
		SkillCastEvent::TargetKind::Self, CellStruct{}, nullptr, queueable);
}

void SkillUIManager::OnButtonRightClick(SkillButton* button)
{

	if (!button || !button->Button || button->Button->Action != CommandAction::CastSkill)
	{
		return;
	}
	const std::vector<TechnoClass*> buttonUnits = this->ButtonUnits(button);
	if (buttonUnits.empty())
	{
		return;
	}
	std::vector<TechnoClass*> ownerUnits{};
	ownerUnits.reserve(buttonUnits.size());
	for (TechnoClass* unit : buttonUnits)
	{
		if (IsPanelUnit(unit))
		{
			ownerUnits.push_back(unit);
		}
	}
	if (ownerUnits.empty())
	{
		return;
	}
	const SkillTypeData* skill = SkillTypeRegistry::Get(button->Button->SkillId);
	if (skill && IsProductionSkill(skill))
	{
		std::vector<SkillStatus*> statuses{};
		auto collect = [&](TechnoClass* unit)
		{
			if (!unit)
			{
				return;
			}
			SkillStatus* status = SkillStatus::From(unit);
			if (status && status->HasSkill(button->Button->SkillId))
			{
				statuses.push_back(status);
			}
		};

		for (TechnoClass* unit : ownerUnits)
		{
			collect(unit);
		}

		if (statuses.empty())
		{
			return;
		}

		bool hasActive = false;
		bool hasExecuting = false;
		bool hasHold = false;
		bool hasReady = false;
		int holdCount = 0;
		for (SkillStatus* status : statuses)
		{
			const bool activeFlag = status->IsProductionActive(button->Button->SkillId);

			if (status->IsProductionHeld(button->Button->SkillId))
			{
				hasHold = true;
				++holdCount;
			}
			if (status->GetProductionReadyCount(button->Button->SkillId) > 0)
			{
				hasReady = true;
			}
			if (activeFlag || status->IsProductionNoFunds(button->Button->SkillId))
			{
				hasActive = true;
				hasExecuting = true;
			}
		}


		if (hasExecuting)
		{
			std::vector<TechnoClass*> suspendCasters{};
			for (SkillStatus* status : statuses)
			{
				if (status->IsProductionActive(button->Button->SkillId)
					|| status->IsProductionNoFunds(button->Button->SkillId))
				{
					suspendCasters.push_back(status->pTechno);
				}
			}
			SkillCommandEvent::EnqueueBatch(suspendCasters, button->Button->SkillId,
				SkillCommandEvent::Command::ProductionSuspend);

			return;
		}

		if (hasActive && !hasHold)
		{

			return;
		}
		for (SkillStatus* status : statuses)
		{
			if (status->GetProductionOrderCount(button->Button->SkillId) > 0)
			{

				SkillCommandEvent::Raise(status->pTechno, button->Button->SkillId,
					SkillCommandEvent::Command::ProductionCancelQueue);
				return;
			}
		}
		if (hasHold)
		{
			for (SkillStatus* status : statuses)
			{
				if (status->IsProductionHeld(button->Button->SkillId))
				{

					SkillCommandEvent::Raise(status->pTechno, button->Button->SkillId,
						SkillCommandEvent::Command::ProductionCancelOrder);
					return;
				}
			}
		}
		if (hasReady)
		{
			for (SkillStatus* status : statuses)
			{
				if (status->GetProductionReadyCount(button->Button->SkillId) > 0)
				{

					SkillCommandEvent::Raise(status->pTechno, button->Button->SkillId,
						SkillCommandEvent::Command::ProductionCancelReady);
					return;
				}
			}
		}

		return;
	}

	if (!skill || !skill->AutoCast)
	{
		return;
	}

	std::vector<SkillStatus*> statuses{};
	std::vector<TechnoClass*> autoCasters{};
	bool anyEnabled = false;
	auto collect = [&](TechnoClass* unit)
	{
		if (!unit)
		{
			return;
		}

		if (SkillStatus* status = SkillStatus::From(unit))
		{
			if (status->HasSkill(button->Button->SkillId))
			{
				statuses.push_back(status);
				autoCasters.push_back(status->pTechno);
				anyEnabled = anyEnabled || status->IsAutoCastEnabled(button->Button->SkillId);
			}
		}
	};

	for (TechnoClass* unit : ownerUnits)
	{
		collect(unit);
	}

	if (statuses.empty())
	{
		return;
	}

	const bool desired = !anyEnabled;
	SkillCommandEvent::EnqueueBatch(autoCasters, button->Button->SkillId,
		SkillCommandEvent::Command::AutoCastToggle, CellStruct{}, desired);
}
void SkillUIManager::OpenSet(const std::string& id,
	const std::vector<TechnoClass*>& scope)
{
	CommandSetData* next = CommandSetRegistry::GetOrRegister(id);
	if (!next || next->IsGlobal)
	{
		return;
	}
	const bool alreadyOpen = std::any_of(
		this->ActiveOverrides.begin(), this->ActiveOverrides.end(),
		[&](const SkillSetOverride& entry) { return entry.Id == id; });
	if (!alreadyOpen)
	{
		this->ActiveOverrides.push_back({ id, MakeUnitKeys(scope) });
	}

	std::vector<TechnoClass*> units = this->PanelUnitsForScope(scope);
	const std::set<std::string> groups{ NormalizeGroupId(next->Group) };
	this->RebuildGroupsForUnits(units, false, &groups);
	this->Invalidate(SkillInvalidateReason::LocalGroups);
}

void SkillUIManager::Cancel(const std::vector<TechnoClass*>* scope)
{
	this->CancelPendingForUnits(scope);
	std::set<std::string> groups{};
	for (const SkillSetOverride& entry : this->ActiveOverrides)
	{
		if (CommandSetData* set = CommandSetRegistry::GetOrRegister(entry.Id))
		{
			groups.insert(NormalizeGroupId(set->Group));
		}
	}
	this->ActiveOverrides.clear();
	if (!groups.empty())
	{
		std::vector<TechnoClass*> scopeUnits = scope
			? *scope : ResolveUnitKeys(this->SelectedUnits);
		std::vector<TechnoClass*> units = this->PanelUnitsForScope(scopeUnits);
		this->RebuildGroupsForUnits(units, false, &groups);
		this->Invalidate(SkillInvalidateReason::LocalGroups);
	}
}

void SkillUIManager::RequestPlayerTargeting(uint64_t skillId, uint8_t targetKind,
	const std::vector<TechnoClass*>& casters)
{
	if (!skillId || casters.empty())
	{
		return;
	}
	if (!casters.front() || !casters.front()->IsOwnedByCurrentPlayer)
	{
		return;
	}
	SkillUIManager::Instance.BeginTargeting(skillId, targetKind, false, &casters);
}

void SkillUIManager::BeginTargeting(uint64_t skillId, uint8_t targetKind, bool singleCaster,
	const std::vector<TechnoClass*>* casters)
{
	const SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!data || data->Type == SkillType::Self)
	{
		return;
	}

	if (data->HasBuildingEffect() || data->HasOwnerTransfer())
	{
		targetKind = 2;
	}

	this->TargetingPool.clear();
	std::vector<TechnoClass*> candidates{};
	if (casters)
	{
		candidates = *casters;
	}
	else
	{
		candidates = ResolveUnitKeys(this->SelectedUnits);
	}
	for (TechnoClass* unit : candidates)
	{
		if (!unit)
		{
			continue;
		}
		SkillStatus* unitStatus = SkillStatus::From(unit);
		if (IsEligibleCaster(unitStatus, skillId))
		{
			this->TargetingPool.push_back(UnitKey(unit));
		}
	}
	if (this->TargetingPool.empty())
	{
		this->CancelTargeting();
		return;
	}

	this->TargetingSingle = singleCaster;
	this->Targeting = true;
	this->TargetingRepeat = false;
	this->TargetingSkill = skillId;
	this->RepeatRemaining = 0;
	if (!data->SpawnType.empty())
	{
		for (TechnoClass* unit : ResolveUnitKeys(this->TargetingPool))
		{
			SkillStatus* unitStatus = SkillStatus::From(unit);
			if (unitStatus)
			{
				this->RepeatRemaining += unitStatus->GetReadyNextCount(skillId);
			}
		}
	}
	this->TargetingKind = targetKind;
	this->TargetingWaitRelease = true;
	this->SuppressNextClick = false;
	this->SuppressNextRightRelease = false;
	this->TargetClickObject = TargetClass();
	this->TargetClickCellValid = false;
	if (MouseClass* mouse = MouseClass::Instance)
	{
		mouse->UpdateCursor(MouseCursorType::Attack, false);
	}
}

void SkillUIManager::BeginPlacement(uint64_t skillId, TechnoClass* exclude,
	const std::vector<TechnoClass*>* casters)
{
	const SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!data || !IsProductionSkill(data)
		|| data->ProductionMode != SkillProductionMode::Building)
	{
		return;
	}
	const std::vector<TechnoClass*> previousPool = ResolveUnitKeys(this->TargetingPool);
	const bool previousPoolMatches = exclude && this->TargetingSkill == skillId
		&& !previousPool.empty();
	this->TargetingPool.clear();
	std::vector<TechnoClass*> candidates{};
	if (casters && !casters->empty())
	{
		candidates = *casters;
	}
	else if (previousPoolMatches)
	{
		candidates = previousPool;
	}
	else
	{
		candidates = ResolveUnitKeys(this->SelectedUnits);
	}
	for (TechnoClass* unit : candidates)
	{
		if (!unit)
		{
			continue;
		}
		SkillStatus* unitStatus = SkillStatus::From(unit);
		if (IsEligibleCaster(unitStatus, skillId, true))
		{
			this->TargetingPool.push_back(UnitKey(unit));
		}
	}
	if (this->TargetingPool.empty())
	{
		this->CancelTargeting();
		return;
	}

	this->TargetingSingle = true;

	if (this->TargetingPool.size() > 1)
	{
		CellStruct anchor{};
		if (TechnoClass* focus = this->ActivePanelFocus())
		{
			anchor = CellClass::Coord2Cell(focus->GetCoords());
		}
		if (WWMouseClass* mouse = WWMouseClass::Instance)
		{
			if (CellClass* cell = MapClass::Instance->TryGetCellAt(ResolveClickCellFromMouse()))
			{
				anchor = cell->MapCoords;
			}
		}
		TechnoClass* chosen = ChooseCasterFromPool(data, this->TargetingPool, anchor, exclude, true);
		if (!chosen)
		{
			return;
		}
		this->TargetingPool.clear();
		this->TargetingPool.push_back(UnitKey(chosen));
	}

	this->Targeting = false;
	this->TargetingSkill = skillId;
	this->TargetingKind = 3;
	this->TargetingWaitRelease = true;
	this->SuppressNextClick = false;
	this->SuppressNextRightRelease = false;
	this->TargetClickObject = TargetClass();
	this->TargetClickCellValid = false;

	this->PlacementMode = true;
	this->PlacementSkill = skillId;
	if (MouseClass* mouse = MouseClass::Instance)
	{
		mouse->UpdateCursor(MouseCursorType::Attack, false);
	}
}

void SkillUIManager::EndPlacement()
{
	this->PlacementMode = false;
	this->PlacementSkill = 0;
	this->EndTargeting();
}

void SkillUIManager::CancelTargeting()
{
	this->ResetTargetingState();
}

void SkillUIManager::EndTargeting()
{

	this->ResetTargetingState();
}

bool SkillUIManager::IsTargeting() const
{
	return this->Targeting || this->PlacementMode;
}

void SkillUIManager::RecordResolvedTargetingClick(const CellStruct& cell, ObjectClass* object)
{
	if (!this->IsTargeting() || this->TargetingWaitRelease || this->IsMouseOver())
	{
		return;
	}
	this->TargetClickCell = cell;
	this->TargetClickObject = object ? TargetClass(object) : TargetClass();
	this->TargetClickCellValid = true;
}

void SkillUIManager::CancelActiveTargetingFromRightClick()
{
	if (this->PlacementMode)
	{
		this->EndPlacement();
	}
	else if (this->Targeting)
	{
		this->CancelTargeting();
	}
}

bool SkillUIManager::ConsumeSuppressClick()
{
	const bool value = this->SuppressNextClick;
	this->SuppressNextClick = false;
	return value;
}

bool SkillUIManager::ConsumeSuppressRightRelease()
{
	const bool value = this->SuppressNextRightRelease;
	this->SuppressNextRightRelease = false;
	return value;
}

void SkillUIManager::ProcessTargetingInput()
{
	if (!this->Targeting && !this->PlacementMode)
	{
		return;
	}

	static bool leftWasDown = false;
	if (!IsGameplayMouseAllowed())
	{
		this->TargetClickCellValid = false;
		this->TargetClickObject = TargetClass();
		leftWasDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
		if (leftWasDown)
		{
			this->TargetingWaitRelease = true;
		}
		return;
	}

	if (this->PlacementMode)
	{
		if (IsGameplayKeyboardAllowed()
			&& (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0)
		{
			this->EndPlacement();
			return;
		}

		if (this->IsMouseOver())
		{
			leftWasDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
			return;
		}

		const bool lmbDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
		if (this->TargetingWaitRelease)
		{
			if (!lmbDown)
			{
				this->TargetingWaitRelease = false;
			}
			leftWasDown = lmbDown;
			return;
		}

		const bool clickTriggered = (lmbDown && !leftWasDown) || this->TargetClickCellValid;
		if (clickTriggered)
		{
			leftWasDown = lmbDown;
			CellStruct cell{};
			bool haveCell = false;
			if (this->TargetClickCellValid)
			{
				cell = this->TargetClickCell;
				this->TargetClickCellValid = false;
				this->TargetClickObject = TargetClass();
				haveCell = true;
			}
			else if (WWMouseClass::Instance)
			{
				const ResolvedClick& click = GetFrameResolvedClick();
				if (click.FromEngine)
				{
					if (CellClass* targetCell = MapClass::Instance->TryGetCellAt(ResolveClickCellFromMouse()))
					{
						cell = targetCell->MapCoords;
						haveCell = true;
					}
				}
			}
			if (haveCell)
			{
				const SkillTypeData* placementSkill =
					SkillTypeRegistry::Get(this->PlacementSkill);
				bool accepted = placementSkill != nullptr;
				if (accepted)
				{
					const std::string& buildingType =
						ResolveProductionBuildingType(placementSkill);
					BuildingTypeClass* type = buildingType.empty()
						? nullptr : BuildingTypeClass::Find(buildingType.c_str());
					if (!type)
					{
						accepted = false;
					}
					else
					{
						const CellStruct anchor =
							PlacementManager::GetBuildingAnchor(type, cell);
						FoundationPreview preview{};
						accepted = PlacementManager::PreviewFoundation(
							type, CellClass::Cell2Coord(anchor), nullptr, preview,
							placementSkill->Cast.SpawnOnTerrains);
						if (accepted
							&& (!preview.TerrainOrOverlayCells.empty()
								|| (!placementSkill->Cast.KillOccupying
									&& !preview.BuildingCells.empty())))
						{
							accepted = false;
						}
						if (accepted)
						{
							for (const CellStruct& footprintCell : preview.Cells)
							{
								if (!SkillStatus::IsLandAllowed(placementSkill, footprintCell))
								{
									accepted = false;
									break;
								}
							}
						}
					}
				}
				if (!accepted)
				{
					this->SuppressNextClick = true;
					return;
				}
				std::vector<TechnoClass*> casters = ResolveUnitKeys(this->TargetingPool);
				FilterCasterUnits(placementSkill, casters, cell);
				if (casters.empty())
				{
					this->SuppressNextClick = true;
					return;
				}
				SkillCommandEvent::EnqueueBatch(casters,
					this->PlacementSkill, SkillCommandEvent::Command::PlaceProduction, cell);
				for (TechnoClass* placedCaster : casters)
				{
					this->ReserveClientCaster(placedCaster, this->PlacementSkill);
				}
				const bool shiftHeld =
					(GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
				bool anyRemainingReady = false;
				if (shiftHeld || placementSkill->Repeat)
				{
					for (const UnitKey& poolKey : this->TargetingPool)
					{
						if (SkillStatus* poolStatus = SkillStatus::From(poolKey.Resolve()))
						{
							if (IsEligibleCaster(poolStatus, this->PlacementSkill, true))
							{
								anyRemainingReady = true;
								break;
							}
						}
					}
				}
				if ((!shiftHeld && !placementSkill->Repeat) || !anyRemainingReady)
				{
					this->EndPlacement();
				}
				else
				{
					this->TargetingWaitRelease = true;
				}
				return;
			}
			return;
		}
		leftWasDown = lmbDown;
		return;
	}

	if (this->IsMouseOver())
	{
		leftWasDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
		return;
	}

	if (IsGameplayKeyboardAllowed()
		&& (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0)
	{
		this->CancelTargeting();
		return;
	}

	const bool leftDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
	if (this->TargetingWaitRelease)
	{
		if (!leftDown)
		{
			this->TargetingWaitRelease = false;
		}
		leftWasDown = leftDown;
		return;
	}

	const bool clickTriggered = (leftDown && !leftWasDown) || this->TargetClickCellValid;
	if (clickTriggered)
	{
		leftWasDown = leftDown;
		CellStruct cell{};
		ObjectClass* clickedObject = nullptr;
		bool haveCell = false;
		if (this->TargetClickCellValid)
		{
			cell = this->TargetClickCell;
			clickedObject = this->TargetClickObject.As_Object();
			this->TargetClickCellValid = false;
			this->TargetClickObject = TargetClass();
			haveCell = MapClass::Instance->TryGetCellAt(cell) != nullptr;
		}
		else if (WWMouseClass::Instance)
		{
			const ResolvedClick& click = GetFrameResolvedClick();
			if (click.FromEngine)
			{
				clickedObject = click.Object;
				if (CellClass* targetCell = MapClass::Instance->TryGetCellAt(ResolveClickCellFromMouse()))
				{
					cell = targetCell->MapCoords;
					haveCell = true;
				}
			}
		}
		if (!haveCell)
		{
			return;
		}

		const SkillTypeData* data = SkillTypeRegistry::Get(this->TargetingSkill);
		TechnoClass* selfCaster = nullptr;
		uint8_t kind = this->TargetingKind;
		CellClass* pCell = MapClass::Instance->GetCellAt(cell);
		TargetClass target{};
		if (kind == 2 || kind == 3)
		{
			ObjectClass* object = clickedObject
				? clickedObject
				: (pCell ? pCell->GetContent() : nullptr);
			TechnoClass* objectTechno = abstract_cast<TechnoClass*>(object);
			if (object && !objectTechno)
			{
				// Trees and other non-Techno cell content are valid ground
				// targets when the skill allows ground placement.
				if (data && data->AllowGround)
				{
					kind = 1;
					target = TargetClass(object);
				}
				else
				{
					return;
				}
			}
			else if (object)
			{
				bool clickedCaster = false;
				for (TechnoClass* unit : ResolveUnitKeys(this->TargetingPool))
				{
					if (unit == objectTechno)
					{
						clickedCaster = true;
						break;
					}
				}
				if (!clickedCaster)
				{
					for (TechnoClass* unit : ResolveUnitKeys(this->SelectedUnits))
					{
						if (unit == objectTechno)
						{
							clickedCaster = true;
							break;
						}
					}
				}
				if (clickedCaster && data && !data->HasBuildingEffect())
				{
					if (!data->UseOnSelf)
					{
						this->TargetingWaitRelease = true;
						this->SuppressNextClick = true;
						return;
					}
					selfCaster = objectTechno;
					kind = 2;
					target = TargetClass(objectTechno);
					cell = CellClass::Coord2Cell(objectTechno->GetCoords());
					pCell = MapClass::Instance->TryGetCellAt(cell);
				}
				else
				{
					TechnoClass* caster = !this->TargetingPool.empty()
						? this->TargetingPool.front().Resolve() : this->ActivePanelFocus();
					SkillStatus* casterStatus = SkillStatus::From(caster);
					if (!casterStatus || !casterStatus->IsValidTarget(this->TargetingSkill, object))
					{
						return;
					}

					kind = 2;
					target = TargetClass(object);
					cell = CellClass::Coord2Cell(object->GetCoords());
					pCell = MapClass::Instance->TryGetCellAt(cell);
				}
			}
			else if (kind == 3)
			{
				kind = 1;
				target = TargetClass(cell);
			}
			else
			{
				return;
			}
		}
		else
		{
			kind = 1;
			target = TargetClass(cell);
		}

		std::vector<TechnoClass*> casters{};

		const bool queueable = data && data->Queueable;
		if (this->TargetingSingle)
		{
			TechnoClass* chosen = queueable
				? ChooseQueuedCaster(data, this->TargetingPool, cell)
				: ChooseCasterFromPool(data, this->TargetingPool, cell, nullptr);
			if (!chosen)
			{
				if (!queueable && RetargetPendingCasters(data, this->TargetingPool, kind, cell, target))
				{
					this->TargetingWaitRelease = true;
					this->SuppressNextClick = true;
					return;
				}
				this->TargetingWaitRelease = true;
				this->SuppressNextClick = true;
				return;
			}
			casters.push_back(chosen);
		}
		else
		{
			casters = ResolveUnitKeys(this->TargetingPool);
			if (kind != 0 && data)
			{
				if (queueable && data->SelectCaster == SkillSelectCaster::Nearest)
				{
					TechnoClass* chosen = ChooseQueuedCaster(data, casters, cell);
					casters.clear();
					if (chosen)
					{
						casters.push_back(chosen);
					}
				}
				else
				{
					FilterCasterUnits(data, casters, cell);
				}
			}
		}

		if (casters.empty())
		{
			if (!queueable && RetargetPendingCasters(data, this->TargetingPool, kind, cell, target))
			{
				this->TargetingWaitRelease = true;
				this->SuppressNextClick = true;
				return;
			}
			this->TargetingWaitRelease = true;
			this->SuppressNextClick = true;
			return;
		}
		bool anyUsableCaster = false;
		for (TechnoClass* unit : casters)
		{
			SkillStatus* status = SkillStatus::From(unit);
			if (!status)
			{
				continue;
			}
			if (!data || data->Range <= 0 || status->IsInRangeForSkill(data, cell, data->Range, data->MinRange)
				|| abstract_cast<FootClass*>(unit))
			{
				anyUsableCaster = true;
				break;
			}
		}
		if (!anyUsableCaster)
		{
			this->TargetingWaitRelease = true;
			this->SuppressNextClick = true;
			return;
		}

		if (data)
		{
			bool spawnTargetValid = false;
			for (TechnoClass* unit : casters)
			{
				SkillStatus* status = SkillStatus::From(unit);
				if (status && status->CanSpawnAt(data, cell, true))
				{
					spawnTargetValid = true;
					break;
				}
			}
			if (!spawnTargetValid)
			{
				this->TargetingWaitRelease = true;
				this->SuppressNextClick = true;
				return;
			}
		}
		bool raised = false;
		std::vector<TechnoClass*> commonCasters{};
		AbstractClass* commonTarget = target.As_Object()
			? static_cast<AbstractClass*>(target.As_Object())
			: (kind == 2
				? static_cast<AbstractClass*>(pCell ? pCell->GetContent() : nullptr)
				: static_cast<AbstractClass*>(pCell));
		for (TechnoClass* unit : casters)
		{
			TechnoExt::ExtData* ext = TechnoExt::ExtMap.Find(unit);
			SkillStatus* status = ext ? ext->GetScript<SkillStatus>() : nullptr;
			const bool eligible = queueable && data
				? (status && status->CanEnqueueCast(data))
				: IsEligibleCaster(status, this->TargetingSkill);
			if (!eligible)
			{
				continue;
			}

			if (selfCaster && unit == selfCaster)
			{
				SkillCastEvent::EnqueueBatch({ unit }, this->TargetingSkill,
					SkillCastEvent::TargetKind::Self,
					CellClass::Coord2Cell(unit->GetCoords()), unit, queueable);
				raised = true;
				continue;
			}
			commonCasters.push_back(unit);
		}
		raised = SkillCastEvent::EnqueueBatch(commonCasters, this->TargetingSkill,
			static_cast<SkillCastEvent::TargetKind>(kind), cell, commonTarget, queueable) || raised;

		if (!raised)
		{
			if (!queueable && RetargetPendingCasters(data, this->TargetingPool, kind, cell, target))
			{
				this->TargetingWaitRelease = true;
				this->SuppressNextClick = true;
				return;
			}
			this->TargetingWaitRelease = true;
			this->SuppressNextClick = true;
			return;
		}
		if (!queueable)
		{
			if (selfCaster)
			{
				this->ReserveClientCaster(selfCaster, this->TargetingSkill);
			}
			for (TechnoClass* reservedCaster : commonCasters)
			{
				this->ReserveClientCaster(reservedCaster, this->TargetingSkill);
			}
		}
		const bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
		const bool fireOnce = data && data->FireOnce;
		const bool repeatMode = !fireOnce && (shiftHeld || (data && data->Repeat));
		this->TargetingRepeat = repeatMode;
		if (fireOnce || !repeatMode)
		{
			// Valid click is final: ignore Shift/Repeat and close targeting.
			// Next, if present, is started by the cast chain independently.
			this->EndTargeting();
		}
		else
		{
			this->TargetingWaitRelease = true;
			if (MouseClass* mouse = MouseClass::Instance)
			{
				mouse->UpdateCursor(MouseCursorType::Attack, false);
			}
		}
	}

	leftWasDown = leftDown;
}

void SkillUIManager::Back()
{
	if (this->ActiveOverrides.empty())
	{
		for (auto& [groupId, group] : this->Groups)
		{
			(void)groupId;
			if (!group.Global)
			{
				group.Dirty = true;
			}
		}
		this->Invalidate(SkillInvalidateReason::LocalGroups);
		return;
	}

	const SkillSetOverride entry = this->ActiveOverrides.back();
	this->ActiveOverrides.pop_back();
	CommandSetData* set = CommandSetRegistry::GetOrRegister(entry.Id);
	if (!set || set->IsGlobal)
	{
		this->Invalidate(SkillInvalidateReason::LocalGroups);
		return;
	}
	std::vector<TechnoClass*> scope{};
	if (!this->ActiveOverrides.empty())
	{
		scope = ResolveUnitKeys(this->ActiveOverrides.back().Units);
	}
	else
	{
		scope = ResolveUnitKeys(this->SelectedUnits);
	}
	std::vector<TechnoClass*> units = this->PanelUnitsForScope(scope);
	const std::set<std::string> groups{ NormalizeGroupId(set->Group) };
	this->RebuildGroupsForUnits(units, false, &groups);
	this->Invalidate(SkillInvalidateReason::LocalGroups);
}

bool SkillUIManager::ScrollPanelAt(const Point2D& point, int direction)
{
	for (SkillPanel& panel : this->Panels)
	{
		if (!panel.Bar || panel.Bar->SidebarSurface || panel.Bar->UiHidden)
		{
			continue;
		}
		SkillGroupData* group = SkillGroupRegistry::Find(panel.Group);
		CommandSetData* collector = panel.Set && (panel.Set->Collector || panel.Set->ShowPassengers)
			? panel.Set : nullptr;
		const int scrollMode = collector && collector->ScrollMode != 0
			? collector->ScrollMode : (group ? group->ScrollMode : 0);
		if (scrollMode == 0)
		{
			continue;
		}
		if (point.X < panel.Bar->X || point.X >= panel.Bar->X + panel.Bar->Width
			|| point.Y < panel.Bar->Y || point.Y >= panel.Bar->Y + panel.Bar->Height)
		{
			continue;
		}

		const int step = std::max(1, collector ? collector->ScrollStep
			: (group ? group->ScrollStep : 1));
		if (scrollMode == 1)
		{
			panel.VisibleStartRow = std::max(0, panel.VisibleStartRow + direction * step);
		}
		else
		{
			panel.VisibleStartColumn = std::max(0,
				panel.VisibleStartColumn + direction * step);
		}
		LayoutPanel(panel, panel.LayoutX, panel.LayoutY, 0);
		return true;
	}
	return false;
}

bool SkillUIManager::IsMouseOver() const
{
	WWMouseClass* mouse = WWMouseClass::Instance;
	if (!mouse)
	{
		return false;
	}

	Point2D point{};
	if (!mouse->GetCoords(&point))
	{
		return false;
	}

	for (uint64_t activeId : this->ActivePanels)
	{
		SkillPanel* active = this->FindPanelById(activeId);
		if (!active)
		{
			continue;
		}
		const SkillPanel& panel = *active;
		if (panel.Bar && !panel.Bar->UiHidden
			&& point.X >= panel.Bar->X
			&& point.X < panel.Bar->X + panel.Bar->Width
			&& point.Y >= panel.Bar->Y
			&& point.Y < panel.Bar->Y + panel.Bar->Height)
		{
			return true;
		}
	}

	return false;
}

namespace
{
	void DrawFoundationBlockers(BuildingTypeClass* type, CellStruct origin,
		HouseClass* owner, TacticalClass* tactical, DSurface* surface, int previewZ,
		FoundationTerrainMode terrainMode)
	{
		(void)owner;
		if (!type || !tactical || !surface)
		{
			return;
		}

		FoundationPreview preview{};
		if (!PlacementManager::PreviewFoundation(
			type, CellClass::Cell2Coord(origin), nullptr, preview, terrainMode))
		{
			return;
		}

		const ColorStruct red{ 255, 0, 0 };
		const ColorStruct green{ 0, 255, 0 };
		const int cornerX[4] = { -128, 128, 128, -128 };
		const int cornerY[4] = { -128, -128, 128, 128 };

		for (const CellStruct& cell : preview.Cells)
		{
			CellClass* pCell = MapClass::Instance->TryGetCellAt(cell);
			if (!pCell)
			{
				continue;
			}
			const bool blocked = preview.BlockedCells.find(pCell) != preview.BlockedCells.end();
			ColorStruct color = blocked ? red : green;
			const CoordStruct base = CellClass::Cell2Coord(cell);

			Point2D pts[4];
			for (int k = 0; k < 4; ++k)
			{
				const CoordStruct corner{
					base.X + cornerX[k],
					base.Y + cornerY[k],
					previewZ };
				pts[k] = tactical->CoordsToClient(corner);
			}

			int minY = pts[0].Y;
			int maxY = pts[0].Y;
			for (int k = 1; k < 4; ++k)
			{
				minY = std::min(minY, pts[k].Y);
				maxY = std::max(maxY, pts[k].Y);
			}

			for (int y = minY; y <= maxY; ++y)
			{
				int minCrossX = INT_MAX;
				int maxCrossX = INT_MIN;
				for (int k = 0; k < 4; ++k)
				{
					const int n = (k + 1) % 4;
					if ((pts[k].Y <= y && pts[n].Y > y)
						|| (pts[n].Y <= y && pts[k].Y > y))
					{
						const double t = static_cast<double>(y - pts[k].Y)
							/ static_cast<double>(pts[n].Y - pts[k].Y);
						const int crossX = static_cast<int>(
							pts[k].X + t * (pts[n].X - pts[k].X));
						minCrossX = std::min(minCrossX, crossX);
						maxCrossX = std::max(maxCrossX, crossX);
					}
				}
				if (minCrossX <= maxCrossX)
				{
					RectangleStruct row{
						minCrossX, y,
						std::max(1, maxCrossX - minCrossX), 1 };
					surface->FillRectTrans(&row, &color, 128);
				}
			}
		}
	}
}

namespace
{
	ResolvedClick g_FrameResolvedClick{};
	bool g_FrameResolvedClickValid = false;
}

static void InvalidateFrameResolvedClick()
{
	g_FrameResolvedClickValid = false;
}

static ResolvedClick ResolveClickFromMouse(TacticalClass* tactical, const Point2D& mouse)
{
	ResolvedClick result{};
	result.MousePoint = mouse;
	const RectangleStruct& view = DSurface::ViewBounds.get();
	Point2D src{ mouse.X - view.X, mouse.Y - view.Y };
	BYTE a5 = 0;
	BYTE a6 = 0;
	if (DisplayClass::Instance
		&& DisplayClass::Instance->ProcessClickCoords(
			&src, &result.Cell, &result.Location, &result.Object, &a5, &a6))
	{
		result.Valid = true;
		result.FromEngine = true;
		return result;
	}

	result.Location = tactical->ClientToCoords(mouse);
	result.Cell = CellClass::Coord2Cell(result.Location);
	result.Valid = true;
	return result;
}

static const ResolvedClick& GetFrameResolvedClick()
{
	WWMouseClass* mouse = WWMouseClass::Instance;
	TacticalClass* tactical = TacticalClass::Instance;
	if (!mouse || !tactical)
	{
		g_FrameResolvedClick = {};
		g_FrameResolvedClickValid = false;
		return g_FrameResolvedClick;
	}
	Point2D mousePoint{};
	if (!mouse->GetCoords(&mousePoint))
	{
		g_FrameResolvedClick = {};
		g_FrameResolvedClickValid = false;
		return g_FrameResolvedClick;
	}
	if (!g_FrameResolvedClickValid
		|| g_FrameResolvedClick.MousePoint.X != mousePoint.X
		|| g_FrameResolvedClick.MousePoint.Y != mousePoint.Y)
	{
		g_FrameResolvedClick = ResolveClickFromMouse(tactical, mousePoint);
		g_FrameResolvedClickValid = true;
	}
	return g_FrameResolvedClick;
}

static CellStruct ResolveClickCellFromMouse()
{
	const ResolvedClick& click = GetFrameResolvedClick();
	if (!click.Valid)
	{
		return CellStruct{};
	}
	if (click.FromEngine && MapClass::Instance->TryGetCellAt(click.Cell))
	{
		return click.Cell;
	}
	const CellStruct zoneCell = DisplayClass::Display_ZoneCell.get()
		+ DisplayClass::Display_ZoneOffset.get();
	if (MapClass::Instance->TryGetCellAt(zoneCell))
	{
		return zoneCell;
	}
	return click.Cell;
}

void SkillUIManager::DrawPlacementPreview()
{	if (!this->PlacementMode && !this->Targeting)
	{
		return;
	}

	const uint64_t skillId = this->PlacementMode
		? this->PlacementSkill : this->TargetingSkill;
	const SkillTypeData* data = SkillTypeRegistry::Get(skillId);
	if (!data)
	{
		return;
	}
	TechnoClass* placementCaster = nullptr;
	for (const UnitKey& key : this->TargetingPool)
	{
		if (TechnoClass* unit = key.Resolve())
		{
			placementCaster = unit;
			break;
		}
	}
	if (!placementCaster)
	{
		placementCaster = this->ActivePanelFocus();
	}
	BuildingTypeClass* placementBuilding =
		ResolveSkillPlacementBuildingType(data, placementCaster);
	const SkillStageData* previewBuildingStage =
		ResolveSkillPreviewBuildingStage(data);
	TechnoTypeClass* previewType =
		ResolveSkillPreviewTechnoType(data, placementCaster);
	const SkillStageData* previewStage = nullptr;
	if (!previewBuildingStage)
	{
		if (!data->Cast.PreviewSHP.empty() || !data->Cast.PreviewShards.empty())
		{
			previewStage = &data->Cast;
		}
		else if (!data->Channel.PreviewSHP.empty() || !data->Channel.PreviewShards.empty())
		{
			previewStage = &data->Channel;
		}
		else if (!data->Windup.PreviewSHP.empty() || !data->Windup.PreviewShards.empty())
		{
			previewStage = &data->Windup;
		}
	}
	const FoundationTerrainMode previewTerrainMode = ResolveSkillPreviewTerrainMode(data);
	if (!previewType && !previewStage)
	{
		return;
	}
	if (!this->PlacementMode && data->SpawnType.empty() && !previewStage
		&& !previewType)
	{
		return;
	}
	BuildingTypeClass* type = placementBuilding
		? placementBuilding
		: (previewType && previewType->WhatAmI() == AbstractType::BuildingType
			? static_cast<BuildingTypeClass*>(previewType) : nullptr);
	bool customDrawn = false;
	if (previewStage)
	{
		SHPStruct* previewImage = GetSkillPreviewImage(previewStage);
		if (!previewImage)
		{
			return;
		}
		TacticalClass* tactical = TacticalClass::Instance;
		HouseClass* owner = HouseClass::CurrentPlayer;
		if (!tactical || !owner)
		{
			return;
		}
		const CellStruct cell = ResolveClickCellFromMouse();
		CellClass* pCell = MapClass::Instance->TryGetCellAt(cell);
		if (!pCell)
		{
			return;
		}

		const CellStruct placementOrigin = type
			? PlacementManager::GetBuildingAnchor(type, cell) : cell;
		const bool shardMode = !previewStage->PreviewShards.empty();
		const SkillPreviewOrigin originMode = previewStage->PreviewOrigin;
		const int facings = std::clamp(previewStage->PreviewFacings, 1, 128);
		const int animRate = std::max(1, previewStage->AnimRate);
		const int frames = std::max(1, static_cast<int>(previewImage->Frames));
		const int low = std::clamp(previewStage->PreviewLow, 0, frames - 1);
		const int high = std::clamp(previewStage->PreviewHigh, low, frames - 1);
		const int maxAnimLength = std::max(1, (frames - low) / facings);
		const int animLength = std::clamp(previewStage->PreviewAnimLength,
			1, maxAnimLength);

		CoordStruct mouseWorld = CellClass::Cell2Coord(cell,
			pCell->GetCellCoords().Z);
		CoordStruct originWorld = CellClass::Cell2Coord(placementOrigin,
			pCell->GetCellCoords().Z);
		bool hasDirection = false;
		if (originMode != SkillPreviewOrigin::Cursor)
		{
			TechnoClass* representative = nullptr;
			for (const UnitKey& key : this->TargetingPool)
			{
				if (TechnoClass* unit = key.Resolve())
				{
					representative = unit;
					break;
				}
			}
			if (!representative)
			{
				representative = this->ActivePanelFocus();
			}
			if (!representative || !representative->IsAlive
				|| representative->InLimbo)
			{
				return;
			}
			SkillStatus* status = SkillStatus::From(representative);
			if (originMode == SkillPreviewOrigin::Record)
			{
				if (!status || !status->GetRecordedPointCoords(originWorld))
				{
					originWorld = representative->GetCoords();
				}
			}
			else
			{
				originWorld = representative->GetCoords();
			}
			hasDirection = true;
		}

		if (type)
		{
			DrawFoundationBlockers(type, placementOrigin, owner, tactical,
				DSurface::Temp, pCell->GetCellCoords().Z,
				previewTerrainMode);
		}

		static const SHPStruct* animImage = nullptr;
		static int animFrame = 0;
		static int animTimer = 0;
		static int lastAnimLogicFrame = -1;
		const int currentLogicFrame = static_cast<int>(Unsorted::CurrentFrame.get());
		if (animImage != previewImage)
		{
			animImage = previewImage;
			animFrame = 0;
			animTimer = 0;
			lastAnimLogicFrame = currentLogicFrame;
		}
		const bool directional = hasDirection && facings > 1;
		const int animCount = directional ? animLength : (high - low + 1);
		if (currentLogicFrame != lastAnimLogicFrame)
		{
			const int delta = currentLogicFrame > lastAnimLogicFrame
				? (currentLogicFrame - lastAnimLogicFrame) : 1;
			lastAnimLogicFrame = currentLogicFrame;
			animTimer += delta;
			if (animTimer >= animRate)
			{
				const int steps = animTimer / animRate;
				animTimer %= animRate;
				animFrame = (animFrame + steps) % std::max(1, animCount);
			}
		}
		const int animStep = animFrame % std::max(1, animCount);

		int facing = 0;
		if (directional)
		{
			// Ares unit/custom facing convention:
			// highest = Int2Highest(Facings); offset = 1 << (highest - 3)
			// facing = TranslateFixedPoint(16, highest, Raw, offset)
			// For power-of-two counts this is round(Raw * Facings / 65536) + Facings/8.
			const DirStruct dir = Point2Dir(originWorld, mouseWorld);
			const long long scaled = static_cast<long long>(dir.Raw) * facings;
			const int directionIndex = static_cast<int>((scaled + 32768) / 65536) % facings;
			const int facingOffset = facings / 8;
			facing = (directionIndex + facingOffset) % facings;
		}
		int frame = low + animStep;
		if (directional)
		{
			frame = low + facing * animLength + animStep;
		}
		frame = std::clamp(frame, 0, frames - 1);

		ConvertClass* palette = previewStage->PreviewPalette.empty()
			? nullptr : GetPanelPalette(previewStage->PreviewPalette);
		if (!palette)
		{
			DynamicVectorClass<ColorScheme*>* palettes = previewType
				? previewType->Palette : nullptr;
			const int colorIndex = owner->ColorSchemeIndex;
			ColorScheme* scheme = palettes
				? palettes->Items[colorIndex] : ColorScheme::Array->Items[colorIndex];
			palette = scheme ? scheme->LightConvert : nullptr;
		}
		if (!palette)
		{
			return;
		}

		const BlitterFlags flags = PreviewBlitterFlags(previewStage->PreviewSHPOpacity);
		RectangleStruct rect = DSurface::Temp->GetRect();
		rect.Height -= 32;

		auto drawAt = [&](const CoordStruct& world)
		{
			Point2D point = tactical->CoordsToClient(world);
			point.Y -= 15;
			DSurface::Temp->DrawSHP(palette, previewImage, frame, &point, &rect, flags,
				0, 0, ZGradient::Ground, 1000, 0, nullptr, 0, 0, 0);
		};

		std::vector<CoordStruct> centers{};
		if (originMode == SkillPreviewOrigin::Cursor || !shardMode)
		{
			centers.push_back(originWorld);
		}
		else
		{
			const long long dx = static_cast<long long>(mouseWorld.X) - originWorld.X;
			const long long dy = static_cast<long long>(mouseWorld.Y) - originWorld.Y;
			const double distance = std::sqrt(static_cast<double>(dx * dx + dy * dy));
			const int step = std::max(1, previewStage->PreviewShardSpacing);
			int count = 1;
			if (distance > 0.0)
			{
				count = static_cast<int>(std::floor(
					distance / static_cast<double>(step))) + 1;
			}
			count = std::clamp(count, 1, 128);
			for (int i = 0; i < count; ++i)
			{
				const double t = distance > 0.0
					? std::min(1.0, (static_cast<double>(i * step)) / distance) : 0.0;
				CoordStruct center = originWorld;
				center.X += static_cast<int>(static_cast<double>(dx) * t);
				center.Y += static_cast<int>(static_cast<double>(dy) * t);
				centers.push_back(center);
			}
		}

		if (centers.empty())
		{
			return;
		}
		std::sort(centers.begin(), centers.end(),
			[](const CoordStruct& a, const CoordStruct& b) { return a.Y < b.Y; });
		for (const CoordStruct& center : centers)
		{
			drawAt(center);
		}
		customDrawn = true;
	}
	if (!type)
	{
		if (customDrawn)
		{
			return;
		}
		TechnoTypeClass* spawnType = previewType;
		if (!spawnType)
		{
			return;
		}
		SHPStruct* image = spawnType->GetImage();
		TacticalClass* tactical = TacticalClass::Instance;
		HouseClass* owner = HouseClass::CurrentPlayer;
		if (!tactical || !owner)
		{
			return;
		}
		const CellStruct cell = ResolveClickCellFromMouse();
		CellClass* pCell = MapClass::Instance->TryGetCellAt(cell);
		if (!pCell)
		{
			return;
		}
		int frame = 0;
		const BlitterFlags flags = PreviewBlitterFlags(
			data ? data->Cast.PreviewSHPOpacity : 75);
		RectangleStruct rect = DSurface::Temp->GetRect();
		rect.Height -= 32;
		Point2D point = tactical->CoordsToClient(
			CellClass::Cell2Coord(cell, pCell->GetCellCoords().Z));
		point.Y -= 15;
		const int colorIndex = owner->ColorSchemeIndex;
		ConvertClass* palette = nullptr;
		DynamicVectorClass<ColorScheme*>* palettes = spawnType->Palette;
		ColorScheme* scheme = palettes
			? palettes->Items[colorIndex] : ColorScheme::Array->Items[colorIndex];
		palette = scheme ? scheme->LightConvert : nullptr;
		if (!palette)
		{
			return;
		}
		DSurface::Temp->DrawSHP(palette, image, frame, &point, &rect, flags,
			0, 0, ZGradient::Ground, 1000, 0, nullptr, 0, 0, 0);
		return;
	}	if (!type)
	{
		return;
	}

	TacticalClass* tactical = TacticalClass::Instance;
	HouseClass* owner = HouseClass::CurrentPlayer;
	if (!tactical || !owner)
	{
		return;
	}

	const CellStruct cell = ResolveClickCellFromMouse();
	CellClass* pCell = MapClass::Instance->TryGetCellAt(cell);
	if (!pCell)
	{
		return;
	}

		if (customDrawn)
		{
			return;
		}
		const CellStruct origin = PlacementManager::GetBuildingAnchor(type, cell);
		DrawFoundationBlockers(type, origin, owner, tactical,
			DSurface::Temp, pCell->GetCellCoords().Z,
			previewTerrainMode);

SHPStruct* image = GetSkillBuildupImage(type);
	int frame = 0;
	if (image)
	{
		frame = std::max(0, static_cast<int>(image->Frames / 2) - 1);
	}
	else
	{
		image = type->GetImage();
	}
	if (!image)
	{
		return;
	}

	const int buildingOpacity = previewBuildingStage
		? previewBuildingStage->PreviewBuildingOpacity
		: (data ? data->Cast.PreviewBuildingOpacity : 75);
	const BlitterFlags flags = PreviewBlitterFlags(buildingOpacity);
	RectangleStruct rect = DSurface::Temp->GetRect();
	rect.Height -= 32;
	Point2D point = tactical->CoordsToClient(
		CellClass::Cell2Coord(origin, pCell->GetCellCoords().Z));
	point.Y -= 15;

	const int colorIndex = owner->ColorSchemeIndex;
	DynamicVectorClass<ColorScheme*>* palettes = type->Palette;
	ColorScheme* scheme = palettes
		? palettes->Items[colorIndex] : ColorScheme::Array->Items[colorIndex];
	ConvertClass* palette = scheme ? scheme->LightConvert : nullptr;
	if (!palette)
	{
		return;
	}
	DSurface::Temp->DrawSHP(palette, image, frame, &point, &rect, flags,
		0, 0, ZGradient::Ground, 1000, 0, nullptr, 0, 0, 0);
}
void SkillUIManager::DrawCastQueueLines()
{
	if (!this->Visible || (!this->Targeting && this->SelectedUnits.empty()))
	{
		return;
	}
	TacticalClass* tactical = TacticalClass::Instance;
	DSurface* surface = DSurface::Composite;
	if (!tactical || !surface)
	{
		return;
	}

	std::vector<TechnoClass*> units = this->Targeting
		? ResolveUnitKeys(this->TargetingPool) : ResolveUnitKeys(this->SelectedUnits);
	if (units.empty())
	{
		return;
	}
	std::vector<TechnoClass*> visited{};
	visited.reserve(units.size());
	const COLORREF color = Drawing::RGB_To_Int(0, 255, 0);

	for (TechnoClass* unit : units)
	{
		if (!unit || std::find(visited.begin(), visited.end(), unit) != visited.end())
		{
			continue;
		}
		visited.push_back(unit);
		SkillStatus* status = SkillStatus::From(unit);
		if (!status || (!status->Pending.Active && status->CastQueue.empty()))
		{
			continue;
		}

		std::vector<CellStruct> points{};
		if (status->Pending.Active && status->Pending.SkillId != 0
			&& status->Pending.Kind != 0)
		{
			const SkillTypeData* pendingSkill = SkillTypeRegistry::Get(status->Pending.SkillId);
			if (pendingSkill && pendingSkill->DrawIndicatorLine)
			{
				points.push_back(status->Pending.Cell);
			}
		}
		for (const SkillStatus::QueuedCast& queued : status->CastQueue)
		{
			if (queued.SkillId == 0 || queued.Kind == 0)
			{
				continue;
			}
			const SkillTypeData* queuedSkill = SkillTypeRegistry::Get(queued.SkillId);
			if (queuedSkill && queuedSkill->DrawIndicatorLine)
			{
				points.push_back(queued.Cell);
			}
		}
		if (points.empty())
		{
			continue;
		}

		const RectangleStruct& clipRect = DSurface::ViewBounds.get();
		CoordStruct start = unit->GetCoords();
		Point2D previous{};
		bool hasPrevious = false;
		auto emit = [&](const CoordStruct& world)
		{
			Point2D screen{};
			if (tactical->CoordsToClient(world, &screen))
			{
				if (hasPrevious)
				{
					Point2D a = previous;
					Point2D b = screen;
					if (ClipOverlayLine(a, b, clipRect))
					{
						surface->DrawLine(&a, &b, color);
					}
				}
				previous = screen;
				hasPrevious = true;
			}
			else
			{
				hasPrevious = false;
			}
		};

		emit(start);
		for (const CellStruct& cell : points)
		{
			emit(CellClass::Cell2Coord(cell));
		}
	}
}

void SkillUIManager::DrawRangeCircles()
{
	if (!this->Visible)
	{
		return;
	}

	const SkillTypeData* skill = nullptr;
	SkillButton* hoveredButton = nullptr;
	if (this->Targeting)
	{
		skill = SkillTypeRegistry::Get(this->TargetingSkill);
	}
	else
	{
		hoveredButton = this->GetCurrentButton();
		if (!hoveredButton || !hoveredButton->Button
			|| hoveredButton->Button->Action != CommandAction::CastSkill)
		{
			return;
		}
		skill = SkillTypeRegistry::Get(hoveredButton->Button->SkillId);
	}

	if (!skill || skill->Type == SkillType::Self || skill->GlobalRange)
	{
		return;
	}
	const bool wantRangeCircle = skill->RangeCircle && skill->Range > 0;
	const bool wantPreviewRange = this->Targeting && skill->PreviewRange > 0;
	if (!wantRangeCircle && !wantPreviewRange)
	{
		return;
	}

	std::vector<TechnoClass*> units{};
	if (wantRangeCircle)
	{
		if (this->Targeting)
		{
			units = ResolveUnitKeys(this->TargetingPool);
		}
		else if (hoveredButton)
		{
			for (TechnoClass* unit : this->ButtonUnits(hoveredButton))
			{
				TechnoExt::ExtData* ext = TechnoExt::ExtMap.Find(unit);
				SkillStatus* unitStatus = ext ? ext->GetScript<SkillStatus>() : nullptr;
				if (unitStatus && unitStatus->HasSkill(hoveredButton->Button->SkillId))
				{
					units.push_back(unit);
				}
			}
		}
	}

	TacticalClass* tactical = TacticalClass::Instance;
	DSurface* surface = DSurface::Composite;
	if (!tactical || !surface)
	{
		return;
	}
	RectangleStruct clipRect = surface->GetRect();
	clipRect.Height -= 34;

	auto drawClippedLine = [&](const Point2D& from, const Point2D& to, COLORREF color)
	{
		Point2D a = from;
		Point2D b = to;
		if (ClipOverlayLine(a, b, clipRect))
		{
			surface->DrawLine(&a, &b, color);
		}
	};

	const int fullSegments = 96;
	auto drawArc = [&](const CoordStruct& center, int radius, double from, double to, COLORREF color)
	{
		const double span = to - from;
		if (radius <= 0 || span <= 0.0)
		{
			return;
		}

		const int segments = std::max(2, static_cast<int>(std::ceil(fullSegments * span / (2.0 * 3.14159265358979323846))));
		Point2D previous{};
		bool hasPrevious = false;
		for (int i = 0; i <= segments; ++i)
		{
			const double angle = from + span * static_cast<double>(i) / segments;
			CoordStruct point = center;
			point.X += static_cast<int>(std::cos(angle) * radius);
			point.Y += static_cast<int>(std::sin(angle) * radius);

			Point2D screen{};
			if (tactical->CoordsToClient(point, &screen))
			{
				if (hasPrevious)
				{
					drawClippedLine(previous, screen, color);
				}
				previous = screen;
				hasPrevious = true;
			}
			else
			{
				hasPrevious = false;
			}
		}
	};

	auto drawCircle = [&](const CoordStruct& center, int radius, COLORREF color)
	{
		const auto& offsets = GetRangeCircleOffsets(radius);
		Point2D previous{};
		bool hasPrevious = false;
		for (const CoordStruct& offset : offsets)
		{
			CoordStruct point = center;
			point.X += offset.X;
			point.Y += offset.Y;
			Point2D screen{};
			if (tactical->CoordsToClient(point, &screen))
			{
				if (hasPrevious)
				{
					drawClippedLine(previous, screen, color);
				}
				previous = screen;
				hasPrevious = true;
			}
			else
			{
				hasPrevious = false;
			}
		}
	};

	const double twoPi = 2.0 * 3.14159265358979323846;
	if (skill->RangeCircle && skill->Range > 0 && !units.empty())
	{
		const int radius = skill->Range * 256;
		const double diameter = static_cast<double>(radius) * 2.0;
		const COLORREF color = Drawing::RGB_To_Int(255, 0, 0);

	std::set<std::pair<int, int>> uniqueCenters{};
	std::vector<CoordStruct> centers{};
	for (TechnoClass* unit : units)
	{
		if (!unit)
		{
			continue;
		}

		CoordStruct center = unit->GetCoords();
		if (skill->UseRecordedPointForRange)
		{
			TechnoExt::ExtData* ext = TechnoExt::ExtMap.Find(unit);
			SkillStatus* status = ext ? ext->GetScript<SkillStatus>() : nullptr;
			if (status)
			{
				status->GetRecordedPointCoords(center);
			}
		}
		if (uniqueCenters.insert({ center.X, center.Y }).second)
		{
			centers.push_back(center);
		}
	}

		if (!skill->RangeCircleCombine)
		{
			for (const CoordStruct& center : centers)
			{
				drawCircle(center, radius, color);
			}
		}
		else
		{
		RangeCircleCache& cache = g_RangeCircleCache;
		bool keyChanged = cache.SkillId != skill->Id || cache.Radius != radius
			|| cache.Centers.size() != centers.size();
		bool centersChanged = keyChanged;
		if (!centersChanged)
		{
			for (size_t i = 0; i < centers.size(); ++i)
			{
				const double dx = static_cast<double>(centers[i].X - cache.Centers[i].X);
				const double dy = static_cast<double>(centers[i].Y - cache.Centers[i].Y);
				if (dx * dx + dy * dy > 4.0)
				{
					centersChanged = true;
					break;
				}
			}
		}

		if (keyChanged || centersChanged || cache.Cooldown <= 0)
		{
			cache.SkillId = skill->Id;
			cache.Radius = radius;
			cache.Centers = centers;
			cache.Cooldown = 10;
			cache.Arcs.clear();

			if (centers.size() == 1)
			{
				cache.Arcs.push_back(RangeCircleArc{ centers.front(), 0.0, twoPi });
			}
			else if (centers.size() > 1)
			{
				std::vector<std::vector<size_t>> neighbors(centers.size());
				if (centers.size() <= 8)
				{
					for (size_t i = 0; i < centers.size(); ++i)
					{
						for (size_t j = 0; j < centers.size(); ++j)
						{
							if (i != j)
							{
								neighbors[i].push_back(j);
							}
						}
					}
				}
				else
				{
					const int bucketSize = std::max(1, static_cast<int>(diameter));
					std::map<std::pair<int, int>, std::vector<size_t>> grid{};
					auto bucketOf = [bucketSize](const CoordStruct& p)
					{
						return std::make_pair(
							static_cast<int>(std::floor(static_cast<double>(p.X) / bucketSize)),
							static_cast<int>(std::floor(static_cast<double>(p.Y) / bucketSize)));
					};
					for (size_t i = 0; i < centers.size(); ++i)
					{
						grid[bucketOf(centers[i])].push_back(i);
					}
					for (size_t i = 0; i < centers.size(); ++i)
					{
						const auto [bx, by] = bucketOf(centers[i]);
						for (int ox = -1; ox <= 1; ++ox)
						{
							for (int oy = -1; oy <= 1; ++oy)
							{
								auto it = grid.find({ bx + ox, by + oy });
								if (it == grid.end())
								{
									continue;
								}
								for (size_t j : it->second)
								{
									if (i != j)
									{
										neighbors[i].push_back(j);
									}
								}
							}
						}
					}
				}

				for (size_t i = 0; i < centers.size(); ++i)
				{
					const CoordStruct center = centers[i];
					std::vector<std::pair<double, double>> covered{};
					for (size_t j : neighbors[i])
					{
						const double dx = static_cast<double>(centers[j].X - center.X);
						const double dy = static_cast<double>(centers[j].Y - center.Y);
						const double distance = std::sqrt(dx * dx + dy * dy);
						if (distance < 1.0 || distance >= diameter)
						{
							continue;
						}

						const double ratio = std::clamp(distance / diameter, -1.0, 1.0);
						const double theta = std::atan2(dy, dx);
						const double alpha = std::acos(ratio);
						double start = theta - alpha;
						double end = theta + alpha;
						while (start < 0.0) { start += twoPi; end += twoPi; }
						while (start >= twoPi) { start -= twoPi; end -= twoPi; }
						if (end <= twoPi)
						{
							covered.emplace_back(start, end);
						}
						else
						{
							covered.emplace_back(start, twoPi);
							covered.emplace_back(0.0, end - twoPi);
						}
					}

					std::sort(covered.begin(), covered.end());
					std::vector<std::pair<double, double>> merged{};
					for (const auto& interval : covered)
					{
						if (merged.empty() || interval.first > merged.back().second)
						{
							merged.push_back(interval);
						}
						else if (interval.second > merged.back().second)
						{
							merged.back().second = interval.second;
						}
					}

					if (merged.size() == 1
						&& merged.front().first <= 1.0e-6
						&& merged.front().second >= twoPi - 1.0e-6)
					{
						continue;
					}

					double cursor = 0.0;
					for (const auto& interval : merged)
					{
						if (interval.first > cursor)
						{
							cache.Arcs.push_back(RangeCircleArc{ center, cursor, interval.first });
						}
						cursor = std::max(cursor, interval.second);
					}
					if (cursor < twoPi)
					{
						cache.Arcs.push_back(RangeCircleArc{ center, cursor, twoPi });
					}
				}
			}
		}
		else if (cache.Cooldown > 0)
		{
			--cache.Cooldown;
		}

		for (const RangeCircleArc& arc : cache.Arcs)
		{
			drawArc(arc.Center, radius, arc.From, arc.To, color);
		}
		}
	}

	if (this->Targeting && skill->PreviewRange > 0)
	{
		const CellStruct cell = ResolveClickCellFromMouse();
		if (MapClass::Instance->TryGetCellAt(cell))
		{
			const CoordStruct center = CellClass::Cell2Coord(cell);
			drawCircle(center, skill->PreviewRange * 256, Drawing::RGB_To_Int(255, 255, 0));
		}
	}
}

void SkillUIManager::CancelPendingForUnits(const std::vector<TechnoClass*>* scope)
{
	std::vector<TechnoClass*> cancelUnits{};
	auto cancel = [&](TechnoClass* unit)
	{
		if (!unit)
		{
			return;
		}
		SkillStatus* status = SkillStatus::From(unit);
		if (status
			&& std::find(cancelUnits.begin(), cancelUnits.end(), unit) == cancelUnits.end())
		{
			cancelUnits.push_back(unit);
		}
	};
	if (scope)
	{
		for (TechnoClass* unit : *scope)
		{
			cancel(unit);
		}
	}
	else
	{
		for (TechnoClass* unit : ResolveUnitKeys(this->TargetingPool))
		{
			cancel(unit);
		}
		for (TechnoClass* unit : ResolveUnitKeys(this->SelectedUnits))
		{
			cancel(unit);
		}
		for (TechnoClass* unit : this->ActivePanelUnits())
		{
			cancel(unit);
		}
	}
	SkillCommandEvent::EnqueueBatch(cancelUnits, 0,
		SkillCommandEvent::Command::CancelPending);
}


void SkillUIManager::OnObjectUnInit(EventSystem* sender, Event e, void* args)
{
	(void)sender;
	(void)e;
	ObjectClass* object = static_cast<ObjectClass*>(args);
	TechnoClass* techno = abstract_cast<TechnoClass*>(object);
	if (techno)
	{
		SkillUIManager::NotifyUnitRemoved(techno);
	}
}

void SkillUIManager::OnLoadGame(EventSystem* sender, Event e, void* args)
{
	(void)sender;
	(void)e;
	LoadGameEventArgs* load = static_cast<LoadGameEventArgs*>(args);
	if (!load)
	{
		return;
	}
	if (load->IsStart())
	{
		SkillUIManager::Instance.InitClear();
	}
	else if (load->IsEnd())
	{
		if (TechnoClass::Array)
		{
			for (int i = 0; i < TechnoClass::Array->Count; ++i)
			{
				TechnoClass* unit = TechnoClass::Array->Items[i];
				if (!unit)
				{
					continue;
				}
				SkillUIManager::IndexLiveUnit(unit);
				if (SkillStatus* status = SkillStatus::From(unit))
				{
					if (status->IsUiRelevantUnit())
					{
						SkillUIManager::RegisterGlobalUnit(unit);
					}
				}
			}
		}
		SkillUIManager::Instance.DirtyGlobalGroups.insert(
			SkillUIManager::GlobalAllGroupsKey);
		SkillUIManager::Instance.Invalidate(SkillInvalidateReason::All);
		SkillUIManager::NotifySelectionChanged();
	}
}

void SkillUIManager::RenderTacticalOverlays()
{
	try
	{
		this->DrawCastQueueLines();
		this->DrawRangeCircles();
		this->DrawPlacementPreview();
	}
	catch (...)
	{
		Debug::Log("[SkillUI] range circle or placement preview draw exception\n");
	}
}

void SkillUIManager::OnGScreenRender(EventSystem* sender, Event e, void* args)
{
	(void)sender;
	(void)e;
	if (args == EventArgsLate)
	{
		return;
	}

	try
	{
#ifdef _DEBUG
		const auto uiStart = std::chrono::steady_clock::now();
#endif
		SkillUIManager::Instance.Update();
#ifdef _DEBUG
		SkillPerf::UIUpdateUs += static_cast<uint64_t>(
			std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - uiStart).count());
#endif
		SkillUIManager::Instance.ProcessHotkeys();
	}
	catch (const std::exception& ex)
	{
		Debug::Log("[SkillUI] update exception: %s\n", ex.what());
		SkillUIManager::Instance.Hide();
	}
	catch (...)
	{
		Debug::Log("[SkillUI] update unknown exception\n");
		SkillUIManager::Instance.Hide();
	}
}

namespace SkillUiBus
{
	void IndexLiveUnit(TechnoClass* unit)
	{
		SkillUIManager::IndexLiveUnit(unit);
	}

	void UnindexLiveUnit(TechnoClass* unit)
	{
		SkillUIManager::UnindexLiveUnit(unit);
	}

	TechnoClass* FindUnitById(DWORD uniqueId)
	{
		return SkillUIManager::FindUnitById(uniqueId);
	}

	void RegisterRelevantUnit(TechnoClass* unit)
	{
		SkillUIManager::RegisterGlobalUnit(unit);
	}

	bool IsUnitObserved(TechnoClass* unit)
	{
		return SkillUIManager::IsUnitReported(unit);
	}

	bool IsSkillObserved(TechnoClass* unit, uint64_t skillId)
	{
		return SkillUIManager::ShouldReport(unit, skillId);
	}

	void ReportSkillChange(TechnoClass* unit, uint64_t skillId,
		SkillUiChangeKind kind, int oldValue, int newValue,
		const char* source, bool structural)
	{
		if (!unit)
		{
			return;
		}
		const bool subscribed = SkillUIManager::ShouldReport(unit, skillId);
		const bool selected = SkillUIManager::Instance.IsUnitSelected(unit);
		if (!subscribed && !selected)
		{
			if (structural)
			{
				SkillUIManager::Instance.RefreshGlobalForUnit(unit);
			}
			return;
		}
		if (structural)
		{
			SkillUIManager::Instance.RefreshGlobalForUnit(unit);
		}
		SkillUIManager::EnqueueReport(
			unit, skillId, oldValue, newValue, structural, source, kind);
	}

	void PublishUnitLimboChanged(TechnoClass* unit, bool wasLimbo, bool isLimbo,
		bool notifySelection)
	{
		SkillUIManager::EnqueueSkillUiEvent(
			SkillUiEventType::UnitLimboChanged, unit,
			nullptr, nullptr, wasLimbo ? 1 : 0, isLimbo ? 1 : 0);
		if (notifySelection)
		{
			SkillUIManager::NotifySelectionChanged();
		}
	}

	void PublishUnitAvailabilityChanged(TechnoClass* unit,
		SkillAvailabilityChangeReason reason)
	{
		SkillUIManager::NotifyUnitAvailabilityChanged(unit, reason);
	}

	void PublishHouseInventoryChanged(HouseClass* house)
	{
		SkillUIManager::NotifyHouseInventoryChanged(house);
	}

	void PublishHouseTechChanged(HouseClass* house)
	{
		SkillUIManager::NotifyHouseTechChanged(house);
	}

	void PublishContainerMembersChanged(TechnoClass* container)
	{
		SkillUIManager::NotifyContainerMembersChanged(container);
	}

	void RequestPlayerTargeting(uint64_t skillId, uint8_t targetKind,
		const std::vector<TechnoClass*>& casters)
	{
		SkillUIManager::RequestPlayerTargeting(skillId, targetKind, casters);
	}
}
