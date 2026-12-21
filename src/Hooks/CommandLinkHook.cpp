#include <GameClasses.h>
#include <Helpers/Macro.h>

#include <BuildingClass.h>
#include <EventClass.h>
#include <FootClass.h>
#include <HouseClass.h>
#include <PlanningTokenClass.h>
#include <TargetClass.h>
#include <TechnoClass.h>

#include <Ext/Common/CommandLinkNative.h>
#include <Ext/EffectType/Effect/CommandLinkEffect.h>
#include <Ext/Helper/Status.h>

namespace
{
	bool CanPlayerMove(TechnoClass* techno)
	{
		using TechnoMoveFn = bool(__thiscall*)(const TechnoClass*);
		using BuildingMoveFn = bool(__thiscall*)(const BuildingClass*);

		if (techno->WhatAmI() == AbstractType::Building)
		{
			return reinterpret_cast<BuildingMoveFn>(0x44F5C0)(static_cast<BuildingClass*>(techno));
		}
		return reinterpret_cast<TechnoMoveFn>(0x700C40)(techno);
	}

	bool CanPlayerFire(TechnoClass* techno)
	{
		using TechnoFireFn = bool(__thiscall*)(const TechnoClass*);
		return reinterpret_cast<TechnoFireFn>(0x7010D0)(techno);
	}

	bool IsUsableExecutor(TechnoClass* controller, TechnoClass* executor)
	{
		if (!executor || executor == controller || !executor->Owner)
		{
			return false;
		}
		if (executor->Health <= 0 || !executor->IsActive())
		{
			return false;
		}
		return !IsDeadOrInvisible(executor);
	}

	bool CanExecuteNativeMission(TechnoClass* executor, Mission mission)
	{
		switch (mission)
		{
		case Mission::Attack:
			return CanPlayerFire(executor);
		case Mission::Move:
			return CanPlayerMove(executor);
		case Mission::AttackMove:
			return abstract_cast<FootClass*, true>(executor) != nullptr
				&& (CanPlayerMove(executor) || CanPlayerFire(executor));
		case Mission::Guard:
		case Mission::Area_Guard:
			return CanPlayerMove(executor) || CanPlayerFire(executor);
		default:
			return false;
		}
	}

	bool CanExecuteNativeEvent(TechnoClass* executor, NetworkEvents event)
	{
		switch (event)
		{
		case NetworkEvents::Idle:
		case NetworkEvents::Scatter:
		case NetworkEvents::Deploy:
			return CanPlayerMove(executor) || CanPlayerFire(executor);
		default:
			return false;
		}
	}

	bool IsLocalController(TechnoClass* controller)
	{
		HouseClass* current = HouseClass::CurrentPlayer;
		return controller && current && controller->Owner == current;
	}

	bool ShouldSyncMission(const CommandLink::Endpoint& endpoint, Mission mission)
	{
		switch (mission)
		{
		case Mission::Attack:
			return endpoint.SyncAttack;
		case Mission::Move:
			return endpoint.SyncMove;
		case Mission::AttackMove:
			return endpoint.SyncAttackMove;
		case Mission::Guard:
			return endpoint.SyncGuard;
		case Mission::Area_Guard:
			return endpoint.SyncAreaGuard;
		default:
			return false;
		}
	}

	bool ShouldSyncEvent(const CommandLink::Endpoint& endpoint, NetworkEvents event)
	{
		switch (event)
		{
		case NetworkEvents::Idle:
			return endpoint.SyncStop;
		case NetworkEvents::Scatter:
			return endpoint.SyncScatter;
		case NetworkEvents::Deploy:
			return endpoint.SyncDeploy;
		default:
			return false;
		}
	}

	void ForwardNativeMission(TechnoClass* controller, Mission mission,
		const TargetClass& target, const TargetClass& destination)
	{
		if (!IsLocalController(controller) || PlanningNodeClass::PlanningModeActive)
		{
			return;
		}
		const std::vector<CommandLink::Endpoint> endpoints = CommandLink::GetExecutors(controller);
		if (endpoints.empty())
		{
			return;
		}
		HouseClass* house = HouseClass::CurrentPlayer;
		for (const CommandLink::Endpoint& endpoint : endpoints)
		{
			TechnoClass* executor = endpoint.Executor;
			if (!ShouldSyncMission(endpoint, mission)
				|| !IsUsableExecutor(controller, executor)
				|| !CanExecuteNativeMission(executor, mission))
			{
				continue;
			}
			QueueClass<EventClass, EventClass::MAX_EVENTS>& queue = EventClass::OutList.get();
			if (queue.Count >= EventClass::MAX_EVENTS - 1)
			{
				break;
			}
			EventClass event(house->ArrayIndex, TargetClass(executor), mission,
				target, destination, TargetClass());
			if (!queue.Add(event))
			{
				break;
			}
		}
	}

	void ForwardNativeClicked(TechnoClass* controller, NetworkEvents event)
	{
		if (!IsLocalController(controller) || PlanningNodeClass::PlanningModeActive)
		{
			return;
		}
		const std::vector<CommandLink::Endpoint> endpoints = CommandLink::GetExecutors(controller);
		if (endpoints.empty())
		{
			return;
		}
		for (const CommandLink::Endpoint& endpoint : endpoints)
		{
			TechnoClass* executor = endpoint.Executor;
			if (!ShouldSyncEvent(endpoint, event)
				|| !IsUsableExecutor(controller, executor)
				|| !CanExecuteNativeEvent(executor, event))
			{
				continue;
			}
			QueueClass<EventClass, EventClass::MAX_EVENTS>& queue = EventClass::OutList.get();
			if (queue.Count >= EventClass::MAX_EVENTS - 1)
			{
				break;
			}
			CommandLink::NativeForwardGuard guard;
			executor->ClickedEvent(event);
		}
	}
}

DEFINE_HOOK(0x646E90, Queue_Mission_CommandLink, 0x6)
{
	if (CommandLink::IsNativeForwardSuppressed())
	{
		return 0;
	}
	const Mission mission = static_cast<Mission>(R->ECX());
	if (mission != Mission::Attack && mission != Mission::Move
		&& mission != Mission::AttackMove
		&& mission != Mission::Guard && mission != Mission::Area_Guard)
	{
		return 0;
	}
	TargetClass* target = R->EDX<TargetClass*>();
	TargetClass* destination = R->Stack<TargetClass*>(0xC);
	if (!target || !destination)
	{
		return 0;
	}
	TargetClass whom{};
	whom.m_ID = R->Stack<int>(0x4);
	whom.m_RTTI = R->Stack<unsigned char>(0x8);
	if (TechnoClass* controller = whom.As_Techno())
	{
		ForwardNativeMission(controller, mission, *target, *destination);
	}
	return 0;
}

DEFINE_HOOK(0x6FFE00, TechnoClass_ClickedEvent_CommandLink, 0x6)
{
	const int eventId = R->Stack<int>(0x4);
	if (CommandLink::IsNativeForwardSuppressed()
		|| (eventId != static_cast<int>(NetworkEvents::Idle)
			&& eventId != static_cast<int>(NetworkEvents::Scatter)
			&& eventId != static_cast<int>(NetworkEvents::Deploy)))
	{
		return 0;
	}
	if (TechnoClass* controller = R->ECX<TechnoClass*>())
	{
		ForwardNativeClicked(controller, static_cast<NetworkEvents>(eventId));
	}
	return 0;
}
