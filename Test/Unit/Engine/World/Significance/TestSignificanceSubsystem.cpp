/** @file TestSignificanceSubsystem.cpp @brief 중요도 단계 배정(`SignificanceSubsystem`) — 정책 · 이력 구간 · 차례 · 건너뛴 시간 · 수 제한 · 결정성입니다. */
#include "pch.h"

#include "Core/Delegate/Subscription.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Significance/Component/SignificanceComponent.h"
#include "Engine/World/Significance/Component/SignificanceSourceComponent.h"
#include "Engine/World/Significance/SignificanceSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSignificanceSubsystem )

using namespace sw;

namespace
{
    /** @struct SignificanceComponentTestAccess @brief `SignificanceComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SignificanceComponentTestAccess
    {
        static constexpr const utf8* kGetFramePeriod = "getFramePeriod";

        static uint32 getFramePeriod( const SignificanceComponent& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetFramePeriod ); }
    };

    struct SignificanceSubsystemTestInternal
    {
        static constexpr float32 kFrameSeconds = 0.1f;

        static SignificanceSubsystem::Policy makePolicy( uint32 nearMaxCount )
        {
            SignificanceSubsystem::Policy policy;
            policy._tag = hashed_string( "crowd" );
            policy._table._listTier.push_back( SignificanceTier{} );
            policy._table._listTier.push_back( SignificanceTier{} );
            policy._table._listTier[0]._maxDistance = 10.0f;
            policy._table._listTier[0]._maxCount    = nearMaxCount;
            policy._table._listTier[1]._maxDistance = 100.0f;
            policy._table._listTier[1]._framePeriod = 4;
            policy._table._hysteresis               = 2.0f;
            return policy;
        }

        static SceneComponent* createAt( GameObjectManager& manager, const utf8* pName, float32 x )
        {
            GameObject* const     pObject = manager.createGameObject( hashed_string( pName ) );
            SceneComponent* const pRoot   = pObject->addComponent<SceneComponent>();
            pRoot->setLocalPosition( float3{ x, 0.0f, 0.0f } );
            return pRoot;
        }

        static SignificanceComponent* createTarget( GameObjectManager& manager, const utf8* pName, float32 x )
        {
            SignificanceComponent* const pTarget = createAt( manager, pName, x )->getOwner().addComponent<SignificanceComponent>();
            pTarget->setTag( hashed_string( "crowd" ) );
            return pTarget;
        }

        static void createSource( GameObjectManager& manager )
        {
            createAt( manager, "Source", 0.0f )->getOwner().addComponent<SignificanceSourceComponent>();
        }

        static void step( GameObjectManager& manager ) { manager.update( GameSeconds{ kFrameSeconds } ); }

        /**
         * @brief 하나가 다가오는 40 프레임의 단계 · 차례 시간을 이름 차례로 적습니다. B 와 D 는 같은 점수라 0 단계의 남은 한 자리를 다툰다.
         * @param bShifted 참이면 더미를 먼저 만들고 대상을 뒤집어 만들어 컴포넌트 id 와 생성 차례를 바꾼다
         */
        static vector<float32> record( bool bShifted )
        {
            GameObjectManager  manager;
            const Subscription subscription = manager.getSubsystem<SignificanceSubsystem>().registerPolicy( makePolicy( 2 ) );
            createSource( manager );
            const utf8* const      arrName[]    = { "A", "B", "C", "D" };
            constexpr float32      arrStart[]   = { 5.0f, 6.0f, 60.0f, 6.0f };
            SignificanceComponent* arrTarget[4] = {};
            if ( bShifted )
                (void)createTarget( manager, "Dummy", 90.0f );
            for ( uint32 order = 0; order < 4; ++order )
            {
                const uint32 index = bShifted ? 3 - order : order;
                arrTarget[index]   = createTarget( manager, arrName[index], arrStart[index] );
            }
            vector<float32> listValue;
            for ( uint32 frame = 0; frame < 40; ++frame )
            {
                SceneComponent* const pRoot = arrTarget[2]->getOwner().getPrimarySceneComponent();
                pRoot->setLocalPosition( float3{ 60.0f - 1.5f * static_cast<float32>( frame ), 0.0f, 0.0f } );
                step( manager );
                for ( const SignificanceComponent* pTarget : arrTarget )
                {
                    listValue.push_back( static_cast<float32>( pTarget->getTier() ) );
                    listValue.push_back( pTarget->getScheduledDuration().toSecondsFloat32() );
                }
            }
            return listValue;
        }
    };
} // namespace

