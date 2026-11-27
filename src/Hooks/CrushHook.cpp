#include <Helpers/Macro.h>

#include <FootClass.h>
#include <HouseClass.h>
#include <UnitClass.h>
#include <OverlayTypeClass.h>

#include <Extension.h>

#include <Ext/Common/CommonStatus.h>
#include <Ext/Helper/Crush.h>

/// @file CrushHook.cpp
/// @brief 碾压等级系统：只 hook「判定」，不介入引擎的碾压执行流程。
///
/// 设计原则（与上游约定一致）：
///   - 引擎怎么压（动画、音效、倾斜、减速、Ares 的反碾压伤害）完全不动；
///   - 我们只回答两个问题：
///       1. 这个单位算不算碾压者（HasAbility / 类型 Crusher 标记）
///       2. 这个目标能不能被它压（IsCrushable / overlay 等级）
///
/// 因此这里没有 DEFINE_JUMP，也没有跳进函数中段的改写：
///   - TechnoClass::HasAbility 的失败收尾：问 Crusher 且等级 > 0 时改走成功收尾，
///     于是所有 `Type->Crusher || HasAbility(Crusher)` 的门都自然通过；
///   - ObjectClass::IsCrushable：整函数替换（本来就是谓词），按等级裁决；
///   - 两处 overlay 分支只增加「该 overlay 自己配了 CrushableLevel 就用它」，
///     未配置时逐行还原原版逻辑。

namespace
{
	// HasAbility 的 hook 会回调 GetCrushLevel，而 GetCrushLevel 又可能回调 HasAbility，防重入
	bool InCrusherAbilityCheck = false;
}

#pragma region 碾压者身份
// 失败收尾 0x70D148（8 字节：pop edi; pop esi; xor al,al; pop ebx; ret 4）
// 成功收尾 0x70D140（pop edi; pop esi; mov al,1; pop ebx; ret 4）
DEFINE_HOOK(0x70D148, TechnoClass_HasAbility_CrushLevel, 0x8)
{
	enum { ReturnTrue = 0x70D140 };

	GET(TechnoClass*, pThis, ESI);
	GET_STACK(Ability, ability, 0x10);

	if (ability == Ability::Crusher && !InCrusherAbilityCheck)
	{
		InCrusherAbilityCheck = true;
		int level = Crush::GetCrushLevel(pThis);
		InCrusherAbilityCheck = false;

		if (level > 0)
			return ReturnTrue;
	}

	return 0; // 执行原 epilogue
}
#pragma endregion

#pragma region overlay 等级
// 压 overlay（墙/沙袋）：overlay 自己配了 CrushableLevel 就以它为准，否则逐行还原原版
DEFINE_HOOK(0x73B013, UnitClass_PerCellProcess_CrushOverlay, 0x6)
{
	enum { CanCrush = 0x73B036, CannotCrush = 0x73B074 };

	GET(OverlayTypeClass*, pOverlay, ESI);
	GET(UnitClass*, pThis, EBP);

	int overlayLevel = Crush::GetOverlayCrushableLevel(pOverlay);
	if (overlayLevel >= 0)
		return Crush::GetCrushLevel(pThis) > overlayLevel ? CanCrush : CannotCrush;

	// 原版：可压的 overlay
	if (pOverlay->Crushable)
		return CanCrush;

	// 原版：墙只有 CrusherAll 能压
	if (pOverlay->Wall && pThis->Type->MovementZone == MovementZone::CrusherAll)
		return CanCrush;

	return CannotCrush;
}

// 进格判定：overlay 等级优先，否则原版（可压 overlay + Crusher；墙 + CrusherAll）
DEFINE_HOOK(0x73F42E, UnitClass_IsCellOccupied_CrushOverlay, 0x6)
{
	enum { CanCrush = 0x73F46E, CannotCrush = 0x73F483 };

	GET(UnitClass*, pThis, EBX);
	GET(OverlayTypeClass*, pOverlayType, ESI);

	int crushLevel = Crush::GetCrushLevel(pThis);
	int overlayLevel = Crush::GetOverlayCrushableLevel(pOverlayType);

	if (overlayLevel >= 0)
		return crushLevel > overlayLevel ? CanCrush : CannotCrush;

	// 原版：可压的 overlay，且自己是碾压者（HasAbility 已按等级放行）
	if (pOverlayType->Crushable && crushLevel > 0)
		return CanCrush;

	// 原版：墙只有 CrusherAll 能进
	if (pOverlayType->Wall && pThis->Type->MovementZone == MovementZone::CrusherAll)
		return CanCrush;

	return CannotCrush;
}
#pragma endregion

#pragma region IsCrushable
// 整函数替换：原版只比布尔，这里按等级裁决（唯一的「目标能不能压」决策点）
DEFINE_HOOK(0x5F6CD0, ObjectClass_IsCrushable_CrushLevel, 0x6)
{
	enum { SkipGameCode = 0x5F6D90 };

	GET(ObjectClass*, pThis, ECX);
	GET_STACK(FootClass*, pCrusher, 0x4);

	bool result = false;

	if (pThis && pCrusher && pThis != pCrusher)
	{
		if (TechnoClass* pTechno = abstract_cast<TechnoClass*, true>(pThis))
		{
			// 友军不可压、铁幕不可压（与原版一致）
			if (!pCrusher->Owner->IsAlliedWith(pTechno) && !pTechno->IsIronCurtained())
				result = Crush::GetCrushLevel(pCrusher) > Crush::GetCrushableLevel(pTechno);
		}
		else
		{
			// 非 Techno 对象（overlay/地形）：原版只看 [ObjectType]Crushable；
			// overlay 自己配了 CrushableLevel 时以它为准。
			bool crushable = pThis->GetType()->Crushable;
			if (pThis->WhatAmI() == AbstractType::Overlay)
			{
				OverlayTypeClass* pOverlay = static_cast<OverlayTypeClass*>(pThis->GetType());
				int overlayLevel = Crush::GetOverlayCrushableLevel(pOverlay);
				if (overlayLevel >= 0)
					crushable = Crush::GetCrushLevel(pCrusher) > overlayLevel;
			}
			result = crushable;
		}
	}

	R->AL(result);
	return SkipGameCode;
}
#pragma endregion
