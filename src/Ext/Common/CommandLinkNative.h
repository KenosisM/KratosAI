#pragma once

namespace CommandLink
{
	inline thread_local int NativeForwardSuppressionDepth = 0;

	class NativeForwardGuard
	{
	public:
		NativeForwardGuard()
		{
			++NativeForwardSuppressionDepth;
		}

		~NativeForwardGuard()
		{
			--NativeForwardSuppressionDepth;
		}

		NativeForwardGuard(const NativeForwardGuard&) = delete;
		NativeForwardGuard& operator=(const NativeForwardGuard&) = delete;
	};

	inline bool IsNativeForwardSuppressed()
	{
		return NativeForwardSuppressionDepth > 0;
	}
}
