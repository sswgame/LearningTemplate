#include "pch.h"

#include "Dev/Tools/Diagnostics/Interface/EngineStateCounts.h"

#include "Core/Concurrency/mutex.h"
#include "Core/Event/EventDispatcherSubsystem.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kEngineStateCountField{};
        template <>
        constexpr PrivateField<&EventDispatcherSubsystem::_busSpinLock> kEngineStateCountField<struct BusSpinLock>{};
        template <>
        constexpr PrivateField<&EventDispatcherSubsystem::_mapChannelDispatchTable> kEngineStateCountField<struct ChannelDispatchTable>{};
        template <>
        constexpr PrivateField<&GameTimeScaleSubsystem::_arrPauseRequestCount> kEngineStateCountField<struct PauseRequestCounts>{};
    } // namespace

    size_t EngineStateCounts::countSubscribers( EventDispatcherSubsystem& dispatcher )
    {
        scoped_lock<spin_lock> lock{ kEngineStateCountField<BusSpinLock>.edit( dispatcher ) };
        size_t                 count = 0;
        for ( const auto& [key, pMulticast] : kEngineStateCountField<ChannelDispatchTable>.read( dispatcher ) )
        {
            count += pMulticast->getCount();
        }
        return count;
    }

    uint32 EngineStateCounts::countPauseRequests( const GameTimeScaleSubsystem& timeScale )
    {
        uint32 count = 0;
        for ( const atomic<uint32>& reasonCount : kEngineStateCountField<PauseRequestCounts>.read( timeScale ) )
        {
            count += reasonCount.load( std::memory_order_relaxed );
        }
        return count;
    }
} // namespace sw