/** @brief [SignificanceTest] 경계를 이력 구간 넘게 벗어날 때만 단계가 바뀐다 */
SW_TEST_CASE( SignificanceTest, TierChangesOnlyPastTheHysteresis )
{
    const SignificanceTierCatalog table = SignificanceSubsystemTestInternal::makePolicy( 0 )._table;
    SW_EXPECT_EQUAL( 0u, table.classify( 11.0f, 0u ) );
    SW_EXPECT_EQUAL( 1u, table.classify( 13.0f, 0u ) );
    SW_EXPECT_EQUAL( 1u, table.classify( 9.0f, 1u ) );
    SW_EXPECT_EQUAL( 0u, table.classify( 7.0f, 1u ) );
    SW_EXPECT_EQUAL( 0u, SignificanceTierCatalog{}.classify( 1000.0f, 3u ) );
}

/** @brief [SignificanceTest] 먼 오브젝트는 4 프레임에 한 번 차례가 오고, 순간 이동해 가까워진 프레임에 모인 시간을 받는다. 차례에 건넨 시간의 합은 흐른 시간이다 */
SW_TEST_CASE( SignificanceTest, TurnsCarryTheSkippedTime )
{
    GameObjectManager  manager;
    const Subscription subscription = manager.getSubsystem<SignificanceSubsystem>().registerPolicy( SignificanceSubsystemTestInternal::makePolicy( 0 ) );
    SignificanceSubsystemTestInternal::createSource( manager );
    SignificanceComponent* const pTarget = SignificanceSubsystemTestInternal::createTarget( manager, "Far", 50.0f );

    float32 given     = 0.0f;
    uint32  turnCount = 0;
    for ( uint32 frame = 0; frame < 16; ++frame )
    {
        SignificanceSubsystemTestInternal::step( manager );
        given += pTarget->getScheduledDuration().toSecondsFloat32();
        turnCount += pTarget->getScheduledDuration() > Duration::zero() ? 1u : 0u;
    }
    SW_EXPECT_EQUAL( 1u, pTarget->getTier() );
    SW_EXPECT_TRUE( pTarget->isSimplified() );
    SW_EXPECT_EQUAL( 4u, turnCount );

    pTarget->getOwner().getPrimarySceneComponent()->setLocalPosition( float3{ 1.0f, 0.0f, 0.0f } );
    SignificanceSubsystemTestInternal::step( manager );
    given += pTarget->getScheduledDuration().toSecondsFloat32();
    SW_EXPECT_EQUAL( 0u, pTarget->getTier() );
    SW_EXPECT_TRUE( pTarget->getScheduledDuration() > Duration::zero() );
    SW_EXPECT_NEAR( 17.0f * SignificanceSubsystemTestInternal::kFrameSeconds, given, 1.0e-4f );
}

/**
 * @brief [SignificanceTest] 4 배속 시계의 먼 오브젝트 4 프레임은 1 배속 16 프레임과 같은 걸음에 같은 시간의 차례를 받는다
 * @details 차례는 걸음마다 `_onAssigned` 가 본다. 변이: 델타를 네 배로 키우거나 걸음 번호를 세계 번호로만 매기면 차례 · 시간이 어긋난다.
 */
SW_TEST_CASE( SignificanceTest, FasterClockGetsTheSameTurns )
{
    vector<float32> arrTurnSeconds[2];
    for ( uint32 run = 0; run < 2; ++run )
    {
        GameObjectManager             manager;
        vector<float32>&              listTurn = arrTurnSeconds[run];
        SignificanceSubsystem::Policy policy   = SignificanceSubsystemTestInternal::makePolicy( 0 );
        policy._onAssigned                     = SW_DELEGATE_LAMBDA( Delegate<void( SignificanceComponent& )>, [&listTurn]( SignificanceComponent& component )
        { listTurn.push_back( component.getScheduledDuration().toSecondsFloat32() ); } );
        const Subscription subscription        = manager.getSubsystem<SignificanceSubsystem>().registerPolicy( policy );
        SignificanceSubsystemTestInternal::createSource( manager );
        SignificanceComponent* const pTarget = SignificanceSubsystemTestInternal::createTarget( manager, "Far", 50.0f );
        if ( run == 1 )
        {
            const uint16 fast = manager.getTimeClocks().addClock( SceneTimeClocks::kDefaultGroupClock );
            SW_EXPECT_TRUE( manager.getTimeClocks().setScale( fast, 4.0f ) );
            pTarget->getOwner().setTimeClock( fast );
        }
        for ( uint32 frame = 0; frame < ( run == 0 ? 16u : 4u ); ++frame )
        {
            SignificanceSubsystemTestInternal::step( manager );
        }
    }

    SW_REQUIRE_EQUAL( size_t{ 16 }, arrTurnSeconds[0].size() );
    SW_REQUIRE_EQUAL( arrTurnSeconds[0].size(), arrTurnSeconds[1].size() );
    for ( size_t index = 0; index < arrTurnSeconds[0].size(); ++index )
    {
        SW_EXPECT_EQUAL( arrTurnSeconds[0][index], arrTurnSeconds[1][index] );
    }
}

