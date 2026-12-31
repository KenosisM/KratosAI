#include "ScenarioInitScope.h"

#include <Unsorted.h>

namespace
{
	int g_ScenarioInitScopeDepth = 0;
}

ScenarioInitScope::ScenarioInitScope() noexcept
{
	++g_ScenarioInitScopeDepth;
	++Unsorted::ScenarioInit;
}

ScenarioInitScope::~ScenarioInitScope() noexcept
{
	--Unsorted::ScenarioInit;
	if (g_ScenarioInitScopeDepth > 0)
	{
		--g_ScenarioInitScopeDepth;
	}
}

int ScenarioInitScope::ActiveDepth() noexcept
{
	return g_ScenarioInitScopeDepth;
}

bool ScenarioInitScope::IsRealScenarioInit() noexcept
{
	return (Unsorted::ScenarioInit - g_ScenarioInitScopeDepth) > 0;
}
