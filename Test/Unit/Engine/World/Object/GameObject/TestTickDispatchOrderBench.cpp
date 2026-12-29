/**
 * @file TestTickDispatchOrderBench.cpp
 * @brief 오브젝트 8000 개 틱이 메모리를 훑는 순서에 드는 비용을 잽니다. 시간 문턱은 두지 않고 값을 로그(`TickDispatchOrderBench.Cost`)로 남긴다.
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=TickDispatchOrderBench.*` 5 번, 줄마다 중앙값.
 *          - `ElementOrder`: 같은 컴포넌트를 같은 일괄 함수에 흩은 순서와 만든 순서로 넘긴다(순서만의 비용).
 *          - `FrameAfterChurn`: 갓 만든 씬과, 절반을 지우고 다시 만들기를 되풀이한 씬의 `update` 한 번.
 *          - `SlotWrite`: 자기 루트를 오브젝트를 거쳐 쓰는 무버와 `SceneTransformSlotRef` 로 쓰는 무버의 `update` 한 번.
 */
#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Tick/StructuralChangeBuffer.h"
#include "Engine/World/Object/GameObject/Tick/TickBatchRegistrySubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/GameObject/TickModeMoverTestComponent.h"

SW_TEST_FILE_BEGIN( TestTickDispatchOrderBench )

using namespace sw;

namespace
{
    struct TickDispatchOrderBenchInternal
    {
        static constexpr uint32  kObjectCount = 8000;
        static constexpr uint32  kRepeatCount = 100;
        static constexpr uint32  kChurnCount  = 8;
        static constexpr float32 kDeltaTime   = 1.0f / 60.0f;

        /** @brief 고정 씨앗 난수입니다(흩는 순서 · 지울 대상이 실행마다 같다). */
        static uint32 nextRandom( uint32& inoutState )
        {
            inoutState = inoutState * 1664525u + 1013904223u;
            return inoutState >> 8u;
        }

        /** @brief 씬 컴포넌트와 벤치 무버를 가진 오브젝트를 더합니다. */
        static TickOrderBenchTestComponent* addMover( GameObjectManager& manager )
        {
            GameObject* pObject = manager.createGameObject( hashed_string( "BenchMover" ) );
            (void)pObject->addComponent<SceneComponent>();
            return pObject->addComponent<TickOrderBenchTestComponent>();
        }

        /** @brief `update` 한 번의 평균 비용(ns)입니다. */
        static int64 measureUpdate( GameObjectManager& manager )
        {
            manager.update( GameSeconds{ kDeltaTime } ); // 첫 `refresh` 는 잰 값 밖이다
            const Stopwatch watch;
            for ( uint32 round = 0; round < kRepeatCount; ++round )
            {
                manager.update( GameSeconds{ kDeltaTime } );
            }
            return watch.getElapsed().toNanoseconds() / kRepeatCount;
        }

        /** @brief 가상 일괄 함수에 @p listElement 를 이 스레드에서 넘기는 평균 비용(ns)입니다. */
        static int64 measureBatch( const vector<TickBatchElement>& listElement )
        {
            TickBatchCall call{};
            call._time._deltaTime       = GameSeconds{ kDeltaTime };
            TickThreadState&      state = StructuralChangeBuffer::getThreadState();
            const TickThreadState saved = state;
            const Stopwatch       watch;
            for ( uint32 round = 0; round < kRepeatCount; ++round )
            {
                TickBatchUtil::tickVirtual( state, listElement.data(), static_cast<uint32>( listElement.size() ), call );
            }
            const int64 nanos = watch.getElapsed().toNanoseconds() / kRepeatCount;
            state             = saved;
            return nanos;
        }
    };
} // namespace

