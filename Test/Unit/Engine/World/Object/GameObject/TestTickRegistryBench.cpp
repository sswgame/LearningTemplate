/**
 * @file TestTickRegistryBench.cpp
 * @brief 틱 레지스트리 `refresh` 한 번의 비용(ns)을 오브젝트 수 · 선행 조건 모양마다 잽니다. 시간 문턱은 두지 않고 값을 로그(`TickRegistryBenchTest.RefreshCost`)로 남긴다.
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=TickRegistryBenchTest.*` 5 번, 줄마다 중앙값. 갈래는 셋이다. 모두 다시 훑기(`markAllDirty`),
 *          가리켜진 오브젝트 하나가 바뀌어 스테이지를 다시 짓기(`TickStageGraph::rebuildStages`), 말단 팔로워 K 개를 빼고 다시 끼우기(`TickStageGraph::flushStageEdits`).
 *          빼고 끼우기는 끼움마다 스테이지 항목을 미는 비용(K × 스테이지 항목 수)과 편집마다 모든 스테이지 일괄 목록을 다시 짓는 비용이 든다. 그것을 고칠지는 이 값으로 정한다.
 */
#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Tick/TickRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/Component/ComponentTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/Tick/TickRegistryTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/TickModeMoverTestComponent.h"

SW_TEST_FILE_BEGIN( TestTickRegistryBench )

using namespace sw;

namespace
{
    struct TickRegistryBenchInternal
    {
        /** @brief 한 값을 낼 때 `refresh` 를 부르는 횟수입니다(평균). */
        static constexpr uint32 kRepeatCount = 20;
        /** @brief 팔로워가 나눠 기다리는 리더 수입니다. */
        static constexpr uint32 kLeaderCount = 64;

        /** @brief 매니저와 주 틱 컴포넌트(오브젝트마다 하나)입니다. 선행 조건은 케이스가 건다. */
        struct BenchScene
        {
            GameObjectManager                       _manager;
            vector<TickModeMainChainTestComponent*> _listLink;

            explicit BenchScene( const SceneEngineSubsystems& services )
                : _manager{ services }
                , _listLink{}
            {
            }

            /** @brief 주 틱 컴포넌트 하나를 가진 오브젝트를 더합니다. */
            TickModeMainChainTestComponent* addLink()
            {
                TickModeMainChainTestComponent* pLink = _manager.createGameObject( hashed_string( "BenchLink" ) )->addComponent<TickModeMainChainTestComponent>();
                _listLink.push_back( pLink );
                return pLink;
            }

            /** @brief 플레이를 시작하고 첫 `refresh`(모두 훑기 · 스테이지 짓기)를 잰 값 밖에서 끝냅니다. */
            void beginPlay()
            {
                _manager.beginPlay();
                (void)_manager.getTickRegistry().refresh( _manager );
            }

            /** @brief @p prepare() 뒤 `refresh` 한 번의 평균 비용(ns)입니다. 준비는 시계 밖이다. */
            template <typename TPrepare>
            int64 measureRefresh( TPrepare&& prepare )
            {
                TickRegistry& registry   = _manager.getTickRegistry();
                int64         totalNanos = 0;
                for ( uint32 round = 0; round < kRepeatCount; ++round )
                {
                    prepare( round );
                    const Stopwatch watch;
                    (void)registry.refresh( _manager );
                    totalNanos += watch.getElapsed().toNanoseconds();
                }
                return totalNanos / kRepeatCount;
            }
        };
    };
} // namespace

/**
 * @brief [TickRegistryBenchTest] 모두 다시 훑기(`markAllDirty` — 타입 재바인딩 · 씬 초기화)의 비용입니다. 오브젝트 수와 선행 조건을 가진 오브젝트 비율을 바꾼다.
 */
SW_TEST_CASE( TickRegistryBenchTest, FullRefreshCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal                              = TickRegistryBenchInternal;
    const SceneEngineSubsystems services        = SceneEngineSubsystems::makeFromBoundEngine();
    const uint32                arrObjectCount[] = { 1000, 8000 };
    const uint32                arrFollowerEvery[] = { 0, 10, 2 }; // 0 이면 선행 조건 없음, N 이면 N 개마다 하나가 앞 오브젝트를 기다린다
    for ( const uint32 objectCount : arrObjectCount )
    {
        for ( const uint32 followerEvery : arrFollowerEvery )
        {
            Internal::BenchScene scene{ services };
            uint32               followerCount = 0;
            for ( uint32 index = 0; index < objectCount; ++index )
            {
                TickModeMainChainTestComponent* pLink     = scene.addLink();
                const bool                      bFollower = followerEvery != 0 && index % followerEvery == 1;
                if ( bFollower == false )
                    continue;
                SW_EXPECT_TRUE( ComponentTestAccess::addTickPrerequisite( *pLink, Component::kMainTickID, ComponentTestAccess::getTickHandle( *scene._listLink[index - 1] ), TickPrerequisiteType::OrderOnly ) );
                ++followerCount;
            }
            scene.beginPlay();
            TickRegistry& registry = scene._manager.getTickRegistry();
            const int64   nanos    = scene.measureRefresh( [&registry]( uint32 )
            { registry.markAllDirty(); } );
            SW_LOG_INFO_ID( "TickRegistryBenchTest.RefreshCost", "markAllDirty: %# objects, %# with prerequisites (%# stage items): %# ns per refresh", objectCount, followerCount,
                            TickRegistryTestAccess::getStageItemCount( registry ), nanos );
        }
    }
}

