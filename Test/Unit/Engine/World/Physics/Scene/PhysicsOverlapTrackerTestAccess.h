/**
 * @file PhysicsOverlapTrackerTestAccess.h
 * @brief 테스트가 `PhysicsOverlapTracker` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/World/Physics/Scene/PhysicsOverlapTracker.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "PhysicsOverlapTrackerTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct PhysicsOverlapTrackerTestAccess @brief `PhysicsOverlapTracker` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PhysicsOverlapTrackerTestAccess
    {
        static constexpr const utf8* kMapPairField = "_mapPair";

        static uint32 getBodyPairCount( const PhysicsOverlapTracker& self, uint64 objectA, uint64 objectB )
        {
            const uint64 first  = objectA < objectB ? objectA : objectB;
            const uint64 second = objectA < objectB ? objectB : objectA;
            uint32       count  = 0;
            for ( const auto& [key, state] : test::ReflectedFieldRead::readReference<PhysicsOverlapTracker::PairMap>( self, kMapPairField ) )
            {
                if ( key._first == first && key._second == second )
                    count += static_cast<uint32>( state._count );
            }
            return count;
        }
    };
} // namespace sw
