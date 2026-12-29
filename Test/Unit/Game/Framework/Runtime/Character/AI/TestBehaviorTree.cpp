#include "pch.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Navigation/INavMover.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/AI/BehaviorTree.h"
#include "Game/Framework/Runtime/Character/AI/Blackboard.h"

#include "Framework/TestCaseRegistration.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestBehaviorTree )

using namespace sw;

namespace
{
    /** @brief 작업이 돌려줄 값과 불린 기록입니다. 러너가 행위자로 넘깁니다. */
    struct BehaviorTestState
    {
        ActionResult _arrResult[32]{};
        uint32       _arrTick[32]{};
        uint32       _arrStart[32]{};
        uint32       _arrAbort[32]{};

        static ActionResult run( BehaviorContext& context )
        {
            BehaviorTestState& testState = *static_cast<BehaviorTestState*>( context._pOwner );
            const int32    index = context._nodeIndex;
            if ( context._bAborted != SW_FALSE )
            {
                ++testState._arrAbort[index];
                return ActionResult::Failed;
            }
            ++testState._arrTick[index];
            if ( context._bJustStarted != SW_FALSE )
                ++testState._arrStart[index];
            return testState._arrResult[index];
        }
    };

    constexpr BlackboardKey<float32> kHpKey{ "Hp" };
    constexpr BlackboardKey<bool>    kEnemyKey{ "Enemy" };
    constexpr BlackboardKey<float3>  kGoalKey{ "Goal" };
    constexpr BlackboardKey<float3>  kChaseKey{ "Chase" };
    constexpr BlackboardKey<float3>  kPatrolKey{ "Patrol" };
    constexpr BlackboardKey<bool>    kMissingKey{ "Missing" }; ///< 블랙보드가 선언하지 않는 키

    /** @brief 트리 하나와 그 러너입니다. 블랙보드는 테스트 키를 모두 선언해 둔다. */
    struct BehaviorFixture
    {
        BehaviorTree       _tree;
        BehaviorTreeRunner _runner;
        Blackboard         _blackboard;
        BehaviorTestState      _testState;

        BehaviorFixture() { _blackboard.declare( kHpKey, kEnemyKey, kGoalKey, kChaseKey, kPatrolKey ); }

        void         populate() { _runner.initialize( &_tree ); }
        ActionResult tick( float32 deltaTime = 0.1f ) { return _runner.tick( _blackboard, &_testState, deltaTime ); }
        int32        addAction( int32 parent, ActionResult result, const utf8* pName = "Action" )
        {
            const int32 index                               = _tree.addAction( parent, pName, &BehaviorTestState::run ).value();
            _testState._arrResult[static_cast<size_t>( index )] = result;
            return index;
        }
    };

    /** @brief 이동 인터페이스 흉내입니다. 시킨 일을 기록합니다. */
    class FakeMover final : public INavMover
    {
    public:
        NavMoveStatus _status{ NavMoveStatus::Idle };
        float3        _destination{};
        uint32        _moveCount{ 0 };
        uint32        _stopCount{ 0 };
        uint8         _bRefuse : 1;

        FakeMover()
            : _bRefuse{ SW_FALSE }
        {
        }

        bool moveTo( const float3& destination ) override
        {
            ++_moveCount;
            _destination = destination;
            _status      = NavMoveStatus::Moving;
            return _bRefuse == SW_FALSE;
        }
        void stopMoving() override
        {
            ++_stopCount;
            _status = NavMoveStatus::Idle;
        }
        NavMoveStatus getMoveStatus() const override { return _status; }
        float3        getMoveVelocity() const override { return float3{}; }
        float3        getMovePosition() const override { return float3{}; }
    };
} // namespace

// ---------------------------------------------------------------------- 트리 만들기

SW_TEST_CASE( BehaviorTreeTest, BuildingRefusesASecondRootAndUnknownParents )
{
    BehaviorTree tree;
    const int32  root = tree.addSequence( nullopt ).value();
    SW_EXPECT_EQUAL( 0, root );
    SW_EXPECT_FALSE( tree.addSelector( nullopt ).has_value() );
    SW_EXPECT_FALSE( tree.addTimedNode( 99, BehaviorNodeType::Wait, sw::Duration::fromSeconds( 1 ) ).has_value() );
    SW_EXPECT_FALSE( tree.addTimedNode( root, BehaviorNodeType::Sequence, sw::Duration::fromSeconds( 1 ) ).has_value() ); // 시간 칸이 없는 종류
    SW_EXPECT_EQUAL( 1, tree.getNodeCount() );
}

SW_TEST_CASE( BehaviorTreeTest, ValidityChecksEveryNodeShape )
{
    BehaviorTree empty;
    SW_EXPECT_FALSE( empty.isValid() );

    BehaviorTree noChildren;
    (void)noChildren.addSequence( nullopt );
    SW_EXPECT_FALSE( noChildren.isValid() );

    BehaviorTree noAction;
    (void)noAction.addAction( nullopt, "A", nullptr );
    SW_EXPECT_FALSE( noAction.isValid() );

    BehaviorTree bareDecorator;
    (void)bareDecorator.addInverter( nullopt );
    SW_EXPECT_FALSE( bareDecorator.isValid() );

    BehaviorTree twoUnderDecorator;
    const int32  inverter = twoUnderDecorator.addInverter( nullopt ).value();
    (void)twoUnderDecorator.addTimedNode( inverter, BehaviorNodeType::Wait,sw::Duration::fromSeconds( 1 ) );
    SW_EXPECT_TRUE( twoUnderDecorator.isValid() );
    (void)twoUnderDecorator.addTimedNode( inverter, BehaviorNodeType::Wait,sw::Duration::fromSeconds( 1 ) );
    SW_EXPECT_FALSE( twoUnderDecorator.isValid() );

    BehaviorTree childUnderLeaf;
    const int32  wait = childUnderLeaf.addTimedNode( nullopt, BehaviorNodeType::Wait, sw::Duration::fromSeconds( 1 ) ).value();
    (void)childUnderLeaf.addTimedNode( wait, BehaviorNodeType::Wait,sw::Duration::fromSeconds( 1 ) );
    SW_EXPECT_FALSE( childUnderLeaf.isValid() );

    BehaviorTree moveWithoutKey;
    (void)moveWithoutKey.addMoveTo( nullopt, hashed_string{} );
    SW_EXPECT_FALSE( moveWithoutKey.isValid() );
}

