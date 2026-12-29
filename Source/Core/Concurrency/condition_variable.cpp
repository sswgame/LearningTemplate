#include "pch.h"

#include "Core/Concurrency/condition_variable.h"

#include "Core/Time/MonotonicClock.h"

namespace sw
{
    Duration condition_variable::readMonotonicTime() noexcept
    {
        return MonotonicClock::now() - MonotonicNanoseconds{};
    }
} // namespace sw
