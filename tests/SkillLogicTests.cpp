#include <cstdio>
#include <cstdlib>
#include <vector>

#include "../src/Ext/Skill/SkillLogicCore.h"

namespace
{
	int g_TotalAssertions = 0;
	int g_Failures = 0;

	void Expect(bool cond, const char* expr, int line)
	{
		++g_TotalAssertions;
		if (!cond)
		{
			++g_Failures;
			std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
		}
	}
}

#define EXPECT_TRUE(expr) Expect((expr), #expr, __LINE__)
#define EXPECT_EQ(a, b) Expect(((a) == (b)), #a " == " #b, __LINE__)

static void TestMultiInstanceUnchargedStacking()
{
	// 3 duplicate skill instances (e.g. 3 garrisoned occupants granting same skill)
	// behave as a 3-charge stack with independent cooldown recharge channels.
	const SkillLogic::ChannelRuleSpec spec{ /*Cooldown=*/45, /*MaxCharges=*/0, /*ChargeTime=*/0, /*IsProduction=*/false };
	std::vector<SkillLogic::ChannelStateView> ch{
		{ 30, 0, 0 },
		{ 0,  0, 0 },
		{ 12, 0, 0 },
	};

	EXPECT_EQ(SkillLogic::ComputeEffectiveMaxCharges(spec, 3), 3);
	EXPECT_EQ(SkillLogic::ComputeEffectiveChargeCount(spec, ch), 1);
	EXPECT_EQ(SkillLogic::FindFirstReadyChannel(spec, ch), 1);

	const SkillLogic::ClockSummary clock = SkillLogic::ComputeEffectiveClockState(spec, ch);
	EXPECT_EQ(clock.BlockingCooldown, 0);
	EXPECT_EQ(clock.RechargeRemain, 12);
	EXPECT_EQ(clock.RechargeDuration, 45);
}

static void TestMultiInstanceChargedSkillClockAndBlocking()
{
	const SkillLogic::ChannelRuleSpec spec{ /*Cooldown=*/20, /*MaxCharges=*/2, /*ChargeTime=*/60, /*IsProduction=*/false };
	// Both channels hold 1 charge, but both are currently in inter-shot Cooldown.
	std::vector<SkillLogic::ChannelStateView> ch{
		{ 15, 1, 40 },
		{ 8,  1, 25 },
	};

	EXPECT_EQ(SkillLogic::ComputeEffectiveMaxCharges(spec, 2), 4);
	EXPECT_EQ(SkillLogic::ComputeEffectiveChargeCount(spec, ch), 2);
	EXPECT_EQ(SkillLogic::FindFirstReadyChannel(spec, ch), -1);

	const SkillLogic::ClockSummary blocked = SkillLogic::ComputeEffectiveClockState(spec, ch);
	EXPECT_EQ(blocked.BlockingCooldown, 8);
	EXPECT_EQ(blocked.RechargeRemain, 25);
	EXPECT_EQ(blocked.RechargeDuration, 60);

	// Once channel 1's inter-shot cooldown clears, BlockingCooldown must drop to 0.
	ch[1].Cooldown = 0;
	EXPECT_EQ(SkillLogic::FindFirstReadyChannel(spec, ch), 1);
	const SkillLogic::ClockSummary unblocked = SkillLogic::ComputeEffectiveClockState(spec, ch);
	EXPECT_EQ(unblocked.BlockingCooldown, 0);
	EXPECT_EQ(unblocked.RechargeRemain, 25);
}

static void TestChannelTickRechargeAndCooldown()
{
	const SkillLogic::ChannelRuleSpec spec{ /*Cooldown=*/2, /*MaxCharges=*/2, /*ChargeTime=*/3, /*IsProduction=*/false };
	int cd = 2;
	int charges = 0;
	int recharge = 2;
	int autoTimer = 5;

	// Tick 1: cd 2->1, recharge 2->1, auto 5->4
	auto t1 = SkillLogic::TickChannel(spec, true, true, cd, charges, recharge, autoTimer);
	EXPECT_TRUE(!t1.CooldownExpired);
	EXPECT_TRUE(!t1.ChargeGained);
	EXPECT_EQ(cd, 1);
	EXPECT_EQ(recharge, 1);
	EXPECT_EQ(autoTimer, 4);

	// Tick 2: cd 1->0 (CooldownExpired!), recharge 1->0 -> gains 1st charge, resets recharge to ChargeTime=3
	auto t2 = SkillLogic::TickChannel(spec, true, true, cd, charges, recharge, autoTimer);
	EXPECT_TRUE(t2.CooldownExpired);
	EXPECT_TRUE(t2.ChargeGained);
	EXPECT_EQ(t2.OldCharges, 0);
	EXPECT_EQ(t2.NewCharges, 1);
	EXPECT_EQ(charges, 1);
	EXPECT_EQ(recharge, 3);

	// 3 more ticks reach MaxCharges=2 and stop rechargeTimer at 0.
	SkillLogic::TickChannel(spec, false, false, cd, charges, recharge, autoTimer);
	SkillLogic::TickChannel(spec, false, false, cd, charges, recharge, autoTimer);
	auto t5 = SkillLogic::TickChannel(spec, false, false, cd, charges, recharge, autoTimer);
	EXPECT_TRUE(t5.ChargeGained);
	EXPECT_EQ(charges, 2);
	EXPECT_EQ(recharge, 0);
	EXPECT_TRUE(!SkillLogic::ChannelHasTimerWork(spec, cd, charges, recharge));
}