SW_TEST_CASE( BehaviorTreeTest, NoTreeFails )
{
    BehaviorTreeRunner runner;
    Blackboard         blackboard;
    SW_EXPECT_TRUE( runner.tick( blackboard, nullptr, 0.1f ) == ActionResult::Failed );
    SW_EXPECT_TRUE( string_view( runner.getActiveLeafName() ).empty() );
    runner.reset(); // 트리가 없어도 괜찮다
}

// ---------------------------------------------------------------------- 합성 노드

SW_TEST_CASE( BehaviorTreeTest, SequenceStopsAtTheFirstFailure )
{
    BehaviorFixture fixture;
    const int32     root = fixture._tree.addSequence( nullopt ).value();
    const int32     a    = fixture.addAction( root, ActionResult::Succeeded );
    const int32     b    = fixture.addAction( root, ActionResult::Failed );
    const int32     c    = fixture.addAction( root, ActionResult::Succeeded );
    fixture.populate();
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Failed );
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrTick[a] );
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrTick[b] );
    SW_EXPECT_EQUAL( 0u, fixture._testState._arrTick[c] );
}

// 돌던 자식부터 이어 돈다 — 앞의 성공한 자식을 다시 부르지 않는다.
SW_TEST_CASE( BehaviorTreeTest, SequenceResumesAtTheRunningChild )
{
    BehaviorFixture fixture;
    const int32     root = fixture._tree.addSequence( nullopt ).value();
    const int32     a    = fixture.addAction( root, ActionResult::Succeeded );
    const int32     b    = fixture.addAction( root, ActionResult::Running );
    fixture.populate();
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrTick[a] );
    SW_EXPECT_EQUAL( 2u, fixture._testState._arrTick[b] );
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrStart[b] ); // 처음 한 번만 시작이다
    SW_EXPECT_TRUE( fixture._runner.getActiveLeaf() == b );

    fixture._testState._arrResult[b] = ActionResult::Succeeded;
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Succeeded );
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Succeeded ); // 끝나면 처음부터 다시 돈다
    SW_EXPECT_EQUAL( 2u, fixture._testState._arrTick[a] );
    SW_EXPECT_EQUAL( 2u, fixture._testState._arrStart[b] );
}

SW_TEST_CASE( BehaviorTreeTest, SelectorTakesTheFirstThatDoesNotFail )
{
    BehaviorFixture fixture;
    const int32     root = fixture._tree.addSelector( nullopt ).value();
    const int32     a    = fixture.addAction( root, ActionResult::Failed );
    const int32     b    = fixture.addAction( root, ActionResult::Succeeded );
    const int32     c    = fixture.addAction( root, ActionResult::Succeeded );
    fixture.populate();
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Succeeded );
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrTick[a] );
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrTick[b] );
    SW_EXPECT_EQUAL( 0u, fixture._testState._arrTick[c] );

    fixture._testState._arrResult[b] = ActionResult::Failed;
    fixture._testState._arrResult[c] = ActionResult::Failed;
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Failed ); // 모두 실패하면 실패다
}

// 보통 셀렉터는 돌던 자식을 이어 돌리고 앞 자식을 다시 보지 않는다.
SW_TEST_CASE( BehaviorTreeTest, PlainSelectorKeepsItsRunningChild )
{
    BehaviorFixture fixture;
    const int32     root = fixture._tree.addSelector( nullopt ).value();
    const int32     a    = fixture.addAction( root, ActionResult::Failed );
    const int32     b    = fixture.addAction( root, ActionResult::Running );
    fixture.populate();
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );
    fixture._testState._arrResult[a] = ActionResult::Succeeded;
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrTick[a] );
    SW_EXPECT_EQUAL( 0u, fixture._testState._arrAbort[b] );
}

// 반응 셀렉터는 매 틱 앞부터 다시 보고, 앞 자식이 살아나면 돌던 자식을 중단한다.
SW_TEST_CASE( BehaviorTreeTest, ReactiveSelectorPreemptsWithAnAbort )
{
    BehaviorFixture fixture;
    const int32     root = fixture._tree.addSelector( nullopt, "Root", true ).value();
    const int32     a    = fixture.addAction( root, ActionResult::Failed, "High" );
    const int32     b    = fixture.addAction( root, ActionResult::Running, "Low" );
    fixture.populate();
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );
    SW_EXPECT_TRUE( string_view( fixture._runner.getActiveLeafName() ) == "Low" );
    fixture.tick();
    SW_EXPECT_EQUAL( 2u, fixture._testState._arrTick[a] );  // 앞 자식을 매번 본다
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrStart[b] ); // 돌던 자식은 다시 시작하지 않는다

    fixture._testState._arrResult[a] = ActionResult::Running;
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrAbort[b] );
    SW_EXPECT_TRUE( string_view( fixture._runner.getActiveLeafName() ) == "High" );
    SW_EXPECT_FALSE( fixture._runner.isNodeActive( b ) );
}

// ---------------------------------------------------------------------- 장식

SW_TEST_CASE( BehaviorTreeTest, InverterAndForceSuccessKeepRunning )
{
    BehaviorFixture fixture;
    const int32     root = fixture._tree.addInverter( nullopt ).value();
    const int32     a    = fixture.addAction( root, ActionResult::Succeeded );
    fixture.populate();
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Failed );
    fixture._testState._arrResult[a] = ActionResult::Failed;
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Succeeded );
    fixture._testState._arrResult[a] = ActionResult::Running;
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );

    BehaviorFixture force;
    const int32     forceRoot = force._tree.addForceSuccess( nullopt ).value();
    const int32     b         = force.addAction( forceRoot, ActionResult::Failed );
    force.populate();
    SW_EXPECT_TRUE( force.tick() == ActionResult::Succeeded );
    force._testState._arrResult[b] = ActionResult::Running;
    SW_EXPECT_TRUE( force.tick() == ActionResult::Running );
}

