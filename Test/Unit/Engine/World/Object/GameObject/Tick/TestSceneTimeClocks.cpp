/**
 * @file TestSceneTimeClocks.cpp
 * @brief 씬 시계 트리(`SceneTimeClocks`): 조상의 곱, 겹친 정지 요청, 시간 정지(기본 묶음) 중 예외 오브젝트, 오브젝트 배속의 주기 틱, 되감을 양.
 */
#include "pch.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/ComponentFrameSystem.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Object/GameObject/Tick/TickSchedule.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/GameObject/TickModeMoverTestComponent.h"

SW_TEST_FILE_BEGIN( TestSceneTimeClocks )

using namespace sw;

/** @brief `ComponentFrameSystem` 이 걸음마다 도는 컴포넌트를 세는 시스템입니다. */
class RecorderPassSystem final : public ComponentFrameSystem<RecorderPassSystem, TickStepRecorderTestComponent, &TickStepRecorderTestComponent::countFramePass>
{
public:
    static constexpr const utf8* kFrameSystemKey = "test.recorderPass";
};

/** @brief 루트를 받은 시간만큼 옮기는 기록 컴포넌트를 가진 오브젝트를 만듭니다. */
static GameObject* spawnRecordingMover( GameObjectManager& manager )
{
    GameObject* const pObject = manager.createGameObject( hashed_string( "Mover" ) );
    (void)pObject->addComponent<SceneComponent>();
    (void)pObject->addComponent<TickStepRecorderTestComponent>();
    return pObject;
}

/**
 * @brief [SceneTimeClocksTest] 세계 배속 0 인 씬은 `update` 가 돌아도 시간이 흐른 프레임으로 세지 않고, 범위 밖 배속은 거절하고 앞 값을 둔다.
 * @details 변이: `update` 가 세계 배속을 곱하지 않으면 0 배속에서도 흐른 프레임 수가 늘어 단언이 진다.
 */
SW_TEST_CASE( SceneTimeClocksTest, ZeroWorldScaleStopsTimeAndOutOfRangeIsRefused )
{
    GameObjectManager manager;
    SceneTimeClocks&  clocks = manager.getTimeClocks();
    const GameSeconds frame{ 1.0f / 60.0f };

    SW_EXPECT_TRUE( clocks.setScale( SceneTimeClocks::kWorldClock, 0.0f ) );
    manager.update( frame );
    SW_EXPECT_EQUAL( uint64{ 0 }, manager.getRunningUpdateCount() );

    SW_EXPECT_FALSE( clocks.setScale( SceneTimeClocks::kWorldClock, 100.0f ) );
    manager.update( frame );
    SW_EXPECT_EQUAL( uint64{ 0 }, manager.getRunningUpdateCount() );

    SW_EXPECT_TRUE( clocks.setScale( SceneTimeClocks::kWorldClock, 1.0f ) );
    manager.update( frame );
    SW_EXPECT_EQUAL( uint64{ 1 }, manager.getRunningUpdateCount() );
}

