/**
 * @file TestDelegateBench.cpp
 * @brief 방송(`MulticastDelegate` · `LockedMulticastDelegate`)의 걸기 · 방송 · 풀기 비용입니다. 시간 문턱은 두지 않고 값을 로그(`DelegateBenchTest.MulticastCost`)로 남긴다.
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=DelegateBenchTest.*` 5 번, 줄마다 중앙값.
 *          풀기는 건 차례대로 하고, 풀 때마다 방송을 한 번 끼운 값을 따로 잰다. 잠금 있는 쪽은 목록이 바뀐 뒤 첫 방송이 사본을 다시 지으므로 둘의 차이가 그 비용이다.
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/LockedMulticastDelegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Log/Logger.h"
#include "Core/Time/MonotonicClock.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDelegateBench )
using namespace sw;

namespace
{
    struct DelegateBenchInternal
    {
        static constexpr uint32 kArrListenerCount[] = { 10, 100, 1000 };
        static constexpr uint32 kTotalCallCount     = 4000000; ///< 구독 수마다 리스너를 이만큼 부른다(방송 수 = 이것 / 구독 수)
        static constexpr uint32 kTotalReleaseCount  = 100000;  ///< 구독 수마다 이만큼 걸고 푼다(되풀이 수 = 이것 / 구독 수)

        /** @brief 구독 @p listenerCount 개를 겁니다. 리스너는 @p sum 에 값을 더한다. */
        template <typename TMulticast>
        static vector<Subscription> addListeners( TMulticast& multicast, uint32 listenerCount, uint64& sum )
        {
            vector<Subscription> listSubscription;
            listSubscription.reserve( listenerCount );
            for ( uint32 index = 0; index < listenerCount; ++index )
            {
                listSubscription.push_back( multicast.add( SW_DELEGATE_LAMBDA( Delegate<void( uint32 )>, [&sum]( uint32 value )
                { sum += value; } ) ) );
            }
            return listSubscription;
        }

        /**
         * @brief 걸고 푸는 되풀이의 풀기 하나 ns 입니다. 걸기는 시계 밖에 둔다.
         * @param bBroadcastBetween 하나 풀 때마다 방송을 한 번 한다(값에는 방송도 든다)
         */
        template <typename TMulticast>
        static int64 measureRelease( uint32 listenerCount, bool bBroadcastBetween, uint64& sum )
        {
            const uint32 roundCount = bBroadcastBetween ? 1u : kTotalReleaseCount / listenerCount;
            int64        nanos      = 0;
            for ( uint32 round = 0; round < roundCount; ++round )
            {
                TMulticast           multicast;
                vector<Subscription> listSubscription = addListeners( multicast, listenerCount, sum );
                multicast.broadcast( 1u );
                const Stopwatch watch;
                for ( Subscription& subscription : listSubscription )
                {
                    subscription.reset();
                    if ( bBroadcastBetween )
                        multicast.broadcast( 1u );
                }
                nanos += watch.getElapsed().toNanoseconds();
            }
            return nanos / static_cast<int64>( static_cast<uint64>( roundCount ) * listenerCount );
        }

        template <typename TMulticast>
        static void measureMulticast( const utf8* pName )
        {
            for ( const uint32 listenerCount : kArrListenerCount )
            {
                uint64 sum            = 0;
                int64  addNanos       = 0;
                int64  broadcastNanos = 0;
                {
                    TMulticast                 multicast;
                    const Stopwatch            addWatch;
                    const vector<Subscription> listSubscription = addListeners( multicast, listenerCount, sum );
                    addNanos                                    = addWatch.getElapsed().toNanoseconds() / static_cast<int64>( listenerCount );

                    const uint32    broadcastCount = kTotalCallCount / listenerCount;
                    const Stopwatch broadcastWatch;
                    for ( uint32 index = 0; index < broadcastCount; ++index )
                    {
                        multicast.broadcast( 1u );
                    }
                    broadcastNanos = broadcastWatch.getElapsed().toNanoseconds() / static_cast<int64>( broadcastCount );
                    SW_EXPECT_EQUAL( uint64{ kTotalCallCount }, sum );
                }
                const int64 releaseNanos          = measureRelease<TMulticast>( listenerCount, false, sum );
                const int64 releaseBroadcastNanos = measureRelease<TMulticast>( listenerCount, true, sum );
                SW_LOG_INFO_ID( "DelegateBenchTest.MulticastCost", "%# %# listeners: add %# / broadcast %# (%# per listener) / release %# / release + broadcast %# ns (checksum %#)", pName,
                                listenerCount, addNanos, broadcastNanos, broadcastNanos / static_cast<int64>( listenerCount ), releaseNanos, releaseBroadcastNanos, sum );
            }
        }
    };
} // namespace

/**
 * @brief [DelegateBenchTest] 구독 10 · 100 · 1000 개의 걸기 · 방송 · 풀기를 잠금 없는 방송과 잠금 있는 방송에서 잽니다.
 */
SW_TEST_CASE( DelegateBenchTest, MulticastCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = DelegateBenchInternal;
    Internal::measureMulticast<MulticastDelegate<void( uint32 )>>( "unlocked" );
    Internal::measureMulticast<LockedMulticastDelegate<void( uint32 )>>( "locked" );
}

SW_TEST_FILE_END()