/** @brief [TickDispatchOrderBench] 일괄 함수가 원소를 만든 순서로 훑을 때와 흩은 순서로 훑을 때 */
SW_TEST_CASE( TickDispatchOrderBench, ElementOrder, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = TickDispatchOrderBenchInternal;
    GameObjectManager        manager{ SceneEngineSubsystems::makeFromBoundEngine() };
    vector<TickBatchElement> listElement;
    listElement.reserve( Internal::kObjectCount );
    for ( uint32 index = 0; index < Internal::kObjectCount; ++index )
    {
        TickOrderBenchTestComponent* pMover = Internal::addMover( manager );
        listElement.push_back( TickBatchElement::make( *pMover, pMover->getOwner() ) );
    }
    manager.beginPlay();
    const int64 orderedNanos = Internal::measureBatch( listElement );

    uint32 state = 1;
    for ( uint32 index = Internal::kObjectCount - 1; index > 0; --index )
    {
        std::swap( listElement[index], listElement[Internal::nextRandom( state ) % ( index + 1 )] );
    }
    const int64 scatteredNanos = Internal::measureBatch( listElement );
    SW_LOG_INFO_ID( "TickDispatchOrderBench.Cost", "%# elements: creation order %# ns, scattered %# ns", Internal::kObjectCount, orderedNanos, scatteredNanos );
    SW_EXPECT_TRUE( orderedNanos > 0 && scatteredNanos > 0 );
}

/** @brief [TickDispatchOrderBench] 파괴 · 재생성을 되풀이한 씬의 프레임 비용 */
SW_TEST_CASE( TickDispatchOrderBench, FrameAfterChurn, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = TickDispatchOrderBenchInternal;
    GameObjectManager                    manager{ SceneEngineSubsystems::makeFromBoundEngine() };
    vector<TickOrderBenchTestComponent*> listMover;
    for ( uint32 index = 0; index < Internal::kObjectCount; ++index )
    {
        listMover.push_back( Internal::addMover( manager ) );
    }
    manager.beginPlay();
    const int64 freshNanos = Internal::measureUpdate( manager );

    uint32 state = 1;
    for ( uint32 churn = 0; churn < Internal::kChurnCount; ++churn )
    {
        vector<uint32> listHole;
        for ( uint32 index = 0; index < Internal::kObjectCount; ++index )
        {
            if ( ( Internal::nextRandom( state ) & 1u ) == 0 )
                continue;
            manager.destroyGameObject( &listMover[index]->getOwner() );
            listHole.push_back( index );
        }
        manager.update( GameSeconds{ Internal::kDeltaTime } ); // 지연 파괴
        for ( const uint32 index : listHole )
        {
            listMover[index] = Internal::addMover( manager );
        }
        manager.update( GameSeconds{ Internal::kDeltaTime } ); // beginPlay · 틱 목록 넣기
    }
    const int64 rebuiltNanos = Internal::measureUpdate( manager );
    SW_LOG_INFO_ID( "TickDispatchOrderBench.Cost", "%# movers per update: fresh %# ns, after churn %# ns", Internal::kObjectCount, freshNanos, rebuiltNanos );
    SW_EXPECT_TRUE( freshNanos > 0 && rebuiltNanos > 0 );
}

/** @brief [TickDispatchOrderBench] 자기 루트를 오브젝트를 거쳐 쓸 때와 칸 참조로 쓸 때의 프레임 비용 */
SW_TEST_CASE( TickDispatchOrderBench, SlotWrite, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = TickDispatchOrderBenchInternal;
    GameObjectManager chained{ SceneEngineSubsystems::makeFromBoundEngine() };
    GameObjectManager direct{ SceneEngineSubsystems::makeFromBoundEngine() };
    for ( uint32 index = 0; index < Internal::kObjectCount; ++index )
    {
        (void)Internal::addMover( chained );
        GameObject*           pObject = direct.createGameObject( hashed_string( "BenchMover" ) );
        SceneComponent* const pRoot   = pObject->addComponent<SceneComponent>();
        pObject->addComponent<TickSlotWriteTestComponent>()->_target.link( *pRoot );
    }
    chained.beginPlay();
    direct.beginPlay();
    const int64 chainedNanos = Internal::measureUpdate( chained );
    const int64 directNanos  = Internal::measureUpdate( direct );
    SW_LOG_INFO_ID( "TickDispatchOrderBench.Cost", "%# movers per update: through owner %# ns, slot ref %# ns", Internal::kObjectCount, chainedNanos, directNanos );
    SW_EXPECT_TRUE( chainedNanos > 0 && directNanos > 0 );
}

SW_TEST_FILE_END()