/** @brief [SceneTimeClocksTest] 배속은 조상의 곱이고, 기본 묶음을 멈춰도 세계 바로 아래의 시계는 흐른다. 정지 요청은 모두 풀려야 다시 흐른다. */
SW_TEST_CASE( SceneTimeClocksTest, ScalesMultiplyAndPauseRequestsStack )
{
    SceneTimeClocks clocks;
    const uint16    child  = clocks.addClock( SceneTimeClocks::kDefaultGroupClock );
    const uint16    exempt = clocks.addClock( SceneTimeClocks::kWorldClock );
    SW_EXPECT_TRUE( clocks.setScale( SceneTimeClocks::kWorldClock, 0.5f ) );
    SW_EXPECT_TRUE( clocks.setScale( child, 0.5f ) );
    clocks.beginFrame( GameSeconds{ 1.0f } );
    SW_EXPECT_NEAR( 0.25f, clocks.getDelta( child ).count(), 1.0e-6f );
    SW_EXPECT_NEAR( 0.5f, clocks.getDelta( exempt ).count(), 1.0e-6f );
    SW_EXPECT_NEAR( 0.5f, clocks.getRelativeScale( child ), 1.0e-6f );

    Subscription first  = clocks.addPauseRequest( SceneTimeClocks::kDefaultGroupClock );
    Subscription second = clocks.addPauseRequest( SceneTimeClocks::kDefaultGroupClock );
    clocks.beginFrame( GameSeconds{ 1.0f } );
    SW_EXPECT_EQUAL( 0.0f, clocks.getDelta( child ).count() );
    SW_EXPECT_NEAR( 0.5f, clocks.getDelta( exempt ).count(), 1.0e-6f );

    first.reset();
    clocks.beginFrame( GameSeconds{ 1.0f } );
    SW_EXPECT_EQUAL( 0.0f, clocks.getDelta( child ).count() );
    second.reset();
    clocks.beginFrame( GameSeconds{ 1.0f } );
    SW_EXPECT_NEAR( 0.25f, clocks.getDelta( child ).count(), 1.0e-6f );
}

/** @brief [SceneTimeClocksTest] 배속 0.5 인 시계의 주기 틱은 같은 동안 절반만 찬다. 음수 배속은 시간을 흘리지 않고 되감을 양을 낸다. */
SW_TEST_CASE( SceneTimeClocksTest, IntervalTicksFollowClockAndNegativeScaleRewinds )
{
    SceneTimeClocks clocks;
    const uint16    slow = clocks.addClock( SceneTimeClocks::kDefaultGroupClock );
    SW_EXPECT_TRUE( clocks.setScale( slow, 0.5f ) );

    const Duration interval  = Duration::fromSeconds( 0.1f );
    uint32         fastCount = 0;
    uint32         slowCount = 0;
    for ( uint32 frame = 0; frame < 160; ++frame )
    {
        clocks.beginFrame( GameSeconds{ 0.0625f } ); // 10 초. 2 의 거듭제곱 분수라 누적에 반올림이 없다
        fastCount += TickSchedule::compute( interval, 7, clocks.getFrameTimes()[SceneTimeClocks::kWorldClock] )._intervalCount;
        slowCount += TickSchedule::compute( interval, 7, clocks.getFrameTimes()[slow] )._intervalCount;
    }
    SW_EXPECT_NEAR( 100.0f, static_cast<float32>( fastCount ), 1.0f );
    SW_EXPECT_NEAR( 50.0f, static_cast<float32>( slowCount ), 1.0f );

    SW_EXPECT_TRUE( clocks.setScale( slow, -2.0f ) );
    clocks.beginFrame( GameSeconds{ 0.25f } );
    SW_EXPECT_EQUAL( 0.0f, clocks.getDelta( slow ).count() );
    SW_EXPECT_NEAR( 0.5f, clocks.getRewindDelta( slow ).count(), 1.0e-6f );
    SW_EXPECT_EQUAL( 0.0f, clocks.getRewindDelta( SceneTimeClocks::kDefaultGroupClock ).count() );
}

/**
 * @brief [SceneTimeClocksTest] 4 배속 시계의 오브젝트는 1 배속 크기의 틱을 네 번 받는다 — 1 배속 네 프레임과 같고, 같은 시계의 오브젝트는 걸음마다 순서대로 돈다
 * @details 변이: 델타를 네 배로 키우면 틱이 한 번이고, 오브젝트마다 네 번 몰아 돌면 뒤 컴포넌트가 선행의 틱 수를 4, 4, 4, 4 로 본다.
 *          걸음 사이에 트랜스폼 쓰기를 적용하지 않으면 네 번 모두 옛 자리를 읽어 한 걸음만 간다.
 */
