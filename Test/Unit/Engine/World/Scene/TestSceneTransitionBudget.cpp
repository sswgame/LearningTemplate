// SceneTransitionBudgetTest — 씬 활성화를 시간 상한으로 여러 번에 나눠도 시작 차례와 결과가 한 번에 한 것과 같고, 다 끝나야 전환이 끝난다(가짜 시계, nogpu).
#include "pch.h"

#include "Core/Time/IClock.h"

#include "Framework/TestCaseRegistration.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)와 엔진 설정을 직접 쓴다
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

namespace sw
{
    /** @brief `SlowStartTestComponent` 가 미는 가짜 시계와 남기는 기록입니다. 씬 로드가 컴포넌트를 만들어 테스트가 넘길 자리가 없다. */
    struct SlowStartTestLog
    {
        static inline ManualClock    s_clock{ MonotonicMilliseconds{ 0 } };
        static inline Duration       s_cost{}; ///< 시작 한 번 · 조각 하나가 쓰는 시간
        static inline vector<string> s_listEvent;

        static void reset( Duration cost )
        {
            s_cost = cost;
            s_listEvent.clear();
        }
        static void spend( const GameObject& owner, const utf8* pWhat )
        {
            s_listEvent.push_back( string{ owner.getName().c_str() } + pWhat );
            s_clock.advance( s_cost );
        }
    };

    /** @brief 시작에 시간이 걸리고, 시작 뒤에 조각(오브젝트 하나씩)을 나눠 세우는 컴포넌트입니다(허브 입구 스포너의 대역). */
    REFLECT( HideInMenu )
    struct SlowStartTestComponent : public Component
    {
        REFLECT_BODY();
        PROPERTY()
        int32 _pieceCount = 0;
        PROPERTY( NoSave )
        int32 _leftPieceCount = 0;

        explicit SlowStartTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onBeginPlay() override
        {
            Component::onBeginPlay();
            _leftPieceCount = _pieceCount;
            SlowStartTestLog::spend( getOwner(), ":begin" );
        }
        [[nodiscard]] bool continueBeginPlay() override
        {
            if ( _leftPieceCount == 0 )
                return true;
            --_leftPieceCount;
            SlowStartTestLog::spend( getOwner(), ":piece" );
            (void)findMutableManager()->createGameObject( hashed_string( "Piece" ) )->addComponent<SlowStartTestComponent>();
            return _leftPieceCount == 0;
        }
        void onEndPlay() override
        {
            SlowStartTestLog::s_listEvent.push_back( string{ getOwner().getName().c_str() } + ":end" );
            Component::onEndPlay();
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestSceneTransitionBudget )

using namespace sw;

namespace
{
    struct SceneTransitionBudgetTestUtil
    {
        static constexpr uint32 kMaxCallCount = 100; ///< 나아가지 않는 결함이 테스트를 매달지 않게 하는 상한

        /** @brief A(조각 둘) · B · C(조각 하나)를 세웁니다. 시작 셋 · 조각 셋 · 조각의 시작 셋으로 기록은 아홉 줄이다. */
        static void populate( GameObjectManager& manager )
        {
            manager.createGameObject( hashed_string( "A" ) )->addComponent<SlowStartTestComponent>()->_pieceCount = 2;
            (void)manager.createGameObject( hashed_string( "B" ) )->addComponent<SlowStartTestComponent>();
            manager.createGameObject( hashed_string( "C" ) )->addComponent<SlowStartTestComponent>()->_pieceCount = 1;
            manager.mergePendingAdds();
        }

        static FrameTimeBudget makeStartedBudget( int64 microseconds )
        {
            FrameTimeBudget budget = FrameTimeBudget::fromMicroseconds( microseconds, SlowStartTestLog::s_clock );
            budget.start();
            return budget;
        }

        /** @brief 새 월드를 프레임마다 @p budgetMicroseconds 로 끝까지 시작하고 부른 수를 돌려줍니다. 기록은 `SlowStartTestLog` 에 남는다. */
        static uint32 startWorld( int64 budgetMicroseconds )
        {
            SlowStartTestLog::reset( Duration::fromMilliseconds( 3 ) );
            GameObjectManager manager;
            populate( manager );
            uint32 callCount = 1;
            while ( manager.beginPlay( makeStartedBudget( budgetMicroseconds ) ) == false && callCount < kMaxCallCount )
            {
                ++callCount;
            }
            const vector<string> listStarted = SlowStartTestLog::s_listEvent; // 매니저가 내려가며 남기는 끝 기록은 뺀다
            manager.endPlay();
            SlowStartTestLog::s_listEvent = listStarted;
            return callCount;
        }