/** @brief [SignificanceTest] 같은 입력이면 컴포넌트 id · 생성 차례가 달라도 단계(수 제한의 동점 포함)와 차례가 같다 */
SW_TEST_CASE( SignificanceTest, SameInputsGiveTheSameTiersAndTurns )
{
    const vector<float32> listFirst  = SignificanceSubsystemTestInternal::record( false );
    const vector<float32> listSecond = SignificanceSubsystemTestInternal::record( true );
    SW_REQUIRE_EQUAL( listFirst.size(), listSecond.size() );
    for ( size_t index = 0; index < listFirst.size(); ++index )
    {
        SW_EXPECT_EQUAL( listFirst[index], listSecond[index] );
    }
}

/** @brief [SignificanceTest] 단계의 수 제한은 점수가 작은 것부터 채우고, 자리를 가진 것은 이력 구간만큼 앞선다 */
SW_TEST_CASE( SignificanceTest, TierLimitKeepsTheHolderWithinTheHysteresis )
{
    GameObjectManager  manager;
    const Subscription subscription = manager.getSubsystem<SignificanceSubsystem>().registerPolicy( SignificanceSubsystemTestInternal::makePolicy( 1 ) );
    SignificanceSubsystemTestInternal::createSource( manager );
    SignificanceComponent* const pHolder = SignificanceSubsystemTestInternal::createTarget( manager, "Holder", 3.0f );
    SignificanceComponent* const pOther  = SignificanceSubsystemTestInternal::createTarget( manager, "Other", 6.0f );

    SignificanceSubsystemTestInternal::step( manager );
    SW_EXPECT_EQUAL( 0u, pHolder->getTier() );
    SW_EXPECT_EQUAL( 1u, pOther->getTier() );

    pOther->getOwner().getPrimarySceneComponent()->setLocalPosition( float3{ 2.0f, 0.0f, 0.0f } );
    SignificanceSubsystemTestInternal::step( manager );
    SW_EXPECT_EQUAL( 0u, pHolder->getTier() );
    SW_EXPECT_EQUAL( 1u, pOther->getTier() );

    pOther->getOwner().getPrimarySceneComponent()->setLocalPosition( float3{ 0.5f, 0.0f, 0.0f } );
    SignificanceSubsystemTestInternal::step( manager );
    SW_EXPECT_EQUAL( 1u, pHolder->getTier() );
    SW_EXPECT_EQUAL( 0u, pOther->getTier() );
}

/** @brief [SignificanceTest] 점수 함수와 통지는 정책이 주고, 원천이 없거나 구독을 놓으면 0 단계(매 프레임)다 */
SW_TEST_CASE( SignificanceTest, PolicyScoresAndUnscoredObjectsRunEveryFrame )
{
    GameObjectManager             manager;
    SignificanceComponent* const  pTarget       = SignificanceSubsystemTestInternal::createTarget( manager, "Near", 3.0f );
    uint32                        assignedCount = 0;
    SignificanceSubsystem::Policy policy        = SignificanceSubsystemTestInternal::makePolicy( 0 );
    policy._score                               = SW_DELEGATE_LAMBDA( Delegate<float32( const SignificanceScoreInput& )>, []( const SignificanceScoreInput& input )
    { return input._distance + 500.0f; } );
    policy._onAssigned                          = SW_DELEGATE_LAMBDA( Delegate<void( SignificanceComponent& )>, [&assignedCount]( SignificanceComponent& )
    { ++assignedCount; } );
    Subscription subscription                   = manager.getSubsystem<SignificanceSubsystem>().registerPolicy( policy );

    SignificanceSubsystemTestInternal::step( manager );
    SW_EXPECT_EQUAL( 0u, pTarget->getTier() );
    SW_EXPECT_EQUAL( 1u, SignificanceComponentTestAccess::getFramePeriod( *pTarget ) );

    SignificanceSubsystemTestInternal::createSource( manager );
    SignificanceSubsystemTestInternal::step( manager );
    SW_EXPECT_EQUAL( 1u, pTarget->getTier() );
    SW_EXPECT_EQUAL( 4u, SignificanceComponent::findFramePeriod( pTarget->getOwner() ) );
    SW_EXPECT_EQUAL( 2u, assignedCount );

    subscription.reset();
    SignificanceSubsystemTestInternal::step( manager );
    SW_EXPECT_EQUAL( 0u, pTarget->getTier() );
    SW_EXPECT_EQUAL( 1u, SignificanceComponentTestAccess::getFramePeriod( *pTarget ) );
    SW_EXPECT_EQUAL( 2u, assignedCount );
}

SW_TEST_FILE_END()