SW_TEST_CASE( SceneTimeClocksTest, FasterClockTicksInOneTimesSteps )
{
    constexpr GameSeconds kFrame{ 1.0f / 64.0f };

    GameObjectManager manager;
    SceneTimeClocks&  clocks = manager.getTimeClocks();
    const uint16      fast   = clocks.addClock( SceneTimeClocks::kDefaultGroupClock );
    SW_EXPECT_TRUE( clocks.setScale( fast, 4.0f ) );

    GameObject* const pLeaderObject   = manager.createGameObject( hashed_string( "Leader" ) );
    GameObject* const pFollowerObject = manager.createGameObject( hashed_string( "Follower" ) );
    GameObject* const pNormalObject   = manager.createGameObject( hashed_string( "Normal" ) );
    pLeaderObject->setTimeClock( fast );
    pFollowerObject->setTimeClock( fast );
    TickStepRecorderTestComponent* const pLeader   = pLeaderObject->addComponent<TickStepRecorderTestComponent>();
    TickStepRecorderTestComponent* const pFollower = pFollowerObject->addComponent<TickStepRecorderTestComponent>();
    TickStepRecorderTestComponent* const pNormal   = pNormalObject->addComponent<TickStepRecorderTestComponent>();
    SceneComponent* const                pRoot     = pLeaderObject->addComponent<SceneComponent>();
    pFollower->_pLeader                            = pLeader;
    manager.beginPlay();

    manager.update( kFrame );

    SW_REQUIRE_EQUAL( size_t{ 4 }, pLeader->_listDeltaSeconds.size() );
    for ( const float32 deltaSeconds : pLeader->_listDeltaSeconds )
    {
        SW_EXPECT_EQUAL( kFrame.count(), deltaSeconds );
    }
    SW_REQUIRE_EQUAL( size_t{ 4 }, pFollower->_listLeaderTickCount.size() );
    for ( uint32 pass = 0; pass < 4; ++pass )
    {
        SW_EXPECT_EQUAL( pass + 1, pFollower->_listLeaderTickCount[pass] );
    }
    SW_EXPECT_EQUAL( 3u, pLeader->_extraStepTickCount );
    SW_EXPECT_EQUAL( kFrame.count() * 4.0f, pRoot->getLocalPosition()._x );
    SW_EXPECT_EQUAL( size_t{ 1 }, pNormal->_listDeltaSeconds.size() );
    SW_EXPECT_EQUAL( 0u, pNormal->_extraStepTickCount );
    SW_EXPECT_FALSE( clocks.isExtraStep() ); // 프레임 사이의 게임 코드는 추가 걸음이 아니다
    SW_EXPECT_FALSE( clocks.isSteppedOut( SceneTimeClocks::kWorldClock ) );
}

/** @brief [SceneTimeClocksTest] 컴포넌트 프레임 시스템은 걸음마다 그 걸음에 드는 시계의 컴포넌트만 돈다 */
SW_TEST_CASE( SceneTimeClocksTest, FramePassRunsOncePerStepOfTheOwnersClock )
{
    GameObjectManager manager;
    SceneTimeClocks&  clocks = manager.getTimeClocks();
    const uint16      fast   = clocks.addClock( SceneTimeClocks::kDefaultGroupClock );
    SW_EXPECT_TRUE( clocks.setScale( fast, 4.0f ) );
    GameObject* const pFastObject = manager.createGameObject( hashed_string( "Fast" ) );
    pFastObject->setTimeClock( fast );
    TickStepRecorderTestComponent* const pFast   = pFastObject->addComponent<TickStepRecorderTestComponent>();
    TickStepRecorderTestComponent* const pNormal = manager.createGameObject( hashed_string( "Normal" ) )->addComponent<TickStepRecorderTestComponent>();
    manager.beginPlay();
    (void)manager.getOrCreateFrameSystem<RecorderPassSystem>();

    manager.update( GameSeconds{ 1.0f / 64.0f } );

    SW_EXPECT_EQUAL( 4u, pFast->_framePassCount );
    SW_EXPECT_EQUAL( 1u, pNormal->_framePassCount );
}