        /** @brief `populate` 의 월드를 담은 씬 파일을 쓰고 id 를 돌려줍니다. 활성 씬은 빈 씬이 된다. */
        static string writeScene( SceneSubsystem& sceneManager, const test::ScopedScratchDomain& domain )
        {
            Scene* const pAuthored = sceneManager.createEmptyActiveScene( "Slow" );
            populate( *pAuthored->getObjectManager() );
            SW_EXPECT_TRUE( sceneManager.saveActiveSceneCopy( domain.makeDiskPath( "slow.scene.xml" ) ) );
            SW_EXPECT_NOT_NULL( sceneManager.createEmptyActiveScene( "Away" ) );
            // 시작 하나가 설정의 상한을 다 쓴다 — 값을 고쳐도 나뉜다.
            SlowStartTestLog::reset( Duration::fromMicroseconds( engine::EngineScopeUtil::getSubsystem<EngineConfig>()._sceneTransition._activationBudgetMicroseconds ) );
            return test::ScopedScratchDomain::makeID( "slow.scene.xml" ).str();
        }
    };
    using Util = SceneTransitionBudgetTestUtil;
} // namespace

/**
 * @brief [SceneTransitionBudgetTest] 월드 시작을 시간 상한으로 나누면 여러 번에 끝나고, 시작 차례는 한 번에 한 것과 같다. 결정적 실행은 나누지 않는다
 * @details 한 번에 3 ms 가 드는 일 아홉을 5 ms 씩 하면 두 개마다 끊겨 다섯 번이다. 변이: 끊긴 컴포넌트의 남은 조각을 뒤로 미루면(대기열 끝) 차례가 달라져 진다.
 */
SW_TEST_CASE( SceneTransitionBudgetTest, SlicedStartKeepsTheOrderOfAFullStart )
{
    const test::ScopedDeterministicRunPolicy wallClock{ false };
    SW_EXPECT_EQUAL( 1u, Util::startWorld( 0 ) );
    const vector<string> listFull = SlowStartTestLog::s_listEvent;
    SW_REQUIRE_EQUAL( size_t{ 9 }, listFull.size() );
    SW_EXPECT_EQUAL( string( "A:begin" ), listFull[0] );
    SW_EXPECT_EQUAL( string( "A:piece" ), listFull[2] ); // B 는 A 의 조각이 다 선 뒤에 시작한다
    SW_EXPECT_EQUAL( string( "B:begin" ), listFull[3] );

    SW_EXPECT_EQUAL( 5u, Util::startWorld( 5000 ) );
    SW_EXPECT_TRUE( SlowStartTestLog::s_listEvent == listFull );

    SW_EXPECT_EQUAL( 7u, Util::startWorld( 1 ) ); // 상한이 일 하나보다 짧아도 부를 때마다 하나는 나아간다(A · C 는 시작한 호출에서 첫 조각까지 한다)
    SW_EXPECT_TRUE( SlowStartTestLog::s_listEvent == listFull );

    const test::ScopedDeterministicRunPolicy deterministic{ true };
    SW_EXPECT_EQUAL( 1u, Util::startWorld( 5000 ) );
    SW_EXPECT_TRUE( SlowStartTestLog::s_listEvent == listFull );
}

/** @brief [SceneTransitionBudgetTest] 나누는 중에 플레이를 끝내면 시작한 것만 끝나고, 다시 시작하면 처음부터 모두 시작한다 */
SW_TEST_CASE( SceneTransitionBudgetTest, EndPlayDiscardsTheRestOfASlicedStart )
{
    const test::ScopedDeterministicRunPolicy wallClock{ false };
    SlowStartTestLog::reset( Duration::fromMilliseconds( 3 ) );
    GameObjectManager manager;
    Util::populate( manager );
    SW_REQUIRE_FALSE( manager.beginPlay( Util::makeStartedBudget( 5000 ) ) );
    SW_EXPECT_TRUE( manager.hasBegunPlay() );
    manager.endPlay();
    SW_EXPECT_TRUE( ( SlowStartTestLog::s_listEvent == vector<string>{ "A:begin", "A:piece", "A:end" } ) );

    SlowStartTestLog::s_listEvent.clear();
    manager.beginPlay();
    SW_REQUIRE_FALSE( SlowStartTestLog::s_listEvent.empty() );
    SW_EXPECT_EQUAL( string( "A:begin" ), SlowStartTestLog::s_listEvent[0] );
    SW_EXPECT_EQUAL( size_t{ 10 }, SlowStartTestLog::s_listEvent.size() ); // 앞에서 세운 조각 하나가 더 있다
}

/** @brief [SceneTransitionBudgetTest] 씬 전환을 나누면 컴포넌트가 다 시작할 때까지 답 · 씬 세대 · 이전 씬이 그대로이고 전환 중이며, 끝난 결과는 한 번에 바꾼 것과 같다 */
SW_TEST_CASE( SceneTransitionBudgetTest, TransitionEndsAfterEverythingStarted )
{
    const test::ScopedScratchDomain domain;
    SceneSubsystem                  sceneManager;
    const string                    path = Util::writeScene( sceneManager, domain );
    sceneManager.setScenePlaying( true );

    vector<string> listFull;
    {
        const test::ScopedDeterministicRunPolicy deterministic{ true };
        const TaskFuture<SceneHandle>            travel = sceneManager.loadSceneAsync( path, SceneLoadType::Travel );
        sceneManager.waitForPendingLoad();
        sceneManager.updateTransitions( SlowStartTestLog::s_clock );
        SW_REQUIRE_TRUE( travel.isReady() );
        SW_EXPECT_FALSE( sceneManager.isTransitioning() );
        listFull = SlowStartTestLog::s_listEvent;
        SW_REQUIRE_EQUAL( size_t{ 9 }, listFull.size() );
        SW_REQUIRE_NOT_NULL( sceneManager.createEmptyActiveScene( "Away" ) );
    }

    const test::ScopedDeterministicRunPolicy wallClock{ false };
    SlowStartTestLog::s_listEvent.clear();
    const uint64                  generation = sceneManager.getSceneGeneration();
    const TaskFuture<SceneHandle> travel     = sceneManager.loadSceneAsync( path, SceneLoadType::Travel );
    sceneManager.waitForPendingLoad();
    uint32 callCount = 0;
    while ( travel.isReady() == false && callCount < Util::kMaxCallCount )
    {
        SW_EXPECT_TRUE( sceneManager.isTransitioning() );
        SW_EXPECT_EQUAL( generation, sceneManager.getSceneGeneration() );
        sceneManager.updateTransitions( SlowStartTestLog::s_clock );
        ++callCount;
    }
    SW_REQUIRE_TRUE( travel.isReady() );
    SW_EXPECT_TRUE( callCount > 1u );
    SW_EXPECT_TRUE( SlowStartTestLog::s_listEvent == listFull );
    SW_EXPECT_FALSE( sceneManager.isTransitioning() );
    SW_EXPECT_EQUAL( generation + 1, sceneManager.getSceneGeneration() );
    SW_EXPECT_EQUAL( size_t{ 1 }, sceneManager.getLoadedScenes().size() ); // 이전 씬은 내려갔다
    SW_EXPECT_TRUE( sceneManager.readLoadProgress( travel ) == SceneLoadProgress::Active );
    sceneManager.setScenePlaying( false );
}

/** @brief [SceneTransitionBudgetTest] 나누는 중에 플레이를 끄면 전환을 마저 끝낸 뒤 끄고, 씬을 모두 닫으면 요청의 답이 빈 핸들로 끝난다 */
SW_TEST_CASE( SceneTransitionBudgetTest, InterruptedTransitionAnswersItsRequest )
{
    const test::ScopedDeterministicRunPolicy wallClock{ false };
    const test::ScopedScratchDomain          domain;
    SceneSubsystem                           sceneManager;
    const string                             path        = Util::writeScene( sceneManager, domain );
    const auto                               beginTravel = [&]()
    {
        const TaskFuture<SceneHandle> travel = sceneManager.loadSceneAsync( path, SceneLoadType::Travel );
        sceneManager.waitForPendingLoad();
        sceneManager.updateTransitions( SlowStartTestLog::s_clock );
        SW_EXPECT_FALSE( travel.isReady() );
        return travel;
    };

    sceneManager.setScenePlaying( true );
    const TaskFuture<SceneHandle> finished = beginTravel();
    sceneManager.setScenePlaying( false );
    SW_EXPECT_TRUE( sceneManager.readLoadProgress( finished ) == SceneLoadProgress::Active );
    SW_EXPECT_FALSE( sceneManager.isTransitioning() );
    SW_EXPECT_FALSE( sceneManager.findActiveObjectManager()->hasBegunPlay() );

    sceneManager.setScenePlaying( true );
    const TaskFuture<SceneHandle> closed = beginTravel();
    sceneManager.closeLoadedScenes();
    SW_REQUIRE_TRUE( closed.isReady() );
    SW_EXPECT_FALSE( closed.get().isValid() );
    SW_EXPECT_FALSE( sceneManager.isTransitioning() );
    SW_EXPECT_TRUE( sceneManager.getLoadedScenes().empty() );
    sceneManager.setScenePlaying( false );
}

SW_TEST_FILE_END()

#include "TestSceneTransitionBudget.cpp.gen.inl"
