#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <span>
#include <string_view>

enum class PendingCastPhase : uint8_t
{
	None = 0,
	RangeApproach,
	EngineApproach,
	RangeMove,
	Retreating,
	Aiming,
	Windup,
	Channel,
	Cast
};

struct SkillReadyTicketBase
{
	uint64_t OwnerProductionId = 0;
	uint64_t BoundNextSkillId = 0;
	bool Consumed = false;

	bool HasPendingOwner() const noexcept
	{
		return this->OwnerProductionId != 0;
	}

	bool IsConsumed() const noexcept
	{
		return this->Consumed;
	}

	void BindOwner(uint64_t productionSkillId) noexcept
	{
		this->OwnerProductionId = productionSkillId;
		this->BoundNextSkillId = 0;
		this->Consumed = false;
	}

	bool TryConsumeOnce(uint64_t nextSkillId, bool hasFallbackReadyOwner,
		uint64_t& outOwnerProductionId) noexcept
	{
		outOwnerProductionId = 0;
		if (this->Consumed)
		{
			return false;
		}
		if (this->OwnerProductionId == 0 && !hasFallbackReadyOwner)
		{
			return false;
		}
		this->Consumed = true;
		this->BoundNextSkillId = nextSkillId;
		outOwnerProductionId = this->OwnerProductionId;
		this->OwnerProductionId = 0;
		return true;
	}

	void Reset() noexcept
	{
		this->OwnerProductionId = 0;
		this->BoundNextSkillId = 0;
		this->Consumed = false;
	}
};

namespace SkillLogic
{
	struct ChannelRuleSpec
	{
		int Cooldown = 0;
		int MaxCharges = 0;
		int ChargeTime = 0;
		bool IsProduction = false;
	};

	struct ChannelStateView
	{
		int Cooldown = 0;
		int ChargeCount = 0;
		int RechargeTimer = 0;
	};

	struct ChannelTickOutcome
	{
		bool CooldownExpired = false;
		bool ChargeGained = false;
		int OldCharges = 0;
		int NewCharges = 0;
		bool HadActiveWork = false;
	};

	struct ClockSummary
	{
		int BlockingCooldown = 0;
		int RechargeRemain = 0;
		int RechargeDuration = 0;
	};

	inline constexpr int ClampInt(int value, int minValue, int maxValue) noexcept
	{
		return value < minValue ? minValue : (value > maxValue ? maxValue : value);
	}

	inline constexpr bool IsChannelReady(
		const ChannelRuleSpec& spec, int cooldown, int chargeCount) noexcept
	{
		return cooldown <= 0 && !(spec.MaxCharges > 0 && chargeCount <= 0);
	}

	inline constexpr bool ChannelHasTimerWork(
		const ChannelRuleSpec& spec, int cooldown, int chargeCount, int rechargeTimer) noexcept
	{
		if (cooldown > 0 || rechargeTimer > 0)
		{
			return true;
		}
		return spec.MaxCharges > 0 && spec.ChargeTime > 0 && chargeCount < spec.MaxCharges;
	}

	inline ChannelTickOutcome TickChannel(
		const ChannelRuleSpec& spec, bool advanceAutoCast, bool autoCastEnabled,
		int& cooldown, int& chargeCount, int& rechargeTimer, int& autoCastTimer) noexcept
	{
		ChannelTickOutcome out{};
		if (cooldown > 0)
		{
			--cooldown;
			if (cooldown == 0)
			{
				out.CooldownExpired = true;
			}
		}

		if (spec.MaxCharges > 0)
		{
			if (chargeCount >= spec.MaxCharges)
			{
				rechargeTimer = 0;
			}
			else if (spec.ChargeTime > 0)
			{
				if (rechargeTimer > 0)
				{
					--rechargeTimer;
				}
				if (rechargeTimer <= 0)
				{
					out.OldCharges = chargeCount;
					++chargeCount;
					out.NewCharges = chargeCount;
					out.ChargeGained = true;
					rechargeTimer = chargeCount < spec.MaxCharges ? spec.ChargeTime : 0;
				}
			}
			else
			{
				rechargeTimer = 0;
			}
		}

		if (advanceAutoCast)
		{
			out.HadActiveWork = cooldown > 0
				|| autoCastEnabled
				|| (spec.MaxCharges > 0 && spec.ChargeTime > 0 && chargeCount < spec.MaxCharges);
			if (autoCastEnabled && autoCastTimer > 0)
			{
				--autoCastTimer;
			}
		}
		return out;
	}