// 한 틱에 한 번만 돈다 — 바로 끝나는 자식이 한 틱 안에서 끝없이 돌지 않는다.
SW_TEST_CASE( BehaviorTreeTest, RepeatRunsOncePerTickUpToItsCount )
{
    BehaviorFixture fixture;
    const int32     root = fixture._tree.addRepeat( nullopt, 3 ).value();
    const int32     a    = fixture.addAction( root, ActionResult::Succeeded );
    fixture.populate();
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrTick[a] );
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Succeeded );
    SW_EXPECT_EQUAL( 3u, fixture._testState._arrStart[a] );
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running ); // 끝나면 수를 다시 센다
}

SW_TEST_CASE( BehaviorTreeTest, RepeatForeverEndsOnlyOnFailure )
{
    BehaviorFixture fixture;
    const int32     root = fixture._tree.addRepeat( nullopt, 0 ).value();
    const int32     a    = fixture.addAction( root, ActionResult::Succeeded );
    fixture.populate();
    for ( int32 index = 0; index < 5; ++index )
    {
        SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );
    }
    fixture._testState._arrResult[a] = ActionResult::Failed;
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Failed );
}

/** @brief [BehaviorTreeTest] 시간이 멈춘 틱은 확률 조건의 차례를 넘기지 않는다 — 결함이면 로딩 · 일시 정지 길이에 따라 AI 의 선택이 갈린다 */
SW_TEST_CASE( BehaviorTreeTest, PausedTicksDoNotAdvanceChance )
{
    ConditionExpr chance;

    BehaviorFixture plain;
    BehaviorFixture paused;
    SW_REQUIRE_TRUE( ConditionExpr::compile( "chance(0.5)", "test", chance, ConditionNameResolver::none() ) );
    SW_REQUIRE_TRUE( plain._tree.addCondition( nullopt, "Chance", chance ).has_value() );
    SW_REQUIRE_TRUE( paused._tree.addCondition( nullopt, "Chance", chance ).has_value() );
    plain.populate();
    paused.populate();
    uint32 successCount = 0;
    for ( uint32 step = 0; step < 32; ++step )
    {
        for ( uint32 pausedTick = 0; pausedTick < step % 4; ++pausedTick )
        {
            (void)paused.tick( 0.0f );
        }
        const ActionResult expected = plain.tick();
        SW_EXPECT_TRUE( paused.tick() == expected );
        successCount += expected == ActionResult::Succeeded ? 1u : 0u;
    }
    SW_EXPECT_TRUE( 0 < successCount && successCount < 32 ); // 굴림이 실제로 갈린다
}

SW_TEST_CASE( BehaviorTreeTest, CooldownFailsUntilItsTimePassed )
{
    BehaviorFixture fixture;
    const int32     root = fixture._tree.addTimedNode( nullopt, BehaviorNodeType::Cooldown,sw::Duration::fromSeconds( 1 ) ).value();
    const int32     a    = fixture.addAction( root, ActionResult::Succeeded );
    fixture.populate();
    SW_EXPECT_TRUE( fixture.tick( 0.1f ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( fixture.tick( 0.5f ) == ActionResult::Failed );
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrTick[a] );
    SW_EXPECT_TRUE( fixture.tick( 0.6f ) == ActionResult::Succeeded );
    SW_EXPECT_EQUAL( 2u, fixture._testState._arrTick[a] );

    // 도는 동안에는 쿨다운이 시작되지 않는다.
    fixture._testState._arrResult[a] = ActionResult::Running;
    fixture._runner.reset();
    SW_EXPECT_TRUE( fixture.tick( 2.0f ) == ActionResult::Running );
    SW_EXPECT_TRUE( fixture.tick( 2.0f ) == ActionResult::Running );
}

SW_TEST_CASE( BehaviorTreeTest, TimeLimitAbortsTheChildAndFails )
{
    BehaviorFixture fixture;
    const int32     root = fixture._tree.addTimedNode( nullopt, BehaviorNodeType::TimeLimit,sw::Duration::fromSeconds( 1 ) ).value();
    const int32     a    = fixture.addAction( root, ActionResult::Running );
    fixture.populate();
    SW_EXPECT_TRUE( fixture.tick( 0.6f ) == ActionResult::Running );
    SW_EXPECT_TRUE( fixture.tick( 0.6f ) == ActionResult::Failed );
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrAbort[a] );
    SW_EXPECT_TRUE( fixture.tick( 0.6f ) == ActionResult::Running ); // 다음 번은 시간을 새로 잰다
    SW_EXPECT_EQUAL( 2u, fixture._testState._arrStart[a] );
}

// ---------------------------------------------------------------------- 블랙보드 조건