/**
 * @brief [SceneTimeClocksTest] 배속으로 걸음을 나눈 프레임은 씬 프레임 번호를 한 번만 올린다 — 첫 걸음에 세운 카메라 컷을 프레임 끝의 렌더가 본다
 * @details 변이: 걸음마다 번호가 오르면 컷이 "두 프레임 지난 것" 이 되어 버려진다.
 */
SW_TEST_CASE( SceneTimeClocksTest, SteppedFrameCountsAsOneSceneFrame )
{
    GameObjectManager manager;
    CameraComponent*  pCamera = manager.createGameObject( hashed_string( "Camera" ) )->addComponent<CameraComponent>();
    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 64.0f } );

    // 전역 배속: 호스트가 걸음마다 update 를 부르고, 앞 걸음 뒤에 `continueFrame` 을 부른다(`Engine::advanceGameStep`).
    pCamera->markCut();
    for ( uint32 step = 1; step < 4; ++step )
    {
        manager.continueFrame();
        manager.update( GameSeconds{ 1.0f / 64.0f } );
    }
    SW_EXPECT_TRUE( pCamera->consumeCut( CameraCutReader::Render ) );

    // 배속 시계: update 안의 걸음
    const uint16 fast = manager.getTimeClocks().addClock( SceneTimeClocks::kDefaultGroupClock );
    SW_EXPECT_TRUE( manager.getTimeClocks().setScale( fast, 4.0f ) );
    const uint64 frameNumber = manager.getFrameNumber();
    manager.update( GameSeconds{ 1.0f / 64.0f } );
    SW_EXPECT_EQUAL( frameNumber + 1, manager.getFrameNumber() );
}

/**
 * @brief [SceneTimeClocksTest] 4 배속 한 프레임과 1 배속 네 프레임은 같은 상태다 — 세계 시계와 객체 시계 각각
 * @details 변이: 마지막 걸음이 미룬 일을 나눠 돌기 밖에서 적용하면 객체 시계 쪽의 "첫 걸음" 횟수가 2 가 된다.
 */
SW_TEST_CASE( SceneTimeClocksTest, FasterFrameEqualsOneTimesFrames )
{
    constexpr GameSeconds kFrame{ 1.0f / 64.0f };

    GameObjectManager oneTimes;
    GameObjectManager fastWorld;
    GameObjectManager fastClock;
    SW_EXPECT_TRUE( fastWorld.getTimeClocks().setScale( SceneTimeClocks::kWorldClock, 4.0f ) );
    const uint16 fast = fastClock.getTimeClocks().addClock( SceneTimeClocks::kDefaultGroupClock );
    SW_EXPECT_TRUE( fastClock.getTimeClocks().setScale( fast, 4.0f ) );

    GameObject* const pExpected = spawnRecordingMover( oneTimes );
    GameObject* const pWorld    = spawnRecordingMover( fastWorld );
    GameObject* const pClock    = spawnRecordingMover( fastClock );
    pClock->setTimeClock( fast );
    oneTimes.beginPlay();
    fastWorld.beginPlay();
    fastClock.beginPlay();

    for ( uint32 frame = 0; frame < 4; ++frame )
    {
        oneTimes.update( kFrame );
    }
    fastWorld.update( kFrame );
    fastClock.update( kFrame );

    const TickStepRecorderTestComponent* const pExpectedRecorder = pExpected->getComponent<TickStepRecorderTestComponent>();
    const float32                              expectedX         = pExpected->getComponent<SceneComponent>()->getLocalPosition()._x;
    for ( GameObject* const pObject : { pWorld, pClock } )
    {
        const TickStepRecorderTestComponent* const pRecorder = pObject->getComponent<TickStepRecorderTestComponent>();
        SW_EXPECT_TRUE( pExpectedRecorder->_listDeltaSeconds == pRecorder->_listDeltaSeconds );
        SW_EXPECT_EQUAL( expectedX, pObject->getComponent<SceneComponent>()->getLocalPosition()._x );
        SW_EXPECT_EQUAL( pExpectedRecorder->_deferredCount, pRecorder->_deferredCount );
    }
    // 객체 시계만 도는 추가 걸음이라 첫 걸음만 "처음" 이다. 세계 시계는 걸음마다 씬 전체가 돈다.
    SW_EXPECT_EQUAL( 4u, pWorld->getComponent<TickStepRecorderTestComponent>()->_deferredFirstCount );
    SW_EXPECT_EQUAL( 1u, pClock->getComponent<TickStepRecorderTestComponent>()->_deferredFirstCount );
}