	inline constexpr int ComputeEffectiveMaxCharges(
		const ChannelRuleSpec& spec, int instanceCount) noexcept
	{
		if (spec.IsProduction)
		{
			return spec.MaxCharges > 0 ? spec.MaxCharges : 0;
		}
		const int instances = instanceCount > 0 ? instanceCount : 1;
		if (spec.MaxCharges > 0)
		{
			return instances * spec.MaxCharges;
		}
		return instances > 1 ? instances : 0;
	}

	inline int ComputeEffectiveChargeCount(
		const ChannelRuleSpec& spec, std::span<const ChannelStateView> channels) noexcept
	{
		if (channels.empty())
		{
			return 0;
		}
		if (spec.MaxCharges > 0)
		{
			int total = 0;
			for (const ChannelStateView& ch : channels)
			{
				total += std::max(0, ch.ChargeCount);
			}
			return total;
		}
		if (channels.size() > 1 && !spec.IsProduction)
		{
			int ready = 0;
			for (const ChannelStateView& ch : channels)
			{
				if (ch.Cooldown <= 0)
				{
					++ready;
				}
			}
			return ready;
		}
		return channels.front().ChargeCount;
	}

	inline int FindFirstReadyChannel(
		const ChannelRuleSpec& spec, std::span<const ChannelStateView> channels) noexcept
	{
		for (size_t i = 0; i < channels.size(); ++i)
		{
			if (IsChannelReady(spec, channels[i].Cooldown, channels[i].ChargeCount))
			{
				return static_cast<int>(i);
			}
		}
		return -1;
	}

	inline ClockSummary ComputeEffectiveClockState(
		const ChannelRuleSpec& spec, std::span<const ChannelStateView> channels) noexcept
	{
		ClockSummary summary{};
		if (channels.empty())
		{
			return summary;
		}
		if (spec.IsProduction)
		{
			summary.BlockingCooldown = channels.front().Cooldown;
			return summary;
		}

		if (spec.MaxCharges > 0)
		{
			summary.RechargeDuration = std::max(1, spec.ChargeTime);
			int soonestRecharge = 0;
			for (const ChannelStateView& ch : channels)
			{
				if (ch.ChargeCount < spec.MaxCharges && ch.RechargeTimer > 0)
				{
					soonestRecharge = (soonestRecharge <= 0)
						? ch.RechargeTimer
						: std::min(soonestRecharge, ch.RechargeTimer);
				}
			}
			summary.RechargeRemain = soonestRecharge;

			if (FindFirstReadyChannel(spec, channels) < 0)
			{
				int minBlock = 0;
				for (const ChannelStateView& ch : channels)
				{
					if (ch.ChargeCount > 0 && ch.Cooldown > 0)
					{
						minBlock = (minBlock <= 0)
							? ch.Cooldown
							: std::min(minBlock, ch.Cooldown);
					}
				}
				summary.BlockingCooldown = minBlock;
			}
			return summary;
		}

		if (channels.size() > 1)
		{
			summary.RechargeDuration = std::max(1, spec.Cooldown);
			int soonestCooldown = 0;
			for (const ChannelStateView& ch : channels)
			{
				if (ch.Cooldown > 0)
				{
					soonestCooldown = (soonestCooldown <= 0)
						? ch.Cooldown
						: std::min(soonestCooldown, ch.Cooldown);
				}
			}
			summary.RechargeRemain = soonestCooldown;
			summary.BlockingCooldown = 0;
			return summary;
		}

		summary.BlockingCooldown = channels.front().Cooldown;
		return summary;
	}