SW_TEST_CASE( BehaviorTreeTest, BlackboardComparisonsNeedAValue )
{
    Blackboard      blackboard;
    GameplayContext world;
    blackboard.declare( kHpKey );
    world.set<BlackboardContextKey>( &blackboard );

    const auto check = [&]( CompareOp compare )
    {
        BehaviorTree tree;
        const int32  root  = tree.addSelector( nullopt, "Root" ).value();
        const int32  index = tree.addBlackboardCondition( root, kHpKey, compare, 5.0f ).value();
        return tree.getNode( index )._condition.evaluate( world );
    };
    const auto evaluatePresence = [&]( bool bSet )
    {
        BehaviorTree tree;
        const int32  root  = tree.addSelector( nullopt, "Root" ).value();
        const int32  index = tree.addBlackboardPresence( root, kHpKey, bSet ).value();
        return tree.getNode( index )._condition.evaluate( world );
    };
    SW_EXPECT_FALSE( evaluatePresence( true ) );
    SW_EXPECT_TRUE( evaluatePresence( false ) );
    SW_EXPECT_FALSE( check( CompareOp::Less ) ); // 없는 키를 0 으로 보지 않는다
    SW_EXPECT_FALSE( check( CompareOp::NotEqual ) );

    blackboard.set( kHpKey, 5.0f );
    SW_EXPECT_TRUE( evaluatePresence( true ) );
    SW_EXPECT_TRUE( check( CompareOp::Equal ) );
    SW_EXPECT_FALSE( check( CompareOp::NotEqual ) );
    SW_EXPECT_TRUE( check( CompareOp::LessEqual ) );
    SW_EXPECT_TRUE( check( CompareOp::GreaterEqual ) );
    SW_EXPECT_FALSE( check( CompareOp::Less ) );
    SW_EXPECT_FALSE( check( CompareOp::Greater ) );

    blackboard.set( kHpKey, 9.0f );
    SW_EXPECT_TRUE( check( CompareOp::Greater ) );
    blackboard.clearValue( kHpKey );
    SW_EXPECT_TRUE( evaluatePresence( false ) );
}

SW_TEST_CASE( BehaviorTreeTest, ConditionGuardsItsChildWithoutAbortMode )
{
    BehaviorFixture fixture;
    const int32     root = fixture._tree.addBlackboardPresence( nullopt, kEnemyKey, true ).value();
    const int32     a    = fixture.addAction( root, ActionResult::Running );
    fixture.populate();
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Failed );
    SW_EXPECT_EQUAL( 0u, fixture._testState._arrTick[a] );

    fixture._blackboard.set( kEnemyKey, true );
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );
    fixture._blackboard.clearValue( kEnemyKey );
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running ); // 관찰하지 않으면 시작할 때만 본다
    SW_EXPECT_EQUAL( 0u, fixture._testState._arrAbort[a] );
}

SW_TEST_CASE( BehaviorTreeTest, SelfAbortStopsTheChildWhenTheConditionBreaks )
{
    BehaviorFixture fixture;
    const int32     root = fixture._tree.addBlackboardPresence( nullopt, kEnemyKey, true, BehaviorAbortMode::Self ).value();
    const int32     a    = fixture.addAction( root, ActionResult::Running );
    fixture.populate();
    fixture._blackboard.set( kEnemyKey, true );
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );
    fixture._blackboard.clearValue( kEnemyKey );
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Failed );
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrAbort[a] );
}

// 앞 가지의 조건이 참이 되면 도는 뒤 가지를 중단하고 앞 가지를 고른다.
SW_TEST_CASE( BehaviorTreeTest, LowerPriorityAbortLetsAHigherBranchIn )
{
    BehaviorFixture fixture;
    const int32     root  = fixture._tree.addSelector( nullopt ).value();
    const int32     guard = fixture._tree.addBlackboardPresence( root, kEnemyKey, true, BehaviorAbortMode::LowerPriority ).value();
    const int32     fight = fixture.addAction( guard, ActionResult::Running, "Fight" );
    const int32     walk  = fixture.addAction( root, ActionResult::Running, "Walk" );
    fixture.populate();
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );
    SW_EXPECT_TRUE( string_view( fixture._runner.getActiveLeafName() ) == "Walk" );
    fixture.tick();
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrStart[walk] );

    fixture._blackboard.set( kEnemyKey, true );
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrAbort[walk] );
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrStart[fight] );
    SW_EXPECT_TRUE( string_view( fixture._runner.getActiveLeafName() ) == "Fight" );
}

// 바로 끝나는 작업을 되풀이하는 뒤 가지는 도는 잎이 없다 — 그래도 앞 가지의 조건이 참이 되면 멈춘다.
SW_TEST_CASE( BehaviorTreeTest, LowerPriorityAbortStopsARepeatOfInstantTasks )
{
    BehaviorFixture fixture;
    const int32     root   = fixture._tree.addSelector( nullopt ).value();
    const int32     guard  = fixture._tree.addBlackboardPresence( root, kEnemyKey, true, BehaviorAbortMode::Both ).value();
    const int32     fight  = fixture.addAction( guard, ActionResult::Running, "Fight" );
    const int32     repeat = fixture._tree.addRepeat( root, 0 ).value();
    const int32     patrol = fixture.addAction( repeat, ActionResult::Succeeded, "Patrol" );
    fixture.populate();
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrTick[patrol] );

    fixture._blackboard.set( kEnemyKey, true );
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrStart[fight] );
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrTick[patrol] );
    SW_EXPECT_FALSE( fixture._runner.isNodeActive( repeat ) );
}

SW_TEST_CASE( BehaviorTreeTest, ResetAbortsWhatIsRunning )
{
    BehaviorFixture fixture;
    const int32     root = fixture._tree.addSequence( nullopt ).value();
    const int32     a    = fixture.addAction( root, ActionResult::Succeeded );
    const int32     b    = fixture.addAction( root, ActionResult::Running );
    fixture.populate();
    fixture.tick();
    fixture._runner.reset();
    SW_EXPECT_EQUAL( 1u, fixture._testState._arrAbort[b] );
    SW_EXPECT_FALSE( fixture._runner.getActiveLeaf().has_value() );
    fixture.tick();
    SW_EXPECT_EQUAL( 2u, fixture._testState._arrTick[a] ); // 처음부터 다시 돈다
}

SW_TEST_CASE( BehaviorTreeTest, WaitLastsItsSeconds )
{
    BehaviorFixture fixture;
    (void)fixture._tree.addTimedNode( nullopt, BehaviorNodeType::Wait,sw::Duration::fromSeconds( 1 ) );
    fixture.populate();
    SW_EXPECT_TRUE( fixture.tick( 0.6f ) == ActionResult::Running );
    SW_EXPECT_TRUE( fixture._runner.getActiveLeaf() == 0 );
    SW_EXPECT_TRUE( fixture.tick( 0.6f ) == ActionResult::Succeeded );
    SW_EXPECT_TRUE( fixture.tick( 0.6f ) == ActionResult::Running ); // 새로 잰다
}