/**
 * @brief [SceneTimeClocksTest] 세계보다 느린 시계도 세계의 걸음을 모두 받는다 — 4 배속 세계의 0.25 배 오브젝트 한 프레임은 1 배속 네 프레임과 같다
 * @details 변이: 시계의 걸음 수를 자기 배속(4 x 0.25 = 1)만으로 정하면 틱이 한 번이고 델타가 네 배다.
 */
SW_TEST_CASE( SceneTimeClocksTest, SlowerClockInAFasterWorldJoinsEveryWorldStep )
{
    constexpr GameSeconds kFrame{ 1.0f / 64.0f };

    GameObjectManager oneTimes;
    GameObjectManager fast;
    SW_EXPECT_TRUE( fast.getTimeClocks().setScale( SceneTimeClocks::kWorldClock, 4.0f ) );
    GameObject* const pExpected = spawnRecordingMover( oneTimes );
    GameObject* const pActual   = spawnRecordingMover( fast );
    for ( GameObjectManager* const pManager : { &oneTimes, &fast } )
    {
        const uint16 slow = pManager->getTimeClocks().addClock( SceneTimeClocks::kDefaultGroupClock );
        SW_EXPECT_TRUE( pManager->getTimeClocks().setScale( slow, 0.25f ) );
        ( pManager == &fast ? pActual : pExpected )->setTimeClock( slow );
        pManager->beginPlay();
    }

    for ( uint32 frame = 0; frame < 4; ++frame )
    {
        oneTimes.update( kFrame );
    }
    fast.update( kFrame );

    SW_EXPECT_TRUE( pExpected->getComponent<TickStepRecorderTestComponent>()->_listDeltaSeconds == pActual->getComponent<TickStepRecorderTestComponent>()->_listDeltaSeconds );
}

/**
 * @brief [SceneTimeClocksTest] 빠른 시계의 걸음 번호(세계의 흐른 걸음 수 + 그 시계의 추가 걸음 수)는 프레임을 넘어 끊김 없이 이어지고, 걸음 델타의 합은 배속만큼이다
 * @details 중요도 · 애니메이션 차례가 이 번호와 `computeStepDelta` 로 돈다. 번호가 겹치거나 건너뛰면 1 배속과 다른 걸음에 차례가 온다.
 */