	inline bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept
	{
		if (a.size() != b.size())
		{
			return false;
		}
		for (size_t i = 0; i < a.size(); ++i)
		{
			const unsigned char ca = static_cast<unsigned char>(a[i]);
			const unsigned char cb = static_cast<unsigned char>(b[i]);
			if (std::toupper(ca) != std::toupper(cb))
			{
				return false;
			}
		}
		return true;
	}

	inline bool ResolveScreenAnchorOrigin(
		std::string_view anchorName,
		int viewX, int viewY, int viewW, int viewH,
		int offsetX, int offsetY,
		int panelW, int panelH,
		int& outX, int& outY) noexcept
	{
		constexpr int TopAnchorOffsetY = 8;
		outX = viewX + offsetX;
		outY = viewY + offsetY;
		if (EqualsIgnoreCaseAscii(anchorName, "TOPLEFT"))
		{
			outY += TopAnchorOffsetY;
			return true;
		}
		if (EqualsIgnoreCaseAscii(anchorName, "TOPRIGHT"))
		{
			outX = viewX + viewW + offsetX - panelW;
			outY += TopAnchorOffsetY;
			return true;
		}
		if (EqualsIgnoreCaseAscii(anchorName, "BOTTOMLEFT"))
		{
			outY = viewY + viewH + offsetY - panelH;
			return true;
		}
		if (EqualsIgnoreCaseAscii(anchorName, "BOTTOMRIGHT"))
		{
			outX = viewX + viewW + offsetX - panelW;
			outY = viewY + viewH + offsetY - panelH;
			return true;
		}
		if (EqualsIgnoreCaseAscii(anchorName, "TOPCENTER"))
		{
			outX = viewX + (viewW - panelW) / 2 + offsetX;
			outY += TopAnchorOffsetY;
			return true;
		}
		if (EqualsIgnoreCaseAscii(anchorName, "BOTTOMCENTER"))
		{
			outX = viewX + (viewW - panelW) / 2 + offsetX;
			outY = viewY + viewH + offsetY - panelH;
			return true;
		}
		if (EqualsIgnoreCaseAscii(anchorName, "MIDDLELEFT")
			|| EqualsIgnoreCaseAscii(anchorName, "LEFTMIDDLE"))
		{
			outX = viewX + offsetX;
			outY = viewY + (viewH - panelH) / 2 + offsetY;
			return true;
		}
		return false;
	}

	// layoutKind: 0 = Horizontal, 1 = Vertical, 2 = Grid (matches CommandLayout).
	inline void ComputeFixedCapacityAnchorSpan(
		int maxCap, int activeCount, int layoutKind,
		int columnsCfg, int rowsCfg, int maxColumnsCfg, int maxRowsCfg,
		int buttonWidth, int buttonHeight, int spacing,
		int& outAnchorWidth, int& outAnchorHeight) noexcept
	{
		if (maxCap <= 0)
		{
			maxCap = std::max(1, columnsCfg > 0 ? columnsCfg : activeCount);
		}
		const int bw = ClampInt(buttonWidth, 16, 128);
		const int bh = ClampInt(buttonHeight, 16, 128);
		const int sp = ClampInt(spacing, 0, 32);

		int refCols = 1;
		int refRows = 1;
		if (layoutKind == 1)
		{
			refCols = 1;
			refRows = rowsCfg > 0 ? rowsCfg : maxCap;
		}
		else if (layoutKind == 0)
		{
			refCols = columnsCfg > 0 ? columnsCfg : maxCap;
			refRows = 1;
		}
		else
		{
			refCols = columnsCfg > 0 ? columnsCfg : maxCap;
			refCols = std::max(1, std::min(refCols, 32));
			refRows = rowsCfg > 0
				? rowsCfg
				: std::max(1, (maxCap + refCols - 1) / refCols);
		}
		refCols = std::max(1, std::min(refCols, 32));
		refRows = std::max(1, refRows);

		if (maxColumnsCfg > 0)
		{
			refCols = std::min(refCols, maxColumnsCfg);
		}
		if (maxRowsCfg > 0)
		{
			refRows = std::min(refRows, maxRowsCfg);
		}

		outAnchorWidth = std::max(0, refCols * (bw + sp) - sp);
		outAnchorHeight = std::max(0, refRows * (bh + sp) - sp);
	}
}