// 실행 중 진행(대기 타이머 · 시간 제한 · 도는 작업)은 러너 상태 칸에 있다. 작업은 상태 없는 함수라 다시 세울 객체가 없다.
SW_TEST_CASE( BehaviorTreeTest, StateRoundTripContinuesTheRunningBranch )
{
    BehaviorFixture source;
    BehaviorFixture target;
    for ( BehaviorFixture* pRig : { &source, &target } )
    {
        const int32 root = pRig->_tree.addSequence( nullopt ).value();
        (void)pRig->_tree.addTimedNode( root, BehaviorNodeType::Wait,sw::Duration::fromSeconds( 0.5f ) );
        const int32 limit = pRig->_tree.addTimedNode( root, BehaviorNodeType::TimeLimit,sw::Duration::fromSeconds( 0.3f ) ).value();
        (void)pRig->addAction( limit, ActionResult::Running );
        pRig->populate();
    }
    const int32 action = 3;
    for ( int32 step = 0; step < 4; ++step )
    {
        (void)source.tick( 0.1f ); // 대기 도중(0.4 초)에 뜬다
    }

    BehaviorTreeRunnerState captured;
    source._runner.captureState( captured );
    Archive written;
    {
        StateIO io( written );
        captured.serializeState( io );
    }
    BehaviorTreeRunnerState read;
    Archive                 reading( written.getData(), written.getSize() );
    StateIO                 io( reading );
    read.serializeState( io );
    io.end();
    SW_REQUIRE_TRUE( io.isOk() );
    SW_REQUIRE_TRUE( target._runner.restoreState( read ) );

    for ( int32 step = 0; step < 10; ++step )
    {
        SW_EXPECT_TRUE( source.tick( 0.1f ) == target.tick( 0.1f ) );
        SW_EXPECT_TRUE( source._runner.getActiveLeaf() == target._runner.getActiveLeaf() );
        SW_EXPECT_EQUAL( source._testState._arrTick[action], target._testState._arrTick[action] );
        SW_EXPECT_EQUAL( source._testState._arrStart[action], target._testState._arrStart[action] );
        SW_EXPECT_EQUAL( source._testState._arrAbort[action], target._testState._arrAbort[action] );
    }
    SW_EXPECT_TRUE( source._testState._arrAbort[action] > 0u ); // 시간 제한이 작업을 끊는 데까지 갔다
}

/**
 * @brief [BehaviorTreeTest] 결함: 첫 틱 전(트리를 받기 전)에 뜬 상태는 목록이 비어, 트리를 받은 실행기에 되돌리면 노드 수가 달라 거절했다.
 *        자동 플레이 AI 를 세운 프레임에 찍힌 리플레이 키가 그 조종자 상태를 읽지 못했다(shooter3dreplay). 트리를 받기 전으로 받아 다시 뜬 바이트가 같고,
 *        주인이 첫 판단에서 트리를 다시 주면(`AIControllerComponent::prepareBehaviorTree`) 처음 상태와 같이 돈다.
 */
SW_TEST_CASE( BehaviorTreeTest, StateCapturedBeforeTheFirstTickRestoresAsFresh )
{
    BehaviorFixture target;
    BehaviorFixture fresh;
    for ( BehaviorFixture* pRig : { &target, &fresh } )
    {
        const int32 root = pRig->_tree.addSequence( nullopt ).value();
        (void)pRig->_tree.addTimedNode( root, BehaviorNodeType::Wait,sw::Duration::fromSeconds( 0.5f ) );
        (void)pRig->addAction( root, ActionResult::Running );
        pRig->populate();
    }
    const int32 action = 2;
    for ( int32 step = 0; step < 3; ++step )
    {
        (void)target.tick( 0.1f ); // 대기 도중으로 옮겨 둔다 — 되돌리면 처음부터다
    }

    BehaviorTreeRunner      unstarted;
    BehaviorTreeRunnerState captured;
    unstarted.captureState( captured );
    SW_REQUIRE_FALSE( captured.isStarted() );
    SW_REQUIRE_TRUE( target._runner.restoreState( captured ) );
    BehaviorTreeRunnerState beforeBuild;
    target._runner.captureState( beforeBuild );
    SW_EXPECT_FALSE( beforeBuild.isStarted() ); // 트리를 받은 실행기도 되돌리면 받기 전 바이트로 다시 뜬다(키 · 리플레이 상태 해시가 같다)
    target.populate();                            // 주인이 첫 판단에서 트리를 다시 준다
    BehaviorTreeRunnerState restored;
    BehaviorTreeRunnerState expected;
    target._runner.captureState( restored );
    fresh._runner.captureState( expected );
    SW_EXPECT_TRUE( restored._listCursor == expected._listCursor );
    SW_EXPECT_TRUE( restored._listTimer == expected._listTimer );
    SW_EXPECT_TRUE( restored._listActive == expected._listActive );
    for ( int32 step = 0; step < 8; ++step )
    {
        SW_EXPECT_TRUE( fresh.tick( 0.1f ) == target.tick( 0.1f ) );
        SW_EXPECT_EQUAL( fresh._testState._arrStart[action], target._testState._arrStart[action] );
    }
    SW_EXPECT_TRUE( fresh._testState._arrStart[action] > 0u ); // 대기를 지나 작업까지 갔다

    BehaviorTreeRunner restoredUnstarted;
    SW_REQUIRE_TRUE( restoredUnstarted.restoreState( captured ) );
    BehaviorTreeRunnerState again;
    restoredUnstarted.captureState( again );
    SW_EXPECT_FALSE( again.isStarted() ); // 트리를 받기 전이면 다시 떠도 같은 빈 상태다(키 복원 뒤 다시 뜬 바이트가 같다)
}