SW_TEST_CASE( SceneTimeClocksTest, ExtraStepsKeepTheFastClockNumberingContinuous )
{
    constexpr GameSeconds kFrame{ 1.0f / 64.0f };

    SceneTimeClocks clocks;
    const uint16    fast = clocks.addClock( SceneTimeClocks::kDefaultGroupClock );
    SW_EXPECT_TRUE( clocks.setScale( fast, 4.0f ) );

    uint64  worldStepCount = 0;
    uint64  expectedNumber = 0;
    float32 fastSeconds    = 0.0f;
    float32 worldSeconds   = 0.0f;
    for ( uint32 frame = 0; frame < 2; ++frame )
    {
        const uint32 stepCount = clocks.beginUpdate( kFrame );
        SW_REQUIRE_EQUAL( 4u, stepCount );
        for ( uint32 step = 0; step < stepCount; ++step )
        {
            clocks.beginStep( step );
            if ( clocks.isSteppedOut( SceneTimeClocks::kWorldClock ) == false )
                ++worldStepCount;
            SW_EXPECT_EQUAL( ++expectedNumber, worldStepCount + clocks.getExtraStepCount( fast ) );
            const GameSeconds worldDelta = clocks.getDelta( SceneTimeClocks::kWorldClock );
            fastSeconds += clocks.computeStepDelta( fast, worldDelta ).count();
            worldSeconds += clocks.computeStepDelta( SceneTimeClocks::kWorldClock, worldDelta ).count();
        }
        clocks.endUpdate();
    }

    SW_EXPECT_EQUAL( kFrame.count() * 8.0f, fastSeconds );
    SW_EXPECT_EQUAL( kFrame.count() * 2.0f, worldSeconds );
    SW_EXPECT_EQUAL( uint64{ 6 }, clocks.getExtraStepTotal() );
}

/** @brief [SceneTimeClocksTest] 세계 시계 4 배속은 씬 한 프레임을 1 배속 크기로 네 번 돈다 */
SW_TEST_CASE( SceneTimeClocksTest, FasterWorldRepeatsTheSceneStep )
{
    constexpr GameSeconds kFrame{ 1.0f / 64.0f };

    GameObjectManager manager;
    SW_EXPECT_TRUE( manager.getTimeClocks().setScale( SceneTimeClocks::kWorldClock, 4.0f ) );
    TickStepRecorderTestComponent* const pRecorder = manager.createGameObject( hashed_string( "Normal" ) )->addComponent<TickStepRecorderTestComponent>();
    manager.beginPlay();

    manager.update( kFrame );

    SW_EXPECT_EQUAL( uint64{ 4 }, manager.getRunningUpdateCount() );
    SW_REQUIRE_EQUAL( size_t{ 4 }, pRecorder->_listDeltaSeconds.size() );
    for ( const float32 deltaSeconds : pRecorder->_listDeltaSeconds )
    {
        SW_EXPECT_EQUAL( kFrame.count(), deltaSeconds );
    }
    SW_EXPECT_EQUAL( 0u, pRecorder->_extraStepTickCount ); // 걸음마다 물리도 돈다 — 쌓는 입력을 거르지 않는다
}

/** @brief [SceneTimeClocksTest] 소수 배속 시계는 1 배속을 넘지 않는 걸음으로 고르게 나뉘고, 멈춘 시계는 델타 0 으로 한 번 돈다 */
SW_TEST_CASE( SceneTimeClocksTest, FractionalClockSplitsEvenlyAndStoppedClockTicksOnce )
{
    constexpr GameSeconds kFrame{ 0.5f };

    GameObjectManager manager;
    SceneTimeClocks&  clocks  = manager.getTimeClocks();
    const uint16      fast    = clocks.addClock( SceneTimeClocks::kDefaultGroupClock );
    const uint16      stopped = clocks.addClock( SceneTimeClocks::kDefaultGroupClock );
    SW_EXPECT_TRUE( clocks.setScale( fast, 2.5f ) );
    SW_EXPECT_TRUE( clocks.setScale( stopped, 0.0f ) );
    GameObject* const pFastObject    = manager.createGameObject( hashed_string( "Fast" ) );
    GameObject* const pStoppedObject = manager.createGameObject( hashed_string( "Stopped" ) );
    pFastObject->setTimeClock( fast );
    pStoppedObject->setTimeClock( stopped );
    TickStepRecorderTestComponent* const pFast    = pFastObject->addComponent<TickStepRecorderTestComponent>();
    TickStepRecorderTestComponent* const pStopped = pStoppedObject->addComponent<TickStepRecorderTestComponent>();
    manager.beginPlay();

    manager.update( kFrame );

    SW_REQUIRE_EQUAL( size_t{ 3 }, pFast->_listDeltaSeconds.size() );
    float32 sum = 0.0f;
    for ( const float32 deltaSeconds : pFast->_listDeltaSeconds )
    {
        SW_EXPECT_TRUE( deltaSeconds <= kFrame.count() );
        sum += deltaSeconds;
    }
    SW_EXPECT_NEAR( 1.25f, sum, 1.0e-5f );
    SW_REQUIRE_EQUAL( size_t{ 1 }, pStopped->_listDeltaSeconds.size() );
    SW_EXPECT_EQUAL( 0.0f, pStopped->_listDeltaSeconds[0] );
}

