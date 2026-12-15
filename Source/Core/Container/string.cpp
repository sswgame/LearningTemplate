#include "pch.h"

#include "Core/Container/string.h"

#include "Core/Math/SecureRandom.h"

namespace sw
{
    uint64 RuntimeStringHash::getProcessSeed() noexcept
    {
        static const uint64 s_seed = SecureRandom::nextUint64();
        return s_seed;
    }
} // namespace sw