/**
 * @brief [TickRegistryBenchTest] 가리켜진 오브젝트 하나가 바뀌어 스테이지 전체를 다시 짓는 비용입니다. 쓰기를 보는 간선의 사슬(레벨이 사슬 길이만큼)과
 *        리더 여럿을 기다리는 팔로워(레벨 하나)를 잰다.
 */
SW_TEST_CASE( TickRegistryBenchTest, StageRebuildCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal                       = TickRegistryBenchInternal;
    const SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();

    const uint32 arrChainLength[] = { 64, 512, 2048 };
    for ( const uint32 chainLength : arrChainLength )
    {
        Internal::BenchScene scene{ services };
        for ( uint32 index = 0; index < chainLength; ++index )
        {
            TickModeMainChainTestComponent* pLink = scene.addLink();
            if ( index > 0 )
                SW_EXPECT_TRUE( ComponentTestAccess::addTickPrerequisite( *pLink, Component::kMainTickID, ComponentTestAccess::getTickHandle( *scene._listLink[index - 1] ), TickPrerequisiteType::ReadsWrites ) );
        }
        scene.beginPlay();
        TickRegistry& registry = scene._manager.getTickRegistry();
        GameObject*   pHead    = &scene._listLink.front()->getOwner();
        const int64   nanos    = scene.measureRefresh( [&registry, pHead]( uint32 )
        { registry.markObjectDirty( pHead ); } );
        SW_LOG_INFO_ID( "TickRegistryBenchTest.RefreshCost", "rebuild, ReadsWrites chain of %# (%# stages): %# ns per refresh", chainLength,
                        static_cast<uint32>( registry.getStages().size() ), nanos );
    }

    const uint32 arrFollowerCount[] = { 1000, 8000 };
    for ( const uint32 followerCount : arrFollowerCount )
    {
        Internal::BenchScene scene{ services };
        for ( uint32 index = 0; index < Internal::kLeaderCount; ++index )
        {
            (void)scene.addLink();
        }
        for ( uint32 index = 0; index < followerCount; ++index )
        {
            TickModeMainChainTestComponent* pFollower = scene.addLink();
            SW_EXPECT_TRUE( ComponentTestAccess::addTickPrerequisite( *pFollower, Component::kMainTickID, ComponentTestAccess::getTickHandle( *scene._listLink[index % Internal::kLeaderCount] ), TickPrerequisiteType::OrderOnly ) );
        }
        scene.beginPlay();
        TickRegistry& registry = scene._manager.getTickRegistry();
        GameObject*   pLeader  = &scene._listLink.front()->getOwner();
        const int64   nanos    = scene.measureRefresh( [&registry, pLeader]( uint32 )
        { registry.markObjectDirty( pLeader ); } );
        SW_LOG_INFO_ID( "TickRegistryBenchTest.RefreshCost", "rebuild, %# followers on %# leaders: %# ns per refresh", followerCount, Internal::kLeaderCount, nanos );
    }
}

/**
 * @brief [TickRegistryBenchTest] 말단 팔로워 K 개가 바뀌어(스폰 · 컴포넌트 변경) 스테이지에서 빼고 다시 끼우는 비용입니다. 팔로워는 모두 레벨 0 의 한 스테이지에 든다.
 */
SW_TEST_CASE( TickRegistryBenchTest, LeafEditCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal                       = TickRegistryBenchInternal;
    const SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
    const uint32                arrFollowerCount[] = { 1000, 8000 };
    const uint32                arrEditCount[]     = { 1, 64, 1024 };
    for ( const uint32 followerCount : arrFollowerCount )
    {
        Internal::BenchScene scene{ services };
        for ( uint32 index = 0; index < Internal::kLeaderCount; ++index )
        {
            (void)scene.addLink();
        }
        for ( uint32 index = 0; index < followerCount; ++index )
        {
            TickModeMainChainTestComponent* pFollower = scene.addLink();
            SW_EXPECT_TRUE( ComponentTestAccess::addTickPrerequisite( *pFollower, Component::kMainTickID, ComponentTestAccess::getTickHandle( *scene._listLink[index % Internal::kLeaderCount] ), TickPrerequisiteType::OrderOnly ) );
        }
        scene.beginPlay();
        TickRegistry& registry = scene._manager.getTickRegistry();
        for ( const uint32 requestedCount : arrEditCount )
        {
            const uint32 editCount = requestedCount < followerCount ? requestedCount : followerCount; // 같은 팔로워를 두 번 표시하면 한 번만 든다
            // 라운드마다 다른 팔로워를 고른다(앞 라운드가 끼운 자리를 다시 쓰지 않게).
            const int64 nanos = scene.measureRefresh( [&scene, &registry, followerCount, editCount]( uint32 round )
            {
                for ( uint32 edit = 0; edit < editCount; ++edit )
                {
                    const uint32 follower = ( round * editCount + edit ) % followerCount;
                    registry.markObjectDirty( &scene._listLink[Internal::kLeaderCount + follower]->getOwner() );
                }
            } );
            SW_LOG_INFO_ID( "TickRegistryBenchTest.RefreshCost", "leaf edits, %# of %# followers: %# ns per refresh", editCount, followerCount, nanos );
        }
    }
}

SW_TEST_FILE_END()