/**
 * @brief [SceneTimeClocksTest] 4 배속 시계의 주기 틱은 1 배속 네 배 프레임과 같은 횟수 · 같은 시간을 받는다
 */
SW_TEST_CASE( SceneTimeClocksTest, FasterClockFillsTheSameIntervals )
{
    constexpr GameSeconds kFrame{ 1.0f / 64.0f };

    uint32            frameNumber = 0;
    GameObjectManager manager;
    SceneTimeClocks&  clocks = manager.getTimeClocks();
    const uint16      fast   = clocks.addClock( SceneTimeClocks::kDefaultGroupClock );
    SW_EXPECT_TRUE( clocks.setScale( fast, 4.0f ) );
    GameObject* const pObject = manager.createGameObject( hashed_string( "Interval" ) );
    pObject->setTimeClock( fast );
    TickIntervalTestComponent* const pInterval = pObject->addComponent<TickIntervalTestComponent>();
    pInterval->_pFrame                         = &frameNumber;
    manager.beginPlay();

    for ( uint32 frame = 0; frame < 32; ++frame )
    {
        manager.update( kFrame );
    }

    // 2 초(1 배속 128 프레임): 125 ms 주기 16 번, 500 ms 서브틱 4 번.
    SW_EXPECT_EQUAL( size_t{ 16 }, pInterval->_listTickFrame.size() );
    SW_EXPECT_EQUAL( 16u, pInterval->_tickCount );
    SW_EXPECT_NEAR( 2.0f, pInterval->_tickElapsedSeconds, 1.0e-5f );
    SW_EXPECT_EQUAL( 4u, pInterval->_slowCount );
}

/** @brief [SceneTimeClocksTest] 지운 시계의 자리를 다시 써도 앞 시계의 정지 구독이 새 시계를 풀지 않는다. */
SW_TEST_CASE( SceneTimeClocksTest, ReleasingRequestOfRemovedClockDoesNotTouchReusedSlot )
{
    SceneTimeClocks clocks;
    const uint16    first = clocks.addClock( SceneTimeClocks::kWorldClock );
    Subscription    stale = clocks.addPauseRequest( first );
    clocks.removeClock( first );
    const uint16 second = clocks.addClock( SceneTimeClocks::kWorldClock );
    SW_EXPECT_EQUAL( first, second );
    Subscription held = clocks.addPauseRequest( second );
    stale.reset();
    SW_EXPECT_EQUAL( 0.0f, clocks.computeScale( second ) );
}

/**
 * @brief [SceneTimeClocksTest] 지운 시계를 아직 읽는 쪽(풀 효과)은 옛 델타가 아니라 월드 델타를 받는다
 */
SW_TEST_CASE( SceneTimeClocksTest, RemovedClockFollowsTheWorld )
{
    SceneTimeClocks clocks;
    const uint16    clock = clocks.addClock( SceneTimeClocks::kDefaultGroupClock );
    SW_EXPECT_TRUE( clocks.setScale( clock, 0.5f ) );
    clocks.beginFrame( GameSeconds{ 1.0f } );
    clocks.removeClock( clock );
    clocks.beginFrame( GameSeconds{ 2.0f } );
    SW_EXPECT_EQUAL( 2.0f, clocks.getDelta( clock ).count() );
}

SW_TEST_FILE_END()
