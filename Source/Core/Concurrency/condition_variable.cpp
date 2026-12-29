#include "pch.h"

#include "Core/Concurrency/condition_variable.h"

#include "Core/Time/MonotonicClock.h"

#if !defined( SW_ENABLE_STL_MUTEX )
namespace sw
{
    Duration condition_variable_any::readMonotonicTime() noexcept
    {
        return MonotonicClock::now() - MonotonicNanoseconds{};
    }
} // namespace sw
#endif