static void TestReadyTicketInstantAndMultiStageLifecycle()
{
	SkillReadyTicketBase ticket{};
	uint64_t owner = 0;

	// Unbound ticket without fallback owner cannot consume.
	EXPECT_TRUE(!ticket.TryConsumeOnce(1001, false, owner));

	// Instant production Skill.Next cast: bind -> consume once -> reset -> bind second ready charge!
	ticket.BindOwner(500);
	EXPECT_TRUE(ticket.HasPendingOwner());
	EXPECT_TRUE(!ticket.IsConsumed());

	EXPECT_TRUE(ticket.TryConsumeOnce(1001, false, owner));
	EXPECT_EQ(owner, 500ULL);
	EXPECT_TRUE(ticket.IsConsumed());

	// Same cast stage end must NOT double-consume.
	EXPECT_TRUE(!ticket.TryConsumeOnce(1001, true, owner));

	// Instant cast finishes and calls Reset(); subsequent instant cast MUST succeed!
	ticket.Reset();
	EXPECT_TRUE(!ticket.IsConsumed());
	ticket.BindOwner(500);
	EXPECT_TRUE(ticket.TryConsumeOnce(1001, false, owner));
	EXPECT_EQ(owner, 500ULL);
}

static void TestScreenAnchorsAndFixedPassengerOriginInvariance()
{
	// A 6-slot transport with BottomRight anchor (-8, -8) on 1280x720 viewport:
	// Entering passengers from 1 -> 3 -> 6 must NOT shift the anchored top-left origin!
	int originX1 = 0, originY1 = 0;
	int originX6 = 0, originY6 = 0;
	int spanW1 = 0, spanH1 = 0;
	int spanW6 = 0, spanH6 = 0;

	SkillLogic::ComputeFixedCapacityAnchorSpan(
		/*maxCap=*/6, /*activeCount=*/1, /*Grid=*/2,
		/*columnsCfg=*/3, /*rowsCfg=*/0, /*maxCols=*/0, /*maxRows=*/0,
		/*bw=*/60, /*bh=*/48, /*sp=*/4, spanW1, spanH1);
	SkillLogic::ComputeFixedCapacityAnchorSpan(
		/*maxCap=*/6, /*activeCount=*/6, /*Grid=*/2,
		/*columnsCfg=*/3, /*rowsCfg=*/0, /*maxCols=*/0, /*maxRows=*/0,
		/*bw=*/60, /*bh=*/48, /*sp=*/4, spanW6, spanH6);

	EXPECT_EQ(spanW1, 3 * 64 - 4); // 188
	EXPECT_EQ(spanH1, 2 * 52 - 4); // 100
	EXPECT_EQ(spanW1, spanW6);
	EXPECT_EQ(spanH1, spanH6);

	EXPECT_TRUE(SkillLogic::ResolveScreenAnchorOrigin(
		"BottomRight", 0, 0, 1280, 720, -8, -8, spanW1, spanH1, originX1, originY1));
	EXPECT_TRUE(SkillLogic::ResolveScreenAnchorOrigin(
		"bottomright", 0, 0, 1280, 720, -8, -8, spanW6, spanH6, originX6, originY6));
	EXPECT_EQ(originX1, 1280 - 8 - 188);
	EXPECT_EQ(originY1, 720 - 8 - 100);
	EXPECT_EQ(originX1, originX6);
	EXPECT_EQ(originY1, originY6);
}

int main()
{
	auto runSuite = [](const char* name, void(*fn)())
	{
		const int before = g_TotalAssertions;
		const int failBefore = g_Failures;
		fn();
		const int ran = g_TotalAssertions - before;
		if (g_Failures == failBefore)
		{
			std::printf("  [PASS] %-48s (%d checks)\n", name, ran);
		}
		else
		{
			std::printf("  [FAIL] %-48s (%d/%d failed)\n",
				name, g_Failures - failBefore, ran);
		}
	};

	std::printf("=== Kratos SkillLogicCore Host Unit Tests ===\n");
	runSuite("MultiInstanceUnchargedStacking", &TestMultiInstanceUnchargedStacking);
	runSuite("MultiInstanceChargedSkillClockAndBlocking", &TestMultiInstanceChargedSkillClockAndBlocking);
	runSuite("ChannelTickRechargeAndCooldown", &TestChannelTickRechargeAndCooldown);
	runSuite("ReadyTicketInstantAndMultiStageLifecycle", &TestReadyTicketInstantAndMultiStageLifecycle);
	runSuite("ScreenAnchorsAndFixedPassengerOriginInvariance", &TestScreenAnchorsAndFixedPassengerOriginInvariance);

	if (g_Failures != 0)
	{
		std::fprintf(stderr, "---------------------------------------------\n");
		std::fprintf(stderr, "[SkillLogicTests] FAILED (%d/%d assertions failed)\n",
			g_Failures, g_TotalAssertions);
		return 1;
	}
	std::printf("---------------------------------------------\n");
	std::printf("[SkillLogicTests] ALL PASSED (%d assertions)\n", g_TotalAssertions);
	return 0;
}