// ---------------------------------------------------------------------- 이동

SW_TEST_CASE( BehaviorMoveToTest, NeedsAMoverAndATarget )
{
    BehaviorFixture     fixture;
    const hashed_string key( "Goal" );
    (void)fixture._tree.addMoveTo( nullopt, key );
    fixture.populate();
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Failed ); // 이동 인터페이스가 없다
    FakeMover mover;
    fixture._runner.setMover( &mover );
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Failed ); // 목적지가 없다
    SW_EXPECT_EQUAL( 0u, mover._moveCount );

    fixture._blackboard.set( kGoalKey, float3{ 1.0f, 0.0f, 0.0f } );
    mover._bRefuse = SW_TRUE;
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Failed ); // 요청을 거절했다
}

// 요청한 틱의 상태는 옛 요청의 것이다 — 바로 읽으면 지난번 도착을 이번 도착으로 본다.
SW_TEST_CASE( BehaviorMoveToTest, StatusIsReadFromTheNextTick )
{
    BehaviorFixture     fixture;
    const hashed_string key( "Goal" );
    (void)fixture._tree.addMoveTo( nullopt, key );
    fixture.populate();
    FakeMover mover;
    fixture._runner.setMover( &mover );
    fixture._blackboard.set( kGoalKey, float3{ 1.0f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );
    SW_EXPECT_EQUAL( 1u, mover._moveCount );
    SW_EXPECT_NEAR( 1.0f, mover._destination._x, 1e-5f );
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );

    mover._status = NavMoveStatus::Arrived;
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Succeeded );

    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running ); // 다시 요청한다
    SW_EXPECT_EQUAL( 2u, mover._moveCount );
    mover._status = NavMoveStatus::Failed;
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Failed );
}

SW_TEST_CASE( BehaviorMoveToTest, RepathsOnlyWhenTheTargetMovesFarEnough )
{
    BehaviorFixture     fixture;
    const hashed_string key( "Goal" );
    (void)fixture._tree.addMoveTo( nullopt, key, 1.0f );
    fixture.populate();
    FakeMover mover;
    fixture._runner.setMover( &mover );
    fixture._blackboard.set( kGoalKey, float3{} );
    (void)fixture.tick();
    fixture._blackboard.set( kGoalKey, float3{ 0.5f, 0.0f, 0.0f } );
    (void)fixture.tick();
    SW_EXPECT_EQUAL( 1u, mover._moveCount );
    fixture._blackboard.set( kGoalKey, float3{ 2.0f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );
    SW_EXPECT_EQUAL( 2u, mover._moveCount );
}

SW_TEST_CASE( BehaviorMoveToTest, AbortStopsTheMover )
{
    BehaviorFixture     fixture;
    const hashed_string key( "Goal" );
    (void)fixture._tree.addMoveTo( nullopt, key );
    fixture.populate();
    FakeMover mover;
    fixture._runner.setMover( &mover );
    fixture._blackboard.set( kGoalKey, float3{} );
    (void)fixture.tick();
    fixture._runner.reset();
    SW_EXPECT_EQUAL( 1u, mover._stopCount );
}

// 반응 셀렉터는 앞 가지를 돌려 본 뒤에 옛 가지를 중단한다 — 옛 이동의 중단이 방금 낸 새 이동을 멈추면 안 된다(슬롯 트리 안의 이동도).
SW_TEST_CASE( BehaviorMoveToTest, PreemptedMoveDoesNotStopTheNewMove )
{
    const hashed_string chase( "Chase" );
    const hashed_string patrol( "Patrol" );
    const hashed_string slot( "Combat" );
    BehaviorTree        slotTree;
    (void)slotTree.addMoveTo( nullopt, chase );
    for ( const bool bThroughSlot : { false, true } )
    {
        BehaviorFixture fixture;
        const int32     root  = fixture._tree.addSelector( nullopt, "Root", true ).value();
        const int32     guard = fixture._tree.addBlackboardPresence( root, kChaseKey, true, BehaviorAbortMode::Self ).value();
        if ( bThroughSlot )
            (void)fixture._tree.addSubTreeSlot( guard, "Combat", slot );
        else
            (void)fixture._tree.addMoveTo( guard, chase );
        (void)fixture._tree.addMoveTo( root, patrol );
        fixture.populate();
        fixture._runner.setSlotTree( slot, &slotTree );
        FakeMover mover;
        fixture._runner.setMover( &mover );
        fixture._blackboard.set( kPatrolKey, float3{ 5.0f, 0.0f, 0.0f } );
        SW_REQUIRE_TRUE( fixture.tick() == ActionResult::Running );

        fixture._blackboard.set( kChaseKey, float3{ 0.0f, 0.0f, 7.0f } );
        SW_EXPECT_TRUE( fixture.tick() == ActionResult::Running );
        SW_EXPECT_NEAR( 7.0f, mover._destination._z, 1.0e-4f );
        SW_EXPECT_TRUE( mover._status == NavMoveStatus::Moving );
        SW_EXPECT_EQUAL( 0u, mover._stopCount );
        fixture._runner.reset();
        SW_EXPECT_EQUAL( 1u, mover._stopCount );
    }
}

// 도는 중에 목적지가 사라지면 트리만 실패로 넘어가고 몸은 옛 목적지로 계속 가면 안 된다.
SW_TEST_CASE( BehaviorMoveToTest, LosingTheTargetStopsTheMover )
{
    BehaviorFixture     fixture;
    const hashed_string key( "Goal" );
    (void)fixture._tree.addMoveTo( nullopt, key );
    fixture.populate();
    FakeMover mover;
    fixture._runner.setMover( &mover );
    fixture._blackboard.set( kGoalKey, float3{} );
    SW_REQUIRE_TRUE( fixture.tick() == ActionResult::Running );
    fixture._blackboard.clearValue( kGoalKey );
    SW_EXPECT_TRUE( fixture.tick() == ActionResult::Failed );
    SW_EXPECT_EQUAL( 1u, mover._stopCount );
    SW_EXPECT_TRUE( mover._status == NavMoveStatus::Idle );
}

/** @brief [BlackboardTest] 디버거 줄: 칸 이름은 이름순, 값은 종류에 맞는 글이다 */
SW_TEST_CASE( BlackboardTest, KeysAndTextForTheDebugger )
{
    static constexpr BlackboardKey<int32>  kZoneKey{ "zone" };
    static constexpr BlackboardKey<bool>   kAlphaKey{ "alpha" };
    static constexpr BlackboardKey<uint64> kMidKey{ "mid" };
    static constexpr BlackboardKey<bool>   kUnsetKey{ "unset" };
    Blackboard                             blackboard;
    blackboard.declare( kZoneKey, kAlphaKey, kMidKey, kUnsetKey );
    blackboard.set( kZoneKey, 3 );
    blackboard.set( kAlphaKey, true );
    blackboard.set( kMidKey, uint64{ 42 } );
    vector<hashed_string> listKey;
    blackboard.collectKeys( listKey );
    SW_REQUIRE_EQUAL( size_t( 3 ), listKey.size() );
    SW_EXPECT_TRUE( listKey[0] == hashed_string( "alpha" ) );
    SW_EXPECT_TRUE( listKey[2] == hashed_string( "zone" ) );
    SW_EXPECT_TRUE( blackboard.findValue( "alpha" )->formatText().view() == "true" );
    SW_EXPECT_TRUE( blackboard.findValue( "zone" )->formatText().view() == "3" );
    SW_EXPECT_TRUE( blackboard.findValue( "mid" )->formatText().view() == "#42" );
    SW_EXPECT_TRUE( blackboard.findValue( "unset" )->formatText().view() == "-" ); // 선언했지만 두지 않은 값
    SW_EXPECT_TRUE( blackboard.findValue( "undeclared" ) == nullptr );
}

/**
 * @brief [BlackboardTest] 이름 쓰기는 NaN · 무한대와 int32 에 들지 않는 정수 값을 거절하고 있던 값을 그대로 둔다
 * @details 변이: 검사를 지우면 정수 키에 1e10 을 int32 로 바꾸는 정의되지 않은 동작이 돌고 쓰기가 참이 된다.
 */
SW_TEST_CASE( BlackboardTest, NameWriteRefusesNumbersTheKeyCannotHold )
{
    static constexpr BlackboardKey<int32>   kCountKey{ "count" };
    static constexpr BlackboardKey<float32> kRangeKey{ "range" };
    Blackboard                              blackboard;
    blackboard.declare( kCountKey, kRangeKey );
    blackboard.set( kCountKey, 7 );
    blackboard.set( kRangeKey, 2.0f );

    SW_EXPECT_LOG( "Blackboard.NumberOutOfRange" );
    SW_EXPECT_FALSE( blackboard.setNumberByName( "count", 1.0e10f ) );
    SW_EXPECT_FALSE( blackboard.setNumberByName( "count", -3.0e9f ) );
    SW_EXPECT_FALSE( blackboard.setNumberByName( "count", std::numeric_limits<float32>::quiet_NaN() ) );
    SW_EXPECT_FALSE( blackboard.setNumberByName( "range", std::numeric_limits<float32>::infinity() ) );
    SW_EXPECT_TRUE( blackboard.get( kCountKey ) == 7 );
    SW_EXPECT_TRUE( blackboard.get( kRangeKey ) == 2.0f );

    SW_EXPECT_TRUE( blackboard.setNumberByName( "count", -2147483648.0f ) ); // int32 하한은 든다
    SW_EXPECT_TRUE( blackboard.get( kCountKey ) == std::numeric_limits<int32>::min() );
}

/** @brief [BlackboardTest] 트리가 이름으로 부르는 키는 붙일 때 선언과 대조한다 — 없는 키 · 종류가 다른 키는 로드 오류다(언리얼 BlackboardData 키 고르기) */
SW_TEST_CASE( BlackboardTest, TreeKeysAreCheckedAgainstTheDeclaration )
{
    Blackboard blackboard;
    blackboard.declare( kHpKey, kGoalKey );

    BehaviorTree declared;
    const int32  root = declared.addSelector( nullopt ).value();
    (void)declared.addBlackboardCondition( root, kHpKey, CompareOp::Less, 5.0f ).value();
    (void)declared.addMoveTo( root, hashed_string( "Goal" ) );
    SW_EXPECT_TRUE( declared.validateBlackboard( blackboard, "declared" ) );

    SW_EXPECT_LOG( "BehaviorTree.UndeclaredBlackboardKey" );
    SW_EXPECT_LOG( "BehaviorTree.BlackboardKeyType" );
    BehaviorTree undeclared;
    (void)undeclared.addBlackboardPresence( nullopt, kMissingKey, true ).value();
    SW_EXPECT_FALSE( undeclared.validateBlackboard( blackboard, "undeclared" ) );

    BehaviorTree wrongType;
    (void)wrongType.addMoveTo( nullopt, hashed_string( "Hp" ) ); // 이동은 위치 키를 읽는다
    SW_EXPECT_FALSE( wrongType.validateBlackboard( blackboard, "wrongType" ) );

    // 동작 칸의 키는 그 동작이 올린 키 칸 목록(`SW_GAME_BLACKBOARD_ACTION_KEYS`)으로 본다.
    const auto validateAction = [&]( string_view text )
    {
        GameActionCall call;
        SW_EXPECT_TRUE( GameActionCall::compileText( text, "test", call ) );
        BehaviorTree tree;
        (void)tree.addAction( nullopt, "Action", call ).value();
        return tree.validateBlackboard( blackboard, text );
    };
    SW_EXPECT_TRUE( validateAction( "blackboard.copy(from=Goal, to=Goal)" ) );
    SW_EXPECT_FALSE( validateAction( "blackboard.copy(from=Hp, to=Goal)" ) ); // 받는 쪽은 보내는 쪽과 같은 종류
    SW_EXPECT_FALSE( validateAction( "blackboard.set(key=Goal, value=1)" ) ); // 위치는 수가 아니다
    SW_EXPECT_FALSE( validateAction( "blackboard.clear(key=Missing)" ) );
}

/** @brief [BlackboardTest] 뜬 값은 선언이 같은 블랙보드에만 되돌린다 — 선언에 없는 키가 든 바이트는 거절한다 */
SW_TEST_CASE( BlackboardTest, RestoreRejectsUndeclaredKeys )
{
    Blackboard source;
    source.declare( kHpKey, kGoalKey );
    source.set( kHpKey, 3.0f );
    source.set( kGoalKey, float3{ 1.0f, 2.0f, 3.0f } );
    const WorldOrigin origin{};
    Archive           written;
    {
        StateIO writer( written );
        source.serializeState( writer, origin );
    }

    Blackboard same;
    same.declare( kGoalKey, kHpKey ); // 선언 차례가 달라도 이름으로 맞춘다
    {
        Archive reading( written.getData(), written.getSize() );
        StateIO reader( reading );
        same.serializeState( reader, origin );
        SW_EXPECT_TRUE( reader.isOk() );
    }
    SW_EXPECT_NEAR( 3.0f, same.get( kHpKey ).value_or( 0.0f ), 1.0e-5f );
    SW_EXPECT_NEAR( 2.0f, same.get( kGoalKey ).value_or( float3{} )._y, 1.0e-5f );

    Blackboard other;
    other.declare( kHpKey );
    Archive reading( written.getData(), written.getSize() );
    StateIO reader( reading );
    other.serializeState( reader, origin );
    SW_EXPECT_FALSE( reader.isOk() );
    SW_EXPECT_FALSE( other.isSet( kHpKey ) ); // 거절하면 그대로다
}

/**
 * @brief [BehaviorTreeTest] 러너는 복사 · 이동하지 않는다 — 슬롯 러너를 나눠 든 복사본이 한 가지의 커서 · 타이머를 함께 돌리던 모양을 형식으로 막는다
 * @details 슬롯 러너는 `unique_ptr` 로 이 러너만 소유한다. 이동도 막는다 — 러너를 든 쪽(`RTSCommanderAI`)이 문맥에 자기 주소를 싣는다.
 */
SW_TEST_CASE( BehaviorTreeTest, RunnerIsNeitherCopiedNorMoved )
{
    static_assert( std::is_copy_constructible_v<BehaviorTreeRunner> == false, "a runner copy would share its slot runners" );
    static_assert( std::is_copy_assignable_v<BehaviorTreeRunner> == false, "a runner copy would share its slot runners" );
    static_assert( std::is_move_constructible_v<BehaviorTreeRunner> == false, "owners put their own address in the runner context" );
    BehaviorTree tree;
    SW_REQUIRE_TRUE( tree.addSequence( nullopt ).has_value() );
    BehaviorTreeRunner runner;
    runner.initialize( &tree );
    runner.setSlotTree( hashed_string( "Combat" ), &tree );
    runner.setSlotTree( hashed_string( "Combat" ), nullptr ); // 슬롯을 비우면 소유한 슬롯 러너가 지워진다(ASan 이 이중 해제 · 누수를 잡는다)
    SW_EXPECT_TRUE( runner.getActiveLeaf().has_value() == false );
}

/**
 * @brief [BehaviorTreeTest] 종류의 분류는 종류 목록의 칸에서 오고 자식 수 규칙이 그 분류를 따른다 — 합성 하나 이상, 데코레이터 정확히 하나, 잎 0 개
 * @details 변이: 목록(`SW_BEHAVIOR_NODE_TYPE_LIST`)의 분류 칸이 바뀌면 아래 값이 달라진다.
 */
SW_TEST_CASE( BehaviorTreeTest, CategoryFollowsTheTypeList )
{
    SW_EXPECT_TRUE( BehaviorTree::getCategory( BehaviorNodeType::Selector ) == BehaviorNodeCategory::Composite );
    SW_EXPECT_TRUE( BehaviorTree::getCategory( BehaviorNodeType::Sequence ) == BehaviorNodeCategory::Composite );
    SW_EXPECT_TRUE( BehaviorTree::getCategory( BehaviorNodeType::Inverter ) == BehaviorNodeCategory::Decorator );
    SW_EXPECT_TRUE( BehaviorTree::getCategory( BehaviorNodeType::Cooldown ) == BehaviorNodeCategory::Decorator );
    SW_EXPECT_TRUE( BehaviorTree::getCategory( BehaviorNodeType::BlackboardCondition ) == BehaviorNodeCategory::Decorator );
    SW_EXPECT_TRUE( BehaviorTree::getCategory( BehaviorNodeType::Action ) == BehaviorNodeCategory::Leaf );
    SW_EXPECT_TRUE( BehaviorTree::getCategory( BehaviorNodeType::Wait ) == BehaviorNodeCategory::Leaf );
    SW_EXPECT_TRUE( BehaviorTree::getCategory( BehaviorNodeType::SubTree ) == BehaviorNodeCategory::Leaf );

    SW_EXPECT_TRUE( BehaviorTree::isChildCountValid( BehaviorNodeType::Selector, 2 ) );
    SW_EXPECT_FALSE( BehaviorTree::isChildCountValid( BehaviorNodeType::Sequence, 0 ) );
    SW_EXPECT_TRUE( BehaviorTree::isChildCountValid( BehaviorNodeType::Repeat, 1 ) );
    SW_EXPECT_FALSE( BehaviorTree::isChildCountValid( BehaviorNodeType::TimeLimit, 2 ) );
    SW_EXPECT_TRUE( BehaviorTree::isChildCountValid( BehaviorNodeType::MoveTo, 0 ) );
    SW_EXPECT_FALSE( BehaviorTree::isChildCountValid( BehaviorNodeType::Condition, 1 ) );
}

SW_TEST_FILE_END()
